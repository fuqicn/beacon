#!/usr/bin/env python3
"""
Beacon cross-platform packaging script.

Auto-detects the host platform and builds + packages accordingly:

  Windows  -> dist/BeaconLauncher-windows-<arch>.exe (self-extracting C launcher
              embedding dist/beacon.zip) and dist/beacon.zip. Qt is deployed with
              windeployqt so the result runs on a clean machine.
  Linux    -> native packages built from a `cmake --install` staging tree:
                dist/BeaconLauncher-deb-<deb_arch>.deb          (dpkg-deb)
                dist/BeaconLauncher-redhat-<rpm_arch>.rpm       (rpmbuild + .spec)
                dist/BeaconLauncher-arch-<pacman_arch>.pkg.tar.zst (makepkg + PKGBUILD)
              Missing tooling for one format only skips that format; if no
              tooling exists at all, a plain tar.gz fallback is produced.

Stdlib only: zipfile, shutil, subprocess, platform, argparse, urllib, ...
Requires cmake/ninja + the platform toolchain (mingw on Windows, gcc/g++ on Linux).
"""

import argparse
import json
import os
import platform
import re
import shutil
import subprocess
import sys
import time
import urllib.request
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent

EXCLUDE_DIRS = (".qt", ".runtime", ".minecraft")
EXCLUDE_EXTS = (".ini", ".log")


# Prefix for GitHub release downloads to work around slow/blocked access.
# Set GH_PROXY to override, or pass --no-proxy to use GitHub directly.
DEFAULT_PROXY = "https://gh-proxy.com/"
DOWNLOAD_ATTEMPTS = 5


class PackError(Exception):
    pass


def log(msg):
    print(msg, flush=True)


def run(cmd, cwd=None, env=None, shell=False, capture=False, check=True):
    if shell and isinstance(cmd, list):
        cmd = subprocess.list2cmdline(cmd)
    log("+ " + (cmd if shell else subprocess.list2cmdline(cmd)))
    full_env = os.environ.copy()
    if env:
        full_env.update(env)
    result = subprocess.run(cmd, cwd=cwd, env=full_env, shell=shell, check=False,
                            stdout=subprocess.PIPE if capture else None,
                            stderr=subprocess.STDOUT if capture else None)
    if result.returncode != 0:
        if capture:
            print(result.stdout.decode('utf-8', errors='replace'), end='')
        if check:
            raise PackError("command failed with exit code %d" % result.returncode)
        return None
    return result.stdout.decode('utf-8', errors='replace') if capture else None


def detect_platform():
    sysname = platform.system().lower()
    if sysname == "windows":
        return "windows"
    if sysname == "linux":
        return "linux"
    if sysname == "darwin":
        return "darwin"
    raise PackError("unsupported platform: %s" % sysname)


def read_cmake_cache(build_dir):
    cache = {}
    cache_file = Path(build_dir) / "CMakeCache.txt"
    if cache_file.is_file():
        for line in cache_file.read_text(encoding="utf-8", errors="replace").splitlines():
            m = re.match(r"^([^:#=]+):([^=]*)=(.*)$", line)
            if m:
                cache[m.group(1)] = m.group(3)
    return cache


def resolve_version(args):
    if args.version:
        return args.version
    m = re.search(r"project\(\s*Beacon\s+VERSION\s+([^\s)]+)", (ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))
    return m.group(1) if m else "1.0.4"


def _clean_cache_value(value):
    if not value or value.endswith("-NOTFOUND"):
        return None
    return value


def resolve_qt_dir(args, build_dir):
    if args.qt_dir:
        return Path(args.qt_dir)
    env = _clean_cache_value(os.environ.get("QT_DIR"))
    if env:
        return Path(env)
    # Try all candidate build dirs for Qt6_DIR (CI may use build/ or build-arm/)
    build_dirs_to_check = [build_dir]
    if build_dir:
        bd = Path(build_dir)
        candidates = [
            bd.parent / "build",
            bd.parent / "build-arm",
            bd.parent / "build-x86",
        ]
        for c in candidates:
            if c not in build_dirs_to_check:
                build_dirs_to_check.append(c)
    for bd in build_dirs_to_check:
        q = _clean_cache_value(read_cmake_cache(bd).get("Qt6_DIR"))
        if q:
            p = Path(q)
            if p.name == "Qt6":
                return p.parent.parent.parent
            return p
    # Windows CI: CMakeCache 可能没有 Qt6_DIR（首次构建或缓存未写入），
    # 回退到常见安装路径。优先 ARM64（CI 使用 --arch arm64 时）。
    if detect_platform() == "windows":
        arch = getattr(args, "arch", None)
        candidates = []
        if arch == "arm64":
            candidates = [
                Path(r"C:/Qt/6.8.3/msvc2022_arm64"),
                Path(r"C:/Qt/6.8.3/msvc2022_64"),
            ]
        else:
            candidates = [
                Path(r"C:/Qt/6.8.3/msvc2022_64"),
                Path(r"C:/Qt/6.8.3/msvc2022_arm64"),
            ]
        for candidate in candidates:
            if candidate.is_dir():
                return candidate
    if detect_platform() == "linux":
        found = find_qt_on_linux()
        if found:
            return found
    return None


def find_qt_on_linux():
    for base in (Path.home() / "Qt", Path("/opt/Qt")):
        if not base.is_dir():
            continue
        candidates = []
        for ver_dir in base.iterdir():
            if not ver_dir.is_dir():
                continue
            gcc = ver_dir / "gcc_64"
            if (gcc / "lib" / "cmake" / "Qt6").is_dir():
                candidates.append(ver_dir)
        if not candidates:
            continue
        candidates.sort(key=lambda v: (tuple(int(x) for x in re.findall(r"\d+", v.name)),
                                       v.name))
        return candidates[-1] / "gcc_64"
    return None


def resolve_mingw_bin(args, build_dir):
    if args.mingw_bin:
        return Path(args.mingw_bin)
    cache = read_cmake_cache(build_dir)
    cc = _clean_cache_value(cache.get("CMAKE_CXX_COMPILER") or cache.get("CMAKE_C_COMPILER"))
    if cc:
        return Path(cc).parent
    return None


def _resolve_vcpkg_root(args):
    """Locate vcpkg installation for use as CMake toolchain.

    Checks: --vcpkg arg, VCPKG_ROOT env var, then common CI paths.
    Returns None if not found.
    """
    if args.vcpkg:
        p = Path(args.vcpkg)
        if (p / "scripts" / "buildsystems" / "vcpkg.cmake").is_file():
            return p
        raise PackError("vcpkg not found at %s (no vcpkg.cmake)" % p)
    env = os.environ.get("VCPKG_ROOT")
    if env:
        p = Path(env)
        if (p / "scripts" / "buildsystems" / "vcpkg.cmake").is_file():
            return p
    # Common GitHub Actions vcpkg locations
    for candidate in [
        Path(r"C:\vcpkg"),
        Path(r"C:\Program Files\vcpkg"),
    ]:
        if (candidate / "scripts" / "buildsystems" / "vcpkg.cmake").is_file():
            return candidate
    return None


def find_msvc_toolchain(arch=None):
    """Locate MSVC build tools (cl.exe, rc.exe, link.exe, optional strip).

    Args:
        arch: Target architecture - "x64" (default), "ARM64", or None.
              Used to select the correct tool subdirectory.

    Returns:
        A dict with keys 'cl', 'rc', 'link', 'strip' (Paths) or None if
        not available.
    """
    result = {"cl": None, "rc": None, "link": None, "strip": None}
    arch = (arch or "x64").lower()
    tool_subdir = "arm64" if "arm" in arch else "x64"

    # Find VS 2022/2025/2026 installation root and MSVC version directory.
    # VS 2022 = version 17, VS 2025/2026 = version 18.
    msvc_ver = None
    for ver in ("18", "17"):
        for base in [
            r"C:\Program Files\Microsoft Visual Studio",
            r"C:\Program Files (x86)\Microsoft Visual Studio",
        ]:
            vs_root = Path(base) / ver
            if not vs_root.is_dir():
                continue
            for edition in ("Enterprise", "BuildTools", "Community"):
                vc_tools = vs_root / edition / "VC" / "Tools" / "MSVC"
                if vc_tools.is_dir():
                    versions = sorted(vc_tools.iterdir(), reverse=True)
                    if versions:
                        msvc_ver = versions[0]
                        break
            if msvc_ver:
                break
        if msvc_ver:
            break

    if msvc_ver:
        # Build toolchain dirs: prefer native ARM64 host, then cross-compile.
        # On some ARM64 runners (e.g. new GitHub Actions windows-11-arm),
        # the native Hostarm64 folder may be absent; fall back to x64-host
        # cross-compile toolset (Hostx64/arm64).
        if tool_subdir == "x64":
            tool_dirs = [
                msvc_ver.parent / "bin" / "Hostx64" / "x64",
                msvc_ver.parent / "bin" / "Hostx64" / "arm64",
            ]
        else:
            tool_dirs = [
                # x64-host cross-compile is available on all ARM64 runners
                msvc_ver.parent / "bin" / "Hostx64" / "arm64",
                msvc_ver.parent / "bin" / "Hostarm64" / "arm64",
                msvc_ver.parent / "bin" / "Hostx64" / "x64",
            ]
        for td in tool_dirs:
            cl_e = td / "cl.exe"
            rc_e = td / "rc.exe"
            link_e = td / "link.exe"
            if cl_e.is_file() and rc_e.is_file() and link_e.is_file():
                result["cl"] = cl_e
                result["rc"] = rc_e
                result["link"] = link_e
                db = td / "dumpbin.exe"
                if db.is_file():
                    result["strip"] = db
                log("using MSVC toolchain: %s" % td)
                return result

    # Last resort: directly enumerate known CI paths by directory traversal
    # (avoids glob issues with version-number dirs like "14.42.34433").
    def _scan_toolchain(base_path, edition, arch_subdirs):
        """Scan a specific VS edition for MSVC toolchain dirs."""
        vc_tools = base_path / edition / "VC" / "Tools" / "MSVC"
        if not vc_tools.is_dir():
            return None
        # Find the latest MSVC version directory
        versions = sorted(vc_tools.iterdir(), reverse=True)
        if not versions:
            return None
        msvc_ver = versions[0]
        for subdir in arch_subdirs:
            td = msvc_ver / "bin" / subdir
            cl_e = td / "cl.exe"
            rc_e = td / "rc.exe"
            link_e = td / "link.exe"
            if cl_e.is_file() and rc_e.is_file() and link_e.is_file():
                result["cl"] = cl_e
                result["rc"] = rc_e
                result["link"] = link_e
                db = td / "dumpbin.exe"
                if db.is_file():
                    result["strip"] = db
                log("using MSVC toolchain (scan): %s" % td)
                return result
        return None

    import itertools
    for base, ver in itertools.product(
        [Path(r"C:\Program Files\Microsoft Visual Studio"),
         Path(r"C:\Program Files (x86)\Microsoft Visual Studio")],
        [Path(ver) for ver in ("18", "17")],
    ):
        vs_root = base / ver
        if not vs_root.is_dir():
            continue
        if tool_subdir == "arm64":
            # x64-host cross-compile is available on all ARM64 runners
            arch_subdirs = ["Hostx64/arm64", "Hostarm64/arm64", "Hostx64/x64"]
        else:
            arch_subdirs = ["Hostx64/x64", "Hostx64/arm64"]
        for edition in ("Enterprise", "BuildTools", "Community"):
            found = _scan_toolchain(vs_root, edition, arch_subdirs)
            if found:
                return found

    return None


def _build_launcher(packaging, pack_tmp, dist, msvc, mingw_bin):
    """Build the C self-extractor launcher using the best available toolchain."""
    arch_tag = "amd64" if platform.machine().lower() in ("x86_64", "amd64") else platform.machine().lower()
    launcher = dist / ("BeaconLauncher-windows-%s.exe" % arch_tag)

    if msvc:
        # MSVC path: rc.exe compiles .rc → .res, cl.exe compiles .c, link.exe links.
        res = pack_tmp / "beacon.res"
        # Generate a minimal manifest resource (no icon in resource file; icon
        # is embedded via RC directives in beacon.rc).
        # rc.exe handles the .rc file directly.
        run([str(msvc["rc"]), "/fo", str(res), str(packaging / "beacon.rc")])
        run([str(msvc["cl"]), "/Fe:" + str(launcher),
             "/W3", "/O2", "/utf-8",
             "/DWIN32", "/D_WINDOWS", "/D_NDEBUG",
             "/I" + str(msvc["cl"].parent.parent.parent.parent / "include"),
             str(packaging / "main.c"), str(res),
              "/link", "/SUBSYSTEM:WINDOWS",
              "shell32.lib", "user32.lib", "gdi32.lib", "comctl32.lib", "dwmapi.lib",
              "/OUT:" + str(launcher)])
        log("compiled launcher with MSVC: %s" % launcher)
    else:
        # mingw fallback (local dev without VS)
        if not mingw_bin:
            raise PackError("no toolchain found: pass --mingw-bin or install VS Build Tools")
        windres = gcc = None
        for name in ("windres.exe", "windres"):
            cand = mingw_bin / name
            if cand.is_file():
                windres = cand
                break
        for name in ("gcc.exe", "gcc"):
            cand = mingw_bin / name
            if cand.is_file():
                gcc = cand
                break
        if not windres or not gcc:
            raise PackError("windres/gcc not found in %s" % mingw_bin)
        res = pack_tmp / "beacon.res"
        run([str(windres), "-O", "coff", str(packaging / "beacon.rc"), "-o", str(res)])
        run([str(gcc), str(packaging / "main.c"), str(res), "-o", str(launcher),
             "-lshell32", "-luser32", "-lgdi32", "-lcomctl32", "-ldwmapi", "-O2", "-s", "-mwindows"])
        log("compiled launcher with mingw: %s" % launcher)

    return launcher


def build_type(args):
    return "Debug" if args.debug else "Release"


def resolve_cmake(build_dir):
    env = os.environ.get("CMAKE")
    if env:
        return Path(env)
    cache = read_cmake_cache(build_dir)
    cc = _clean_cache_value(cache.get("CMAKE_COMMAND"))
    if cc and Path(cc).is_file():
        return Path(cc)
    w = shutil.which("cmake")
    if w:
        return Path(w)
    # Check Qt's default toolchain locations
    for candidate in [
        Path("E:/Qt/Tools/CMake_64/bin/cmake.exe"),
        Path("E:/Qt/Tools/CMake_64/bin/cmake"),
    ]:
        if candidate.is_file():
            return candidate
    raise PackError("cmake not found (set the CMAKE environment variable)")


def configure_and_build(args, build_dir, qt_dir):
    cmake = resolve_cmake(build_dir)
    build_dir = Path(build_dir)
    cfg = [str(cmake), "-B", str(build_dir), "-S", str(ROOT),
           "-DCMAKE_BUILD_TYPE=%s" % build_type(args)]
    if qt_dir:
        cfg.append("-DCMAKE_PREFIX_PATH=%s" % qt_dir)
    if detect_platform() == "linux":
        cfg.append("-DCMAKE_INSTALL_PREFIX=/usr")
        cfg.append("-DLINUX_NO_CACHEGEN=ON")
    elif detect_platform() == "windows":
        # CI: use VS generator for reliable MSVC detection.
        # Local dev: Ninja is faster for incremental builds; falls back to
        # whatever CMake finds on PATH (mingw, ninja, etc.).
        use_msvc = getattr(args, 'msvc', False)
        if use_msvc:
            arm64 = getattr(args, 'arch', None) == "arm64"
            # Try to locate MSVC ourselves first — the VS CMake generator may
            # fail on new ARM64 runners where MSVC lives in a non-standard path.
            msvc = find_msvc_toolchain("arm64" if arm64 else "x64")
            if msvc and msvc["cl"]:
                # Use Ninja generator with explicitly found MSVC compiler —
                # this is more reliable than the VS generator on ARM64 runners.
                log("using Ninja + found MSVC: %s" % msvc["cl"])
                cfg.append("-G")
                cfg.append("Ninja")
                cfg.append("-DCMAKE_C_COMPILER=%s" % msvc["cl"])
                cfg.append("-DCMAKE_CXX_COMPILER=%s" % msvc["cl"])
            else:
                # Fallback: let CMake's VS generator try to find MSVC itself.
                log("MSVC not found by pack.py; falling back to VS generator")
                cfg.append("-G")
                cfg.append("Visual Studio 17 2022")
                cfg.append("-A")
                cfg.append("ARM64" if arm64 else "x64")
                # Don't pass -T — let -A ARM64 determine the toolset automatically.
            # Use vcpkg for dependencies that MSVC can't find natively (e.g. zlib).
            vcpkg_root = _resolve_vcpkg_root(args)
            if vcpkg_root:
                cfg.append("-DCMAKE_TOOLCHAIN_FILE=%s" % (vcpkg_root / "scripts" / "buildsystems" / "vcpkg.cmake"))
                log("using vcpkg toolchain: %s" % vcpkg_root)
        else:
            cfg.append("-G")
            cfg.append("Ninja")
            ninja_bin = shutil.which("ninja")
            if not ninja_bin:
                for candidate in [
                    Path(qt_dir).parent / "Tools" / "Ninja" / "ninja.exe" if qt_dir else None,
                    Path("E:/Qt/Tools/Ninja/ninja.exe"),
                ]:
                    if candidate and candidate.is_file():
                        ninja_bin = str(candidate)
                        break
            if ninja_bin:
                cfg.append("-DCMAKE_MAKE_PROGRAM=%s" % ninja_bin)
    elif detect_platform() == "darwin":
        # macOS 12 (Monterey) is the minimum supported release; pass the value
        # explicitly so a stale CMakeCache from an older SDK/Qt can't raise it.
        cfg.append("-DCMAKE_OSX_DEPLOYMENT_TARGET=12.0")
        if getattr(args, 'osx_arch', None):
            # Cross-compile for specific macOS architecture.
            cfg.append("-DCMAKE_OSX_ARCHITECTURES=%s" % args.osx_arch)
    if not build_dir.exists():
        run(cfg)
    else:
        run(cfg)
    run([str(cmake), "--build", str(build_dir), "--target", "Beacon",
         "--parallel", str(args.jobs)] +
        (["--config", "Release"] if getattr(args, "msvc", False) else []))


def ensure_executable(path):
    path = Path(path)
    if not path.is_file():
        raise PackError("missing tool: %s" % path)
    os.chmod(path, os.stat(path).st_mode | 0o111)
    return path


def write_version_file(path, version):
    path = Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("%s\n" % version, encoding="utf-8")


def sync_c_version(version):
    for name in ("main.c", "beacon_gtk.c"):
        src = ROOT / "packaging" / name
        content = src.read_text(encoding="utf-8")
        updated = re.sub(r'#define BEACON_VERSION "[^"]*"',
                         '#define BEACON_VERSION "%s"' % version, content)
        if updated != content:
            src.write_text(updated, encoding="utf-8")
            log("packaging/%s BEACON_VERSION -> %s" % (name, version))


def copy_mirrors_json(dst):
    candidates = [ROOT / "mirrors.json",
                  ROOT / "third_party" / "minecraft-launcher-kernel" / "mirrors.json"]
    for c in candidates:
        if c.is_file():
            shutil.copy2(c, dst)
            log("copied %s -> %s" % (c, dst))
            return
    log("WARNING: mirrors.json not found")


def zip_dir(src_dir, zip_path):
    src_dir = Path(src_dir)
    zip_path = Path(zip_path)
    zip_path.parent.mkdir(parents=True, exist_ok=True)
    if zip_path.exists():
        zip_path.unlink()
    count = 0
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED) as zf:
        for base, dirs, files in os.walk(src_dir):
            base_rel = Path(base).relative_to(src_dir)
            dirs[:] = [d for d in dirs if not any(
                str(base_rel / d).replace("\\", "/") == x
                or str(base_rel / d).replace("\\", "/").startswith(x + "/")
                for x in EXCLUDE_DIRS)]
            for name in files:
                fpath = Path(base) / name
                rel = str((base_rel / name).as_posix())
                if any(rel == x or rel.startswith(x + "/") for x in EXCLUDE_DIRS):
                    continue
                if Path(name).suffix.lower() in EXCLUDE_EXTS:
                    log("SKIP %s" % rel)
                    continue
                zf.write(fpath, rel)
                count += 1
    log("zip: %s (%d files, %d bytes)" % (zip_path, count, zip_path.stat().st_size))


def download(url, dest, proxy):
    dest = Path(dest)
    if dest.is_file():
        log("already present: %s" % dest)
        return dest
    if proxy and url.startswith("https://github.com/"):
        url = proxy.rstrip("/") + "/" + url
    log("downloading %s" % url)
    dest.parent.mkdir(parents=True, exist_ok=True)
    tmp = dest.with_suffix(dest.suffix + ".part")
    last_err = None
    for attempt in range(1, DOWNLOAD_ATTEMPTS + 1):
        try:
            tmp.unlink(missing_ok=True)
            urllib.request.urlretrieve(url, tmp)
            tmp.replace(dest)
            return ensure_executable(dest)
        except Exception as e:
            last_err = e
            if attempt == DOWNLOAD_ATTEMPTS:
                break
            wait = min(2 ** (attempt - 1), 30)
            log("download failed (%s), retrying in %ds (%d/%d)"
                % (e, wait, attempt, DOWNLOAD_ATTEMPTS))
            time.sleep(wait)
    raise PackError("download failed after %d attempts: %s" % (DOWNLOAD_ATTEMPTS, last_err))


def _remove_mingw_dlls(dest_dir):
    """删除 MinGW 运行时 DLL（MSVC 构建不需要）。

    windeployqt 可能从 Qt 安装目录复制 mingw 版本的 DLL，
    这些在 MSVC 构建中是多余的且可能导致运行时冲突。
    """
    dest = Path(dest_dir)
    mingw_dlls = [
        "libgcc_s_seh-1.dll",
        "libgcc_s_dw2-1.dll",
        "libstdc++-6.dll",
        "libwinpthread-1.dll",
        "libgmp-10.dll",
        "libmpfr-4.dll",
        "libmpc-3.dll",
    ]
    removed = 0
    for name in mingw_dlls:
        p = dest / name
        if p.is_file():
            try:
                p.unlink()
                log("removed mingw dll: %s" % name)
                removed += 1
            except OSError as e:
                log("WARNING: could not remove %s: %s" % (name, e))
    if removed:
        log("removed %d mingw runtime dll(s)" % removed)


def _copy_vc_runtime_dlls(dest_dir, is_arm64=False):
    """复制 MSVC C++ 运行时 DLL 到输出目录。

    windeployqt 不部署 vcruntime/msvcp/concrt 等 C++ 运行时 DLL，
    需要在目标机器上单独安装 VC Redistributable，
    或者将 DLL 随启动器一起打包（ARM64 尤其需要，因为目标机器不太可能有 ARM64 VC Redist）。

    搜索路径:
      - VS 2022 红istributable: VC/Redist/MSVC/<version>/<arch>/microsoft.vc143.crt/
      - Windows SDK: Windows Kits/10/Redist/*/ucrt/dlls/arm64/
    """
    dest = Path(dest_dir)
    arch_dir = "arm64" if is_arm64 else "x64"
    # DLLs needed for MSVC builds (VS 2022/2025/2026 = v143)
    dll_names = ["vcruntime140.dll", "vcruntime140_1.dll", "msvcp140.dll", "concrt140.dll"]

    found = []
    # 1. VS Redist (search both VS 2022 and VS 2025/2026)
    for base in [
        r"C:\Program Files\Microsoft Visual Studio\18",
        r"C:\Program Files\Microsoft Visual Studio\2022",
        r"C:\Program Files (x86)\Microsoft Visual Studio\18",
        r"C:\Program Files (x86)\Microsoft Visual Studio\2022",
    ]:
        for edition in ("Enterprise", "BuildTools", "Community"):
            redist = Path(base) / edition / "VC" / "Redist" / "MSVC"
            if not redist.is_dir():
                continue
            for ver_dir in sorted(redist.iterdir(), reverse=True):
                crt_dir = ver_dir / arch_dir / "microsoft.vc143.crt"
                if not crt_dir.is_dir():
                    continue
                for name in dll_names:
                    src = crt_dir / name
                    if src.is_file() and (dest / name).is_file() is False:
                        shutil.copy2(src, dest / name)
                        found.append(name)
                        log("copied %s (%s) -> %s" % (name, arch_dir, dest))
                if found:
                    break
            if found:
                break
        if found:
            break

    # 2. Windows SDK (fallback for newer VS or when Redist is not installed)
    if not found:
        sdk_base = Path(r"C:\Program Files (x86)\Windows Kits\10\Redist")
        if sdk_base.is_dir():
            for ucrt_ver in sorted(sdk_base.iterdir(), reverse=True):
                sdk_crt = ucrt_ver / "ucrt" / "dlls" / arch_dir
                if not sdk_crt.is_dir():
                    continue
                for name in dll_names:
                    src = sdk_crt / name
                    if src.is_file() and (dest / name).is_file() is False:
                        shutil.copy2(src, dest / name)
                        found.append(name)
                        log("copied %s (SDK %s) -> %s" % (name, arch_dir, dest))
                if found:
                    break

    if not found:
        log("WARNING: MSVC runtime DLLs (%s) not found; target machine must have VC Redistributable installed"
            % arch_dir)


def _copy_qt_arm64_manual(dest_dir, qt_root):
    """Fallback: manually copy Qt DLLs and plugins for ARM64 when windeployqt fails.

    windeployqt has limited or no support for ARM64 Qt installations.
    This function copies the bare minimum: Qt core DLLs, platform plugin,
    and image format plugins needed for a Windows application.
    """
    dest = Path(dest_dir)
    if not qt_root or not qt_root.is_dir():
        log("WARNING: _copy_qt_arm64_manual: qt_root not set; skipping manual Qt deploy")
        return
    copied = 0
    # Copy Qt6 core/framework DLLs
    qt_bin = qt_root / "bin"
    qt_dlls = [
        "Qt6Core.dll", "Qt6Gui.dll", "Qt6Widgets.dll",
        "Qt6Quick.dll", "Qt6Qml.dll", "Qt6Network.dll",
        "Qt6Svg.dll", "Qt6OpenGL.dll",
    ]
    for name in qt_dlls:
        src = qt_bin / name
        if src.is_file():
            shutil.copy2(src, dest / name)
            copied += 1
    # Copy platforms plugin (qwindows.dll)
    platforms_plugin = qt_root / "plugins" / "platforms" / "qwindows.dll"
    if platforms_plugin.is_file():
        dst_platforms = dest / "platforms"
        dst_platforms.mkdir(parents=True, exist_ok=True)
        shutil.copy2(platforms_plugin, dst_platforms / "qwindows.dll")
        copied += 1
    # Copy image format plugins
    image_plugins = qt_root / "plugins" / "imageformats"
    if image_plugins.is_dir():
        dst_images = dest / "imageformats"
        dst_images.mkdir(parents=True, exist_ok=True)
        for p in image_plugins.glob("*.dll"):
            shutil.copy2(p, dst_images / p.name)
            copied += 1
    # Copy quick templates/control styles
    for sub in ("quicktemplates2", "quickcontrols2", "quickdialogs2"):
        src_plugin = qt_root / "plugins" / sub
        if src_plugin.is_dir():
            dst_plugin = dest / sub
            dst_plugin.mkdir(parents=True, exist_ok=True)
            for p in src_plugin.glob("*.dll"):
                shutil.copy2(p, dst_plugin / p.name)
                copied += 1
    log("copied %d Qt ARM64 DLLs/plugins -> %s" % (copied, dest))


def _copy_z_dll(dest_dir, args):
    """Copy the zlib runtime DLL next to Beacon.exe.

    windeployqt only deploys Qt's own dependencies, so a dynamically linked
    zlib has to be copied by hand. The DLL name depends on how zlib was built:

      * vcpkg / MSVC (upstream zlib CMake sets ``OUTPUT_NAME libz``)
        -> ``libz.dll``
      * older vcpkg / MinGW -> ``z.dll``
      * some distributions -> ``zlib1.dll``

    Beacon.exe imports whichever name its import library recorded, so ship the
    original file *and* the common aliases (each is only ~100 KB).
    """
    dest = Path(dest_dir)
    release_names = ["z.dll", "libz.dll", "zlib1.dll", "zlib.dll"]
    debug_names = ["zd.dll", "libzd.dll", "zlibd1.dll", "zlibd.dll"]

    existing = [n for n in release_names if (dest / n).is_file()]

    arch = str(getattr(args, "arch", None) or "x64").lower()
    vcpkg_triplet = "arm64-windows" if "arm" in arch else "x64-windows"

    # Locate every vcpkg root that could hold the installed DLL. The explicit
    # --vcpkg argument and VCPKG_ROOT win, then the GitHub Actions defaults.
    vcpkg_roots = []
    try:
        root = _resolve_vcpkg_root(args)
        if root:
            vcpkg_roots.append(Path(root))
    except PackError:
        pass
    for base in (Path(r"C:/vcpkg"), Path(r"C:/Program Files/vcpkg")):
        if base not in vcpkg_roots:
            vcpkg_roots.append(base)

    candidates = []
    for base in vcpkg_roots:
        installed = base / "installed" / vcpkg_triplet / "bin"
        if installed.is_dir():
            candidates += [installed / n for n in release_names + debug_names]

    # Some Qt installations carry a zlib DLL in their bin directory as well.
    qt_bins = []
    qt_root = getattr(args, "qt_dir", None)
    if qt_root:
        qt_bins.append(Path(qt_root) / "bin")
    for qt_ver in ("6.8.3", "6.8"):
        for qt_arch in ("msvc2022_64", "msvc2022_arm64", "mingw_64"):
            qt_bins.append(Path(r"C:/Qt/%s/%s/bin" % (qt_ver, qt_arch)))
    for qt_bin in qt_bins:
        if qt_bin.is_dir():
            candidates += [qt_bin / n for n in release_names + debug_names]

    # Prefer a release DLL; only fall back to a debug build if that is all we
    # have, and then keep its real name instead of aliasing it as z.dll.
    for names in (release_names, debug_names):
        for cand in candidates:
            if cand.name not in names or not cand.is_file():
                continue
            shutil.copy2(cand, dest / cand.name)
            log("copied %s from %s" % (cand.name, cand))
            if names is release_names:
                # Overwrite aliases as well: a DLL left in the output directory
                # by an earlier build could belong to the wrong architecture.
                for alias in release_names:
                    shutil.copy2(cand, dest / alias)
                log("zlib aliases present: %s" % ", ".join(release_names))
            return

    # No vcpkg/Qt install tree to copy from (static zlib or a local MinGW
    # build). If a zlib DLL is already deployed, at least provide the alternate
    # import names so whichever name Beacon.exe recorded can be resolved.
    if existing:
        source = dest / existing[0]
        for alias in release_names:
            if not (dest / alias).exists():
                shutil.copy2(source, dest / alias)
        log("zlib DLL already present in %s (%s)"
            % (dest, ", ".join(existing)))
        return

    log("WARNING: zlib DLL (libz.dll/z.dll) not found; Beacon may fail to run")


# ---------------------------------------------------------------- Linux -----

def build_windows(args, version, build_dir, qt_dir):
    log("=== Building Beacon for Windows ===")
    if not args.skip_build:
        configure_and_build(args, build_dir, qt_dir)

    dist = Path(args.dist_dir)
    beacon_dir = dist / "beacon"
    packaging = ROOT / "packaging"
    pack_tmp = packaging / "pack-tmp"
    beacon_dir.mkdir(parents=True, exist_ok=True)

    # VS generator puts output in build/<arch>/<config>/ or build/<config>/ (depending on cmake version).
    arch_tag = "arm64" if getattr(args, "arch", None) == "arm64" else "amd64"
    candidates = [
        Path(build_dir) / arch_tag / "Release" / "Beacon.exe",
        Path(build_dir) / "Release" / "Beacon.exe",
        Path(build_dir) / arch_tag / "Debug" / "Beacon.exe",
        Path(build_dir) / "Debug" / "Beacon.exe",
        Path(build_dir) / "Beacon.exe",
    ]
    exe = next((p for p in candidates if p.is_file()), None)
    if exe is None:
        raise PackError("Beacon.exe not found in %s" % build_dir)
    shutil.copy2(exe, beacon_dir / "Beacon.exe")
    log("copied Beacon.exe -> %s" % (beacon_dir / "Beacon.exe"))

    # Strip the deployed binary to cut package size. The unstripped original
    # stays in build/ so crash.log symbolization keeps working in dev builds.
    strip = None
    # 使用 cmake 编译的 Qt 工具链自动处理 strip（如果有的话）
    if strip:
        deployed = beacon_dir / "Beacon.exe"
        before = deployed.stat().st_size
        run([str(strip), "--strip-all", str(deployed)])
        after = deployed.stat().st_size
        log("stripped Beacon.exe: %d -> %d bytes (-%.0f%%)"
            % (before, after, 100.0 * (before - after) / max(before, 1)))
    else:
        log("WARNING: strip tool not found; Beacon.exe not stripped")

    qt_root = qt_dir or resolve_qt_dir(args, build_dir)
    windeployqt = None
    if qt_root:
        for name in ("windeployqt.exe", "windeployqt"):
            cand = qt_root / "bin" / name
            if cand.is_file():
                windeployqt = cand
                break
    if windeployqt:
        log("--- Deploying Qt runtime ---")
        run([str(windeployqt), "--release", "--no-translations",
             "--no-opengl-sw", "--no-system-d3d-compiler",
             "--qmldir", str(ROOT / "src" / "qml"),
             str(beacon_dir / "Beacon.exe")])
    else:
        log("WARNING: windeployqt not found under %s; Qt runtime not deployed"
            % (qt_root or "unknown Qt dir"))

    # 清理 MinGW 运行时 DLL（MSVC 构建不需要这些）
    # windeployqt 可能会从 Qt 安装目录复制 mingw 版本的 DLL
    _remove_mingw_dlls(beacon_dir)

    # ARM64: windeployqt may not properly deploy Qt DLLs on ARM64 Qt installs
    # (it's a known limitation — windeployqt is primarily designed for x64).
    # Fallback: manually copy Qt DLLs and plugins from the ARM64 Qt tree.
    if arch_tag == "arm64" and not windeployqt:
        _copy_qt_arm64_manual(beacon_dir, qt_root)

    # 手动复制 z.dll（zlib），windeployqt 不会自动部署第三方 DLL
    # ARM64 和 x64 都需要正确处理
    _copy_z_dll(beacon_dir, args)

    # 手动复制 MSVC C++ 运行时 DLL（windeployqt 不部署这些）
    # ARM64 尤其需要，因为目标机器不太可能有 ARM64 VC Redistributable
    _copy_vc_runtime_dlls(beacon_dir, is_arm64=(arch_tag == "arm64"))

    copy_mirrors_json(beacon_dir / "mirrors.json")
    write_version_file(beacon_dir / "version.txt", version)

    log("--- Building beacon.zip ---")
    zip_path = pack_tmp / "beacon.zip"
    zip_dir(beacon_dir, zip_path)
    shutil.copy2(zip_path, packaging / "beacon.zip")
    # beacon.rc embeds beacon.zip as RCDATA, but the build graph only tracks
    # beacon.rc's own mtime. Without this the freshly built zip never triggers
    # a relink and the self-extracting installer silently ships the previous
    # payload (stale Beacon.exe behind a fresh-looking launcher).
    os.utime(packaging / "beacon.rc", None)

    log("--- Building self-extracting launcher via cmake ---")
    sync_c_version(version)
    # 使用 cmake 编译自解压 launcher，避免手动查找 MSVC 工具链
    cmake = resolve_cmake(build_dir)
    run([str(cmake), "--build", str(build_dir), "--target", "BeaconLauncher",
         "--config", "Release", "--parallel", str(args.jobs)])
    # cmake 默认输出 BeaconLauncher.exe，需要重命名为带架构后缀的格式
    generated = packaging / "BeaconLauncher.exe"
    if not generated.is_file():
        raise PackError("launcher not found: %s" % generated)
    launcher = dist / ("BeaconLauncher-windows-%s.exe" % arch_tag)
    shutil.copy2(generated, launcher)
    log("compiled launcher: %s" % launcher)

    shutil.copy2(zip_path, dist / "beacon.zip")
    shutil.rmtree(pack_tmp, ignore_errors=True)

    log("=== Windows package done ===")
    log("  %s" % launcher)
    log("  %s" % (dist / "beacon.zip"))


# ---------------------------------------------------------------- Linux -----

MAINTAINER = "fuqicn <fuqi2012cn@outlook.com>"
HOMEPAGE = "https://github.com/fuqicn/beacon"
APP_ID = "io.github.fuqicn.beacon"
BIN_NAME = "Beacon"

DESKTOP_ENTRY = """[Desktop Entry]
Type=Application
Name=Beacon
Comment=A cross-platform Minecraft launcher
Exec=%(bin)s
TryExec=%(bin)s
Icon=%(app_id)s
Terminal=false
Categories=Game;ActionGame;
Keywords=minecraft;launcher;beacon;
"""

DEB_DEPS = ("libqt6core6t64 | libqt6core6, libqt6gui6, libqt6network6, "
            "libqt6qml6, libqt6quick6, libqt6quickcontrols2-6, "
            "libqt6svg6, libqt6widgets6")

RPM_SPEC_TEMPLATE = """Name:           beacon-launcher
Version:        @VERSION@
Release:        1%{?dist}
Summary:        A cross-platform Minecraft launcher

License:        GPL-3.0-or-later
URL:            @HOMEPAGE@
BuildArch:      @ARCH@

Requires:       qt6-qtbase >= 6.4
Requires:       qt6-qtdeclarative
Requires:       qt6-qtsvg
Requires:       zlib

%description
Beacon is a Qt 6 based Minecraft launcher featuring Microsoft and offline
login, version/mod/modpack downloads and per-instance management.

%prep
%build

%install
mkdir -p %{buildroot}%{_bindir}
mkdir -p %{buildroot}%{_datadir}/applications
mkdir -p %{buildroot}%{_datadir}/icons/hicolor/scalable/apps
mkdir -p %{buildroot}%{_datadir}/beacon
install -m 0755 '@STAGING@/usr/bin/@BIN@'      %{buildroot}%{_bindir}/@BIN@
install -m 0644 '@STAGING@/usr/share/applications/@APPID@.desktop'  %{buildroot}%{_datadir}/applications/@APPID@.desktop
install -m 0644 '@STAGING@/usr/share/icons/hicolor/scalable/apps/@APPID@.svg' %{buildroot}%{_datadir}/icons/hicolor/scalable/apps/@APPID@.svg
install -m 0644 '@STAGING@/usr/share/beacon/mirrors.json'  %{buildroot}%{_datadir}/beacon/mirrors.json
install -m 0644 '@STAGING@/usr/share/beacon/version.txt'   %{buildroot}%{_datadir}/beacon/version.txt

%files
%{_bindir}/@BIN@
%{_datadir}/applications/@APPID@.desktop
%{_datadir}/icons/hicolor/scalable/apps/@APPID@.svg
%{_datadir}/beacon/mirrors.json
%{_datadir}/beacon/version.txt

%changelog
* @RPM_DATE@ fuqicn <fuqi2012cn@outlook.com> - @VERSION@-1
- Upstream release @VERSION@
"""

PKGBUILD_TEMPLATE = """# Maintainer: fuqicn <fuqi2012cn@outlook.com>
pkgname=beacon-launcher
pkgver=@VERSION@
pkgrel=1
pkgdesc='A cross-platform Minecraft launcher'
arch=('@ARCH@')
url='@HOMEPAGE@'
license=('GPL3')
depends=('qt6-base' 'qt6-declarative' 'qt6-svg')

package() {
    install -Dm755 '@STAGING@/usr/bin/@BIN@' "${pkgdir}/usr/bin/@BIN@"
    install -Dm644 '@STAGING@/usr/share/applications/@APPID@.desktop' "${pkgdir}/usr/share/applications/@APPID@.desktop"
    install -Dm644 '@STAGING@/usr/share/icons/hicolor/scalable/apps/@APPID@.svg' "${pkgdir}/usr/share/icons/hicolor/scalable/apps/@APPID@.svg"
    install -Dm644 '@STAGING@/usr/share/beacon/mirrors.json' "${pkgdir}/usr/share/beacon/mirrors.json"
    install -Dm644 '@STAGING@/usr/share/beacon/version.txt' "${pkgdir}/usr/share/beacon/version.txt"
}
"""


def map_arch(override=None):
    """Map host machine to (deb_arch, rpm_arch, pacman_arch).

    When *override* is given (e.g. "arm64") it is returned directly as all
    three keys so the caller can control the output suffix explicitly.
    """
    if override:
        return {"deb": override, "rpm": override, "pacman": override}
    m = platform.machine().lower()
    if m in ("x86_64", "amd64"):
        return {"deb": "amd64", "rpm": "x86_64", "pacman": "x86_64"}
    if m in ("aarch64", "arm64"):
        return {"deb": "arm64", "rpm": "aarch64", "pacman": "aarch64"}
    raise PackError("unsupported architecture: %s" % m)


def detect_linux_family():
    """Best-effort detection of the host distro family."""
    if shutil.which("dpkg"):
        return "debian"
    if shutil.which("rpmbuild") or shutil.which("rpm"):
        return "fedora"
    if shutil.which("makepkg"):
        return "arch"
    osr = Path("/etc/os-release")
    if osr.is_file():
        text = osr.read_text(encoding="utf-8", errors="replace").lower()
        ids = []
        for line in text.splitlines():
            m = re.match(r"^id(?:_like)?=(.*)$", line.strip())
            if m:
                ids += [x.strip().strip('"') for x in m.group(1).split()]
        if any(i in ids for i in ("debian", "ubuntu")):
            return "debian"
        if any(i in ids for i in ("fedora", "rhel", "centos", "rocky", "alma")):
            return "fedora"
        if any(i in ids for i in ("arch", "manjaro")):
            return "arch"
    return None


def stage_install_tree(args, version, build_dir, install_prefix=None):
    """Install the build tree into a staging prefix and add desktop metadata."""
    cmake = resolve_cmake(build_dir)
    if install_prefix is not None:
        staging = Path(install_prefix)
    else:
        staging = Path(args.work_dir) / "linux-staging"
    if staging.exists():
        shutil.rmtree(staging)
    staging.mkdir(parents=True)

    run([str(cmake), "--install", str(build_dir), "--prefix",
         str((staging / "usr").resolve())])

    # Strip the staged binary when a toolchain strip is available (OBS builds
    # get distro-managed stripping; this covers the plain tarball fallback).
    strip = shutil.which("strip")
    staged_bin = staging / "usr" / "bin" / BIN_NAME
    if strip and staged_bin.is_file():
        before = staged_bin.stat().st_size
        run([strip, "--strip-all", str(staged_bin)])
        log("stripped %s: %d -> %d bytes"
            % (staged_bin, before, staged_bin.stat().st_size))

    # Desktop entry (Exec uses the packaged binary name only)
    apps = staging / "usr/share/applications"
    apps.mkdir(parents=True, exist_ok=True)
    (apps / ("%s.desktop" % APP_ID)).write_text(
        DESKTOP_ENTRY % {"bin": BIN_NAME, "app_id": APP_ID}, encoding="utf-8")

    # Runtime version file consumed by the in-app updater on Linux
    ver_dir = staging / "usr/share/beacon"
    ver_dir.mkdir(parents=True, exist_ok=True)
    write_version_file(ver_dir / "version.txt", version)
    return staging


def build_deb(staging, version, dist, arch_override=None):
    """Build the Debian package via dpkg-deb."""
    if not shutil.which("dpkg-deb"):
        log("WARNING: dpkg-deb not found; skipping .deb package")
        return None
    arch = map_arch(arch_override)["deb"]
    root = staging.parent / "deb-pkg"
    if root.exists():
        shutil.rmtree(root)
    shutil.copytree(staging, root)          # root/usr/...

    size_kb = sum(f.stat().st_size for f in root.rglob("*") if f.is_file()) // 1024
    debian = root / "DEBIAN"
    debian.mkdir()
    control = (
        "Package: beacon-launcher\n"
        "Version: %s\n"
        "Section: games\n"
        "Priority: optional\n"
        "Architecture: %s\n"
        "Installed-Size: %d\n"
        "Maintainer: %s\n"
        "Depends: %s\n"
        "Homepage: %s\n"
        "Description: A cross-platform Minecraft launcher\n"
        " Beacon is a Qt 6 based Minecraft launcher featuring Microsoft and\n"
        " offline login, version/mod/modpack downloads and per-instance\n"
        " management.\n" % (version, arch, size_kb, MAINTAINER, DEB_DEPS, HOMEPAGE))
    (debian / "control").write_text(control, encoding="utf-8")

    out = Path(dist) / ("BeaconLauncher-deb-%s.deb" % arch)
    out.unlink(missing_ok=True)
    run(["dpkg-deb", "--build", "--root-owner-group", str(root.resolve()), str(out)])
    return out


def build_rpm(staging, version, dist, arch_override=None):
    """Build the RPM package via rpmbuild."""
    rpmbuild = shutil.which("rpmbuild")
    if not rpmbuild:
        log("WARNING: rpmbuild not found; skipping .rpm package")
        return None
    arch = map_arch(arch_override)["rpm"]
    top = staging.parent / "rpm-top"
    if top.exists():
        shutil.rmtree(top)
    for sub in ("BUILD", "RPMS", "SOURCES", "SPECS", "SRPMS"):
        (top / sub).mkdir(parents=True)

    spec_path = top / "SPECS" / "beacon-launcher.spec"
    rpm_date = time.strftime("%a %b %d %Y")
    spec_path.write_text(
        RPM_SPEC_TEMPLATE
        .replace("@VERSION@", version)
        .replace("@ARCH@", arch)
        .replace("@HOMEPAGE@", HOMEPAGE)
        .replace("@STAGING@", str(Path(staging).resolve()))
        .replace("@BIN@", BIN_NAME)
        .replace("@APPID@", APP_ID)
        .replace("@RPM_DATE@", rpm_date),
        encoding="utf-8")

    run([rpmbuild, "-bb", "--define", "_topdir %s" % top.resolve(),
         "--target", "%s-pc-linux-gnu" % arch, str(spec_path)])
    produced = list((top / "RPMS").rglob("*.rpm"))
    if not produced:
        raise PackError("rpmbuild produced no package")
    out = Path(dist) / ("BeaconLauncher-redhat-%s.rpm" % arch)
    out.unlink(missing_ok=True)
    shutil.copy2(produced[0], out)
    return out


def build_arch_pkg(staging, version, dist, arch_override=None):
    """Build the Arch package via makepkg."""
    if not shutil.which("makepkg"):
        log("WARNING: makepkg not found; skipping Arch package")
        return None
    arch = map_arch(arch_override)["pacman"]
    work = staging.parent / "arch-pkg"
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)

    (work / "PKGBUILD").write_text(
        PKGBUILD_TEMPLATE
        .replace("@VERSION@", version)
        .replace("@ARCH@", arch)
        .replace("@HOMEPAGE@", HOMEPAGE)
        .replace("@STAGING@", str(Path(staging).resolve()))
        .replace("@BIN@", BIN_NAME)
        .replace("@APPID@", APP_ID),
        encoding="utf-8")

    # makepkg refuses to run as root. If we're root (e.g. inside a Docker
    # container), create a temporary non-root user and run makepkg via su.
    cmd = ["makepkg", "-f", "-d"]   # -f force overwrite, -d skip dep check
    if os.geteuid() == 0:
        user = "archbuilder"
        # Create user first if it doesn't exist (id will fail otherwise).
        has_id = shutil.which("id") and run(["id", "-u", user], capture=True, check=False)
        if not has_id or has_id.strip() == "":
            run(["useradd", "-m", "-s", "/bin/bash", user])
        run(["chown", "-R", "%s:%s" % (user, user), str(work)])
        run("su - %s -c \"cd %s && makepkg -f -d\"" % (user, str(work.resolve())), shell=True)
        produced = sorted(work.glob("*.pkg.tar.*"))
    else:
        run(cmd, cwd=work)
        produced = sorted(work.glob("*.pkg.tar.*"))
    if not produced:
        raise PackError("makepkg produced no package")
    out = Path(dist) / ("BeaconLauncher-arch-%s.pkg.tar.zst" % arch)
    out.unlink(missing_ok=True)
    # Pick the non-debug package: makepkg also emits a debug package
    # (even when empty after stripping), which sorts after the main one.
    non_debug = [p for p in produced if "debug" not in p.name]
    if non_debug:
        shutil.copy2(non_debug[-1], out)
        log("arch package: %s" % out)
    else:
        shutil.copy2(produced[-1], out)
    return out


def build_linux(args, version, build_dir, qt_dir):
    """Build and package native packages for Debian/Fedora/Arch."""
    log("=== Building Beacon for Linux ===")
    if not args.skip_build:
        configure_and_build(args, build_dir, qt_dir)

    binary = Path(build_dir) / BIN_NAME
    if not binary.is_file():
        raise PackError("Binary not found: %s" % binary)

    dist = Path(args.dist_dir)
    dist.mkdir(parents=True, exist_ok=True)

    family = detect_linux_family()
    log("detected distro family: %s" % (family or "unknown"))

    staging = stage_install_tree(args, version, build_dir)

    made = [p for p in (build_deb(staging, version, dist, args.arch),
                        build_rpm(staging, version, dist, args.arch),
                        build_arch_pkg(staging, version, dist, args.arch)) if p]

    if not made:
        # No packaging tooling available — fall back to an installable tarball.
        tarball = dist / ("beacon-%s-linux-%s.tar.gz"
                          % (version, map_arch(args.arch)["pacman"]))
        run(["tar", "-czf", str(tarball), "-C", str(staging), "usr"])
        made.append(tarball)

    log("=== Linux packages done ===")
    for p in made:
        log("  %s (%d bytes)" % (p, p.stat().st_size))


def _find_qt_on_macos():
    """Locate the Homebrew-installed Qt 6 root directory on macOS."""
    for prefix in ("/opt/homebrew", "/usr/local"):
        cand = Path(prefix) / "opt" / "qt@6"
        if cand.is_dir():
            return cand
    env = os.environ.get("QT_DIR")
    if env and Path(env).is_dir():
        return Path(env)
    return None


_MACHO_MAGICS = (
    b"\xfe\xed\xfa\xce", b"\xce\xfa\xed\xfe",   # 32-bit thin
    b"\xfe\xed\xfa\xcf", b"\xcf\xfa\xed\xfe",   # 64-bit thin
    b"\xca\xfe\xba\xbe", b"\xbe\xba\xfe\xca",   # universal / fat
)


def _is_macho(path):
    """True when *path* starts with a Mach-O or fat-binary magic number."""
    try:
        with open(path, "rb") as f:
            return f.read(4) in _MACHO_MAGICS
    except OSError:
        return False


def _ensure_mach_binary(app, backup=None):
    """Guarantee Contents/MacOS/<BIN_NAME> is a real, executable Mach-O.

    Two steps in this function's callers can silently destroy the main
    executable:
      * a ``strip`` from a foreign toolchain rewriting a Mach-O in place, and
      * ``lipo -output <same path>``, which writes a NEW file and therefore
        loses the execute permission (macOS then reports the bundle's binary
        as "not a Unix executable" and refuses to launch it).
    Recover from *backup* (a pre-strip copy inside the bundle, already fixed up
    by macdeployqt) when possible; otherwise fail loudly instead of shipping an
    app that cannot start.
    """
    bin_e = app / "Contents" / "MacOS" / BIN_NAME
    if not _is_macho(bin_e):
        if backup is not None and Path(backup).is_file() and _is_macho(backup):
            shutil.copy2(str(backup), str(bin_e))
            log("restored %s from %s (it was not a Mach-O)"
                % (bin_e, Path(backup).name))
        else:
            raise PackError(
                "%s is not a Mach-O executable and no backup copy was usable"
                % bin_e)
    mode = bin_e.stat().st_mode
    if not (mode & 0o111):
        os.chmod(bin_e, mode | 0o755)
        log("restored execute permission on %s" % bin_e)


def build_macos(args, version, qt_dir=None, arch_suffix="arm64"):
    """Build and package a macOS .app bundle."""
    log("=== Building Beacon for macOS (%s) ===" % arch_suffix)
    build_dir = Path(args.build_dir) if args.build_dir else (ROOT / "build-mac-%s" % arch_suffix)
    # macOS CI 双架构顺序构建：第一次调用传 --mac-dist-dir 指定独立输出目录，
    # 第二次调用也传相同参数，避免两个架构的产物互相覆盖。
    dist = Path(args.mac_dist_dir) if args.mac_dist_dir else Path(args.dist_dir)
    if not args.skip_build:
        configure_and_build(args, build_dir, qt_dir)
    binary = build_dir / "Beacon.app"
    if not binary.is_dir():
        raise PackError("Beacon.app not found in %s" % build_dir)

    dist.mkdir(parents=True, exist_ok=True)

    # Stage: install into a clean staging tree that mirrors .app contents.
    staging = build_dir / "mac-staging"
    if staging.exists():
        shutil.rmtree(staging)
    staging.mkdir(parents=True)

    cmake = resolve_cmake(build_dir)
    # Install to staging — CMake's MACOSX_BUNDLE creates Beacon.app at the prefix root.
    run([str(cmake), "--install", str(build_dir), "--prefix", str(staging)])

    # Strip the binary. Apple's strip (cctools) rejects GNU's --strip-all and a
    # strip coming from a cross toolchain can corrupt a Mach-O in place, so the
    # call is best-effort and the result is validated against a pre-strip copy.
    staged_app = staging / "Beacon.app" / "MacOS" / BIN_NAME
    bin_backup = staged_app.with_name(BIN_NAME + ".prestrip")
    strip = shutil.which("strip")
    if strip and staged_app.is_file():
        shutil.copy2(str(staged_app), str(bin_backup))
        before = staged_app.stat().st_size
        # -x (strip local symbols) is understood by cctools and llvm-strip.
        run([str(strip), "-x", str(staged_app)], check=False)
        if _is_macho(staged_app):
            log("stripped %s: %d -> %d bytes"
                % (staged_app, before, staged_app.stat().st_size))
        else:
            log("WARNING: strip damaged %s; restoring it" % staged_app)
            _ensure_mach_binary(staging / "Beacon.app", bin_backup)

    # Deploy Qt frameworks and plugins via macdeployqt if available.
    qt_root = Path(qt_dir) if qt_dir else _find_qt_on_macos()
    if qt_root:
        macdeployqt = qt_root / "bin" / "macdeployqt"
        if macdeployqt.is_file():
            log("--- Deploying Qt runtime (macdeployqt) ---")
            app = staging / "Beacon.app"
            # -qmldir 是必须的：它让 macdeployqt 运行 qmlimportscanner，把
            # QML 模块（QtQuick、QtQuick.Controls 及其各 style 插件、
            # Layouts/Dialogs/impl…）复制到 Contents/Resources/qml，并把
            # qt.conf 的 Qml2Imports 指向那里。不做这一步时只有框架和普通
            # 插件被复制，运行时会报 “module QtQuick.Controls is not
            # installed / quickcontrols2 plugin not found”，整个界面空白。
            run([str(macdeployqt), str(app), "-always-overwrite",
                 "-qmldir=%s" % (ROOT / "src" / "qml")])
            # 校验：QML 模块没部署成功就直接失败，避免产出打不开的 .app。
            qml_root = None
            for cand in (app / "Contents" / "Resources" / "qml",
                         app / "Contents" / "PlugIns" / "qml"):
                if (cand / "QtQuick" / "Controls" / "qmldir").is_file():
                    qml_root = cand
                    break
            if qml_root is None:
                raise PackError(
                    "macdeployqt did not deploy the Qt QML modules "
                    "(QtQuick/Controls missing in %s)" % app)
            ctrl_dir = qml_root / "QtQuick" / "Controls"
            ctrl_plugin = list(ctrl_dir.glob("*qtquickcontrols2plugin*"))
            if not ctrl_plugin:
                raise PackError(
                    "QtQuick.Controls native plugin missing in %s; the app "
                    "would start with an empty window" % ctrl_dir)
            ctrl_submodules = sorted(
                p.name for p in ctrl_dir.iterdir()
                if p.is_dir() and (p / "qmldir").is_file())
            log("QML modules deployed to %s (plugin: %s, Controls sub-modules: %s)"
                % (qml_root, ctrl_plugin[0].name,
                   ", ".join(ctrl_submodules) or "none"))
            # QQuickStyle::setStyle("macOS") 在运行时选样式，import scanner
            # 看不到该依赖；macOS style 模块缺失时界面会退回 Basic 样式。
            if not any(s.lower() == "macos" for s in ctrl_submodules):
                log("WARNING: QtQuick.Controls macOS style not deployed; "
                    "the app will fall back to the Basic style")
        else:
            log("WARNING: macdeployqt not found at %s" % macdeployqt)
    else:
        log("WARNING: Qt root not found on macOS; frameworks may be incomplete")

    # Copy runtime assets into the standard bundle path:
    #   Beacon.app/Contents/Resources/  (NOT top-level, which is not a valid
    #   location for a macOS app bundle and causes duplicate Resources dirs).
    resources = staging / "Beacon.app" / "Contents" / "Resources"
    resources.mkdir(parents=True, exist_ok=True)
    copy_mirrors_json(resources / "mirrors.json")
    write_version_file(resources / "version.txt", version)
    # Bundle icon used by Dock / Finder.
    icns_src = ROOT / "resources" / "app.icns"
    if icns_src.is_file():
        shutil.copy2(str(icns_src), str(resources / "app.icns"))
        log("copied app.icns -> Contents/Resources/app.icns (%d bytes)" %
            icns_src.stat().st_size)
    else:
        log("WARNING: resources/app.icns missing — Dock icon may not appear")

    # Final .app lives in dist/. The bundle is always called "Beacon.app" (a
    # Mac user drags this single name into /Applications); only the release
    # archive carries the architecture suffix. Keeping the arch in the bundle
    # name also made the updater swap "Beacon-arm64.app" in place of the real
    # "Beacon.app" when both builds were packaged into one directory.
    final_app = dist / "Beacon.app"
    if final_app.exists():
        shutil.rmtree(final_app)
    staging_dir = staging / "Beacon.app"
    shutil.move(str(staging_dir), str(final_app))
    shutil.rmtree(staging, ignore_errors=True)

    # The pre-strip copy (already superseded by macdeployqt's install-name
    # rewrites) must not ship inside the bundle.
    stale_backup = final_app / "Contents" / "MacOS" / (BIN_NAME + ".prestrip")
    if stale_backup.is_file():
        stale_backup.unlink()

    # Never ship a bundle whose main executable is missing, truncated, or
    # lacking the execute bit.
    _ensure_mach_binary(final_app)

    # Thin fat binaries to a single arch before reporting completion.
    # CI builds often produce x86_64/arm64 universal binaries; thinning shrinks
    # the bundle and avoids Gatekeeper/Apple notarisation warnings about mixed-
    # arch runs on machines of one flavour. Requires lipo (Xcode command-line).
    if shutil.which("lipo"):
        candidates = []
        bin_e = final_app / "MacOS" / BIN_NAME
        if bin_e.is_file():
            candidates.append(bin_e)
        frameworks_dir = final_app / "Contents" / "Frameworks"
        if frameworks_dir.is_dir():
            candidates += list(frameworks_dir.glob("*.framework/Versions/*/Qt*"))
        plugins_dir = final_app / "Contents" / "PlugIns"
        if plugins_dir.is_dir():
            candidates += list(plugins_dir.rglob("*.so")) + list(plugins_dir.rglob("*.dylib"))
        qml_resources = final_app / "Contents" / "Resources" / "qml"
        if qml_resources.is_dir():
            candidates += list(qml_resources.rglob("*.so")) + list(qml_resources.rglob("*.dylib"))
        thinned = 0
        for p in candidates:
            tmp = p.with_name(p.name + ".thin")
            try:
                out = run(["lipo", "-info", str(p)], capture=True, check=False)
                if out and "arm64" in out and "x86_64" in out:
                    # Write to a sibling first: lipo creates a new file, so
                    # thinning in place would drop the original mode bits (and
                    # a failure halfway would truncate the input).
                    if tmp.exists():
                        tmp.unlink()
                    mode = p.stat().st_mode
                    run(["lipo", "-thin", arch_suffix, str(p), "-output", str(tmp)])
                    os.chmod(tmp, mode)
                    os.replace(str(tmp), str(p))
                    log("thinned %s -> %s" % (p.name, arch_suffix))
                    thinned += 1
            except Exception as e:
                log("WARNING: lipo failed for %s: %s" % (p.name, e))
                try:
                    if tmp.exists():
                        tmp.unlink()
                except OSError:
                    pass
        if thinned:
            log("thinned %d universal binary(s) to %s" % (thinned, arch_suffix))
    else:
        log("INFO: lipo not found — skipping thin (run on macOS or install Xcode CLT)")

    # Final gate: the main executable must still be a Mach-O with +x.
    _ensure_mach_binary(final_app)

    # Download artefacts carry a quarantine flag that makes Gatekeeper report
    # the bundle as damaged/unopenable. Strip extended attributes in-place so a
    # locally produced .app launches immediately.
    if shutil.which("xattr"):
        run(["xattr", "-cr", str(final_app)], check=False)

    # strip/lipo rewrote Mach-O files, which invalidates any existing code
    # signature. arm64 macOS refuses to run an unsigned/mis-signed binary, so
    # re-sign the bundle ad-hoc as the very last step (a no-op for codes that
    # were already signed, but it cannot be skipped after modifying the binary).
    if shutil.which("codesign"):
        run(["codesign", "--force", "--deep", "--sign", "-", str(final_app)],
            check=False)
        log("ad-hoc signed %s" % final_app)
    else:
        log("WARNING: codesign not found; arm64 macOS may refuse to launch "
            "the unsigned bundle")

    # Release archive used by both fresh downloads and the auto-updater.
    # ``ditto`` preserves Unix permissions and symlinks; GitHub's
    # upload-artifact (and zip tools on non-macOS hosts) normalise every file
    # to 0644, which turns Contents/MacOS/Beacon into a non-executable file
    # that macOS reports as "not a Unix executable". Shipping our own zip keeps
    # the +x bit intact all the way to the release asset.
    zip_arch = "arm64" if arch_suffix == "arm64" else "intel"
    zip_path = dist / ("Beacon-mac-%s.zip" % zip_arch)
    if zip_path.exists():
        zip_path.unlink()
    ditto = shutil.which("ditto")
    if ditto:
        run([ditto, "-c", "-k", "--keepParent", str(final_app), str(zip_path)])
        log("packed %s (%d bytes)" % (zip_path, zip_path.stat().st_size))
        # Verify the mode actually made it into the archive before we claim
        # success: this is exactly the failure mode users hit at launch time.
        try:
            with zipfile.ZipFile(zip_path) as zf:
                entry = next((i for i in zf.infolist()
                              if i.filename.endswith("Contents/MacOS/" + BIN_NAME)),
                             None)
            if entry is None:
                raise PackError(
                    "%s does not contain Contents/MacOS/%s"
                    % (zip_path, BIN_NAME))
            if not ((entry.external_attr >> 16) & 0o111):
                raise PackError(
                    "%s stores Contents/MacOS/%s without the execute bit"
                    % (zip_path, BIN_NAME))
        except PackError:
            raise
        except Exception as e:
            log("WARNING: could not verify executable bit in %s: %s"
                % (zip_path, e))
    else:
        log("WARNING: ditto not found; macOS release zip not created")

    log("=== macOS package done ===")
    log("  %s (%d bytes)" % (final_app,
        sum(f.stat().st_size for f in final_app.rglob("*") if f.is_file())))


# ----------------------------------------------------------------- main ----

def parse_args():
    p = argparse.ArgumentParser(
        description="Build and package Beacon for the current platform.")
    p.add_argument("--version", help="release version (default: from CMakeLists.txt)")
    p.add_argument("--debug", action="store_true", help="build Debug instead of Release")
    p.add_argument("--build-dir", help="CMake build directory (default: build / build-linux)")
    p.add_argument("--qt-dir", help="Qt root directory (override cache/env discovery)")
    p.add_argument("--mingw-bin", help="directory containing windres/gcc (Windows)")
    p.add_argument("--work-dir", default="build-linux",
                   help="Linux build working directory (default: build-linux)")
    p.add_argument("--dist-dir", default="dist", help="output directory (default: dist)")
    p.add_argument("--arch", default=None,
                   help="override architecture suffix (e.g. arm64, x86_64); defaults to host machine arch")
    p.add_argument("--jobs", type=int, default=os.cpu_count() or 4,
                   help="parallel build jobs (default: cpu count)")
    p.add_argument("--msvc", action="store_true",
                   help="use Visual Studio generator instead of Ninja (CI)")
    p.add_argument("--vcpkg", default=None,
                   help="path to vcpkg root (auto-detected from VCPKG_ROOT env or common paths)")
    p.add_argument("--skip-build", action="store_true",
                   help="skip configure/build (requires existing build artifacts)")
    p.add_argument("--osx-arch", choices=["arm64", "x86_64"], default="arm64",
                   help="macOS target architecture (default: arm64)")
    p.add_argument("--mac-dist-dir", default=None,
                   help="macOS dist output directory (overrides --dist-dir for macOS builds only; "
                        "use to avoid overwriting between arm64 and x86_64 builds)")
    p.add_argument("--proxy", default=os.environ.get("GH_PROXY") or DEFAULT_PROXY,
                   help="GitHub download proxy prefix (default: %s)" % DEFAULT_PROXY)
    p.add_argument("--no-proxy", action="store_true",
                   help="download GitHub releases directly, bypassing the proxy")
    return p.parse_args()


def main():
    args = parse_args()
    if args.no_proxy:
        args.proxy = ""
    version = resolve_version(args)
    plat = detect_platform()

    if plat == "windows":
        build_dir = Path(args.build_dir) if args.build_dir else ROOT / "build"
        qt_dir = resolve_qt_dir(args, build_dir)
        build_windows(args, version, build_dir, qt_dir)
    elif plat == "linux":
        build_dir = Path(args.build_dir) if args.build_dir else ROOT / "build-linux"
        qt_dir = resolve_qt_dir(args, build_dir)
        build_linux(args, version, build_dir, qt_dir)
    else:
        build_dir = Path(args.build_dir) if args.build_dir else ROOT / "build-mac-arm64"
        qt_dir = args.qt_dir or os.environ.get("QT_DIR")
        build_macos(args, version, qt_dir, arch_suffix=args.osx_arch)


if __name__ == "__main__":
    try:
        main()
    except PackError as e:
        print("ERROR: %s" % e, file=sys.stderr)
        sys.exit(1)
    except subprocess.CalledProcessError as e:
        print("ERROR: command failed with exit code %d" % e.returncode, file=sys.stderr)
        sys.exit(e.returncode)