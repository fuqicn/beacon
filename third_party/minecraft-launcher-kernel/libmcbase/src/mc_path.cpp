/*
 * MIT License
 *
 * Copyright (c) 2026 fuqicn
 *
 * SPDX-License-Identifier: MIT
 */
#include "mc_path.h"
#include "mc_str.h"
#include <mc_log.h>
#include <cstdlib>
#include <cstring>
#include <cerrno>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <direct.h>
#include <sys/stat.h>
#else
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <dirent.h>
#include <limits.h>
#include <stdio.h>
#endif

#ifdef __APPLE__
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QProcess>
#include <QtCore/QString>
#include <QtCore/QStringList>
#endif

// ---------------------------------------------------------------------------
// Fast native UTF-8 path helpers.  Paths are manipulated as UTF-8 byte strings
// (the separators and drive prefixes are ASCII) and converted to UTF-16 only
// for the Win32 filesystem calls, which avoids constructing QDir/QFileInfo/
// QString objects on every call.
// ---------------------------------------------------------------------------

namespace {

inline bool is_sep(char c) {
#ifdef _WIN32
    return c == '/' || c == '\\';
#else
    return c == '/';
#endif
}

inline char native_sep() {
#ifdef _WIN32
    return '\\';
#else
    return '/';
#endif
}

inline bool is_ascii(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)s[i] >= 0x80) return false;
    return true;
}

#ifdef _WIN32
static std::wstring to_wide(const char *s) {
    if (!s) return std::wstring();
    size_t len = strlen(s);
    if (len == 0) return std::wstring();
    if (is_ascii(s, len)) {
        std::wstring w;
        w.resize(len);
        for (size_t i = 0; i < len; i++) w[i] = (wchar_t)(unsigned char)s[i];
        return w;
    }
    int n = MultiByteToWideChar(CP_UTF8, 0, s, (int)len, nullptr, 0);
    if (n <= 0) {
        // Fall back to the ANSI code page for legacy paths, like fopen did.
        n = MultiByteToWideChar(CP_ACP, 0, s, (int)len, nullptr, 0);
        if (n <= 0) return std::wstring();
        std::wstring w;
        w.resize((size_t)n);
        MultiByteToWideChar(CP_ACP, 0, s, (int)len, &w[0], n);
        return w;
    }
    std::wstring w;
    w.resize((size_t)n);
    MultiByteToWideChar(CP_UTF8, 0, s, (int)len, &w[0], n);
    return w;
}

static void from_wide(const wchar_t *w, int n, std::string &out) {
    if (n <= 0) { out.clear(); return; }
    bool ascii = true;
    for (int i = 0; i < n; i++)
        if ((unsigned)w[i] >= 0x80) { ascii = false; break; }
    if (ascii) {
        out.resize((size_t)n);
        for (int i = 0; i < n; i++) out[(size_t)i] = (char)w[i];
        return;
    }
    int len = WideCharToMultiByte(CP_UTF8, 0, w, n, nullptr, 0, nullptr, nullptr);
    if (len <= 0) { out.clear(); return; }
    out.resize((size_t)len);
    WideCharToMultiByte(CP_UTF8, 0, w, n, &out[0], len, nullptr, nullptr);
}
#endif

static std::string current_dir() {
#ifdef _WIN32
    DWORD need = GetCurrentDirectoryW(0, nullptr);
    if (need > 0) {
        std::vector<wchar_t> buf((size_t)need + 1);
        DWORD got = GetCurrentDirectoryW(need + 1, buf.data());
        if (got > 0 && got <= need) {
            std::string out;
            from_wide(buf.data(), (int)got, out);
            return out;
        }
    }
    char buf[MAX_PATH];
    if (_getcwd(buf, sizeof(buf))) return buf;
    return ".";
#else
    char buf[PATH_MAX];
    if (getcwd(buf, sizeof(buf))) return buf;
    return ".";
#endif
}

static bool is_drive_abs(const char *p) {
#ifdef _WIN32
    return p && ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) &&
           p[1] == ':' && is_sep(p[2]);
#else
    (void)p;
    return false;
#endif
}

static bool is_unc(const char *p) {
    return p && is_sep(p[0]) && is_sep(p[1]);
}

static bool is_abs_path(const char *p) {
#ifdef _WIN32
    if (!p || !p[0]) return false;
    if (is_drive_abs(p)) return true;
    if (is_unc(p)) return true;
    // A single leading slash is rooted on the current drive; QDir treats it
    // as absolute when joining.
    if (is_sep(p[0])) return true;
    return false;
#else
    return p && p[0] == '/';
#endif
}

// Extract the drive prefix (e.g. "C:") of an absolute or rooted path, if any.
static std::string drive_of(const char *p) {
#ifdef _WIN32
    if (p && ((p[0] >= 'A' && p[0] <= 'Z') || (p[0] >= 'a' && p[0] <= 'z')) && p[1] == ':')
        return std::string(p, 2);
#else
    (void)p;
#endif
    return std::string();
}

// Convert separators in-place to the native separator.
static void to_native_seps(std::string &s) {
#ifdef _WIN32
    for (size_t i = 0; i < s.size(); i++)
        if (s[i] == '/') s[i] = '\\';
#endif
}

static void to_forward_seps(std::string &s) {
#ifdef _WIN32
    for (size_t i = 0; i < s.size(); i++)
        if (s[i] == '\\') s[i] = '/';
#endif
}

// Build the absolute (uncleaned) form of a relative path, matching
// QDir::absoluteFilePath's behavior of prepending the current directory.
static std::string make_absolute_raw(const char *p) {
    if (!p || !p[0]) return current_dir();
#ifdef _WIN32
    // Rooted path without drive ("/foo"): anchor it on the current drive.
    if (is_sep(p[0]) && !is_unc(p) && !is_drive_abs(p)) {
        std::string cwd = current_dir();
        std::string drv = drive_of(cwd.c_str());
        if (drv.empty()) drv = "C:";
        std::string r = drv;
        r.push_back(native_sep());
        const char *q = p;
        while (is_sep(*q)) q++;
        r += q;
        return r;
    }
#endif
    if (is_abs_path(p)) return std::string(p);
    std::string r = current_dir();
    if (r.empty() || !is_sep(r[r.size() - 1])) r.push_back(native_sep());
    r += p;
    return r;
}

// Clean a path similarly to QDir::cleanPath, returning native separators on
// Windows (forward slashes elsewhere).  `abs_path` must already be absolute.
static std::string clean_abs_path(const std::string &input) {
    if (input.empty()) return std::string();
    std::string s = input;
    to_forward_seps(s);

    bool trailing_sep = false;
    if (!s.empty() && s[s.size() - 1] == '/') {
        trailing_sep = true;
        while (!s.empty() && s[s.size() - 1] == '/') s.pop_back();
        if (s.size() == 2 && s[1] == ':') trailing_sep = false; // drive root
    }

    std::string prefix;
    size_t pos = 0;
#ifdef _WIN32
    if (s.size() >= 3 && s[1] == ':' && s[2] == '/') {
        prefix = s.substr(0, 3);
        pos = 3;
    } else if (s.size() >= 2 && s[1] == ':') {
        prefix = s.substr(0, 2);
        pos = 2;
    } else if (s.size() >= 2 && s[0] == '/' && s[1] == '/') {
        // UNC path: //server/share
        prefix = "//";
        pos = 2;
    } else if (!s.empty() && s[0] == '/') {
        prefix = "/";
        pos = 1;
    }
#else
    if (!s.empty() && s[0] == '/') {
        prefix = "/";
        pos = 1;
    }
#endif

    std::vector<std::pair<size_t, size_t>> parts; // offset,length in s
    size_t i = pos;
    while (i < s.size()) {
        while (i < s.size() && s[i] == '/') i++;
        if (i >= s.size()) break;
        size_t start = i;
        while (i < s.size() && s[i] != '/') i++;
        size_t len = i - start;
        if (len == 1 && s[start] == '.') {
            continue;
        }
        if (len == 2 && s[start] == '.' && s[start + 1] == '.') {
#ifdef _WIN32
            // Do not pop past the UNC share root; for normal roots just stop.
            if (!parts.empty()) {
                bool at_unc_root = (prefix == "//" && parts.size() <= 2);
                if (!at_unc_root) parts.pop_back();
            }
#else
            if (!parts.empty()) parts.pop_back();
#endif
            continue;
        }
        parts.push_back(std::make_pair(start, len));
    }

    std::string out = prefix;
    for (size_t k = 0; k < parts.size(); k++) {
        if (!out.empty() && out[out.size() - 1] != '/') out.push_back('/');
        else if (out.empty() && k > 0) out.push_back('/');
        out.append(s, parts[k].first, parts[k].second);
    }
    if (out.empty()) {
#ifdef _WIN32
        out = prefix.empty() ? "\\" : prefix;
#else
        out = "/";
#endif
    }
    if (trailing_sep && out[out.size() - 1] != '/') out.push_back('/');
    to_native_seps(out);
    return out;
}

static bool write_out(const std::string &s, char *out, size_t out_size) {
    if (s.size() >= out_size) return false;
    memcpy(out, s.data(), s.size());
    out[s.size()] = '\0';
    return true;
}

} // namespace

int mc_path_join(const char *a, const char *b, char *out, size_t out_size) {
    if (!a || !b || !out || out_size == 0) return 0;

    std::string result;
#ifdef _WIN32
    if (is_drive_abs(b) || is_unc(b)) {
        result = b;
    } else if (is_sep(b[0])) {
        // Root-relative path: keep the drive of `a` when present.
        std::string base = make_absolute_raw(a);
        std::string drv = drive_of(base.c_str());
        if (drv.empty()) drv = drive_of(current_dir().c_str());
        result = drv;
        result.push_back('\\');
        const char *q = b;
        while (is_sep(*q)) q++;
        result += q;
    } else {
        std::string base = make_absolute_raw(a);
        if (b[0]) {
            while (base.size() > 1 && is_sep(base[base.size() - 1]) &&
                   !(base.size() == 3 && base[1] == ':')) {
                base.pop_back();
            }
            if (!base.empty() && !is_sep(base[base.size() - 1]))
                base.push_back('\\');
            base += b;
        }
        result = base;
    }
    to_native_seps(result);
#else
    if (b[0] == '/') {
        result = b;
    } else {
        std::string base = make_absolute_raw(a);
        if (b[0]) {
            while (base.size() > 1 && base[base.size() - 1] == '/') base.pop_back();
            if (!base.empty() && base[base.size() - 1] != '/') base.push_back('/');
            base += b;
        }
        result = base;
    }
#endif
    if (!write_out(result, out, out_size)) return 0;
    return 1;
}

int mc_path_join3(const char *a, const char *b, const char *c, char *out, size_t out_size) {
    if (!a || !b || !c || !out || out_size == 0) return 0;
    char tmp[MC_PATH_MAX];
    if (!mc_path_join(a, b, tmp, sizeof(tmp))) return 0;
    return mc_path_join(tmp, c, out, out_size);
}

int mc_path_join4(const char *a, const char *b, const char *c, const char *d, char *out, size_t out_size) {
    if (!a || !b || !c || !d || !out || out_size == 0) return 0;
    char tmp[MC_PATH_MAX];
    if (!mc_path_join(a, b, tmp, sizeof(tmp))) return 0;
    char tmp2[MC_PATH_MAX];
    if (!mc_path_join(tmp, c, tmp2, sizeof(tmp2))) return 0;
    return mc_path_join(tmp2, d, out, out_size);
}

const char *mc_path_filename(const char *path) {
    if (!path) return NULL;
    const char *p = strrchr(path, '\\');
    const char *p2 = strrchr(path, '/');
    if (p2 > p) p = p2;
    return p ? p + 1 : path;
}

const char *mc_path_extension(const char *path) {
    const char *name = mc_path_filename(path);
    if (!name) return NULL;
    const char *dot = strrchr(name, '.');
    return dot ? dot : "";
}

int mc_path_dirname(const char *path, char *out, size_t out_size) {
    if (!path || !out || out_size == 0) return 0;
    if (!path[0]) { out[0] = '\0'; return 1; }

    std::string p = path;
    to_forward_seps(p);
#ifdef _WIN32
    // Resolve a rooted path on the current drive to a full path for output.
    if (!p.empty() && p[0] == '/') {
        if (p.size() >= 2 && p[1] == '/') {
            // UNC path
        } else {
            std::string cwd = current_dir();
            to_forward_seps(cwd);
            std::string drv = drive_of(cwd.c_str());
            if (!drv.empty()) p = drv + p;
        }
    }
#endif
    bool was_absolute = false;
    if (is_abs_path(p.c_str())) was_absolute = true;
    std::string full;
    if (was_absolute) {
        full = p;
    } else {
        full = current_dir();
        to_forward_seps(full);
        if (!full.empty() && full[full.size() - 1] != '/') full.push_back('/');
        full += p;
    }

    // A trailing slash denotes a directory whose absolutePath is itself.
    bool ends_sep = !full.empty() && full[full.size() - 1] == '/';
    if (ends_sep) {
        while (full.size() > 1 && full[full.size() - 1] == '/') full.pop_back();
        // Keep drive root "C:/".
        if (full.size() == 2 && full[1] == ':') full.push_back('/');
    } else {
        size_t slash = full.find_last_of('/');
        if (slash == std::string::npos) {
            full.clear();
        } else if (slash == 0) {
#ifdef _WIN32
            std::string drv = drive_of(full.c_str());
            if (!drv.empty()) full = drv + "/";
            else full = "/";
#else
            full = "/";
#endif
        } else {
            full.resize(slash);
            if (full.size() == 2 && full[1] == ':') full.push_back('/');
        }
    }

    std::string result = full.empty() ? std::string() : clean_abs_path(full);
#ifdef _WIN32
    to_forward_seps(result);
#endif
    if (!write_out(result, out, out_size)) {
        // Fallback: manual dirname, matching the original truncated-buffer path.
        size_t len = strlen(path);
        if (len == 0) { out[0] = '\0'; return 1; }
        const char *p2 = path + len - 1;
        while (p2 > path && (*p2 == '\\' || *p2 == '/')) p2--;
        while (p2 > path && *(p2 - 1) != '\\' && *(p2 - 1) != '/') p2--;
        if (p2 == path) {
            if (len >= out_size) return 0;
            memcpy(out, path, len + 1);
            return 1;
        }
        size_t dirlen = p2 - path;
        if (dirlen >= out_size) return 0;
        memcpy(out, path, dirlen);
        out[dirlen] = '\0';
        return 1;
    }
    return 1;
}

int mc_path_normalize(const char *path, char *out, size_t out_size) {
    if (!path || !out || out_size == 0) return 0;
    if (!path[0]) { out[0] = '\0'; return 1; }
    std::string abs = make_absolute_raw(path);
    std::string result = clean_abs_path(abs);
    if (!write_out(result, out, out_size)) return 0;
    return 1;
}

int mc_path_exists(const char *path) {
    if (!path || !path[0]) return 0;
#ifdef _WIN32
    std::wstring w = to_wide(path);
    if (w.empty()) return 0;
    DWORD attrs = GetFileAttributesW(w.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES ? 1 : 0;
#else
    struct stat st;
    return stat(path, &st) == 0 ? 1 : 0;
#endif
}

int mc_path_isdir(const char *path) {
    if (!path || !path[0]) return 0;
#ifdef _WIN32
    std::wstring w = to_wide(path);
    if (w.empty()) return 0;
    DWORD attrs = GetFileAttributesW(w.c_str());
    return (attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) ? 1 : 0;
#else
    struct stat st;
    return (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) ? 1 : 0;
#endif
}

int mc_path_mkdir(const char *path) {
    if (!path) return 0;
    if (mc_path_exists(path)) return 1;
#ifdef _WIN32
    std::wstring w = to_wide(path);
    if (w.empty()) return 0;
    return CreateDirectoryW(w.c_str(), nullptr) ? 1 : 0;
#else
    return mkdir(path, 0777) == 0 ? 1 : 0;
#endif
}

int mc_path_mkdir_p(const char *path) {
    if (!path) return 0;
    if (mc_path_exists(path)) return 1;
    if (!path[0]) return 0;

    std::string p = path;
    to_native_seps(p);
    // Create each prefix component in order.
    size_t start = 0;
#ifdef _WIN32
    if (p.size() >= 3 && p[1] == ':' && is_sep(p[2])) start = 3;
    else if (p.size() >= 2 && is_sep(p[0]) && is_sep(p[1])) {
        // UNC: skip //server/share
        size_t pos = 2;
        for (int k = 0; k < 2 && pos <= p.size(); k++) {
            size_t next = p.find_first_of("\\/", pos);
            if (next == std::string::npos) { pos = p.size(); break; }
            pos = next + 1;
        }
        start = pos;
    }
#else
    if (!p.empty() && p[0] == '/') start = 1;
#endif
    for (size_t i = start; i <= p.size(); i++) {
        if (i == p.size() || is_sep(p[i])) {
            if (i == start) continue;
            std::string part = p.substr(0, i);
            if (part.empty()) continue;
#ifdef _WIN32
            std::wstring w = to_wide(part.c_str());
            if (!w.empty() && !CreateDirectoryW(w.c_str(), nullptr)) {
                DWORD err = GetLastError();
                if (err != ERROR_ALREADY_EXISTS) return 0;
            }
#else
            if (mkdir(part.c_str(), 0777) != 0 && errno != EEXIST) return 0;
#endif
        }
    }
    return mc_path_exists(path) ? 1 : (mc_path_isdir(path) ? 1 : 0);
}

#if defined(_WIN32)
static bool remove_tree_wide(const std::wstring &dir) {
    std::wstring pattern = dir;
    if (!pattern.empty() && pattern[pattern.size() - 1] != L'\\' && pattern[pattern.size() - 1] != L'/')
        pattern.push_back(L'\\');
    pattern += L'*';
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern.c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            std::wstring child = dir;
            if (!child.empty() && child[child.size() - 1] != L'\\' && child[child.size() - 1] != L'/')
                child.push_back(L'\\');
            child += fd.cFileName;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
                    remove_tree_wide(child);
                else
                    RemoveDirectoryW(child.c_str());
            } else {
                SetFileAttributesW(child.c_str(), FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(child.c_str());
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    return RemoveDirectoryW(dir.c_str()) != 0;
}
#else
static bool remove_tree_posix(const std::string &dir) {
    DIR *d = opendir(dir.c_str());
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != nullptr) {
            if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
            std::string child = dir + "/" + de->d_name;
            struct stat st;
            if (lstat(child.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) remove_tree_posix(child);
            else unlink(child.c_str());
        }
        closedir(d);
    }
    return rmdir(dir.c_str()) == 0;
}
#endif

int mc_path_rmdir_recursive(const char *path) {
    if (!path || !mc_path_exists(path)) return 1;
#ifdef _WIN32
    std::wstring w = to_wide(path);
    if (w.empty()) return 0;
    return remove_tree_wide(w) ? 1 : 0;
#else
    return remove_tree_posix(path) ? 1 : 0;
#endif
}

int mc_path_appdata(char *out, size_t out_size) {
#ifdef _WIN32
    // Intended location: %APPDATA%\mclauncher.  Using the environment (or the
    // shell API fallback) keeps this deterministic regardless of whether a
    // QCoreApplication has been constructed yet.
    std::string base;
    wchar_t wbuf[MAX_PATH * 4];
    DWORD n = GetEnvironmentVariableW(L"APPDATA", wbuf, (DWORD)(sizeof(wbuf) / sizeof(wbuf[0])));
    if (n > 0 && n < sizeof(wbuf) / sizeof(wbuf[0])) {
        from_wide(wbuf, (int)n, base);
    } else {
        HMODULE shell = LoadLibraryW(L"shell32.dll");
        if (shell) {
            typedef HRESULT (WINAPI *SHGetFolderPathW_t)(HWND, int, HANDLE, DWORD, LPWSTR);
            SHGetFolderPathW_t fn = (SHGetFolderPathW_t)(void *)GetProcAddress(shell, "SHGetFolderPathW");
            if (fn && SUCCEEDED(fn(nullptr, 0x001a /*CSIDL_APPDATA*/, nullptr, 0, wbuf))) {
                from_wide(wbuf, (int)wcslen(wbuf), base);
            }
        }
    }
    if (base.empty()) return 0;
    while (!base.empty() && (base[base.size() - 1] == '\\' || base[base.size() - 1] == '/'))
        base.pop_back();
    base += "\\mclauncher";
    if (!write_out(base, out, out_size)) return 0;
    return 1;
#else
    std::string base;
#ifdef __APPLE__
    const char *home = getenv("HOME");
    if (!home || !*home) return 0;
    base = home;
    base += "/Library/Application Support/mclauncher";
#else
    const char *xdg = getenv("XDG_DATA_HOME");
    if (xdg && *xdg) {
        base = xdg;
        while (base.size() > 1 && base[base.size() - 1] == '/') base.pop_back();
        base += "/mclauncher";
    } else {
        const char *home = getenv("HOME");
        if (!home || !*home) return 0;
        base = home;
        base += "/.local/share/mclauncher";
    }
#endif
    if (!write_out(base, out, out_size)) return 0;
    return 1;
#endif
}

int mc_path_temp(char *out, size_t out_size) {
#ifdef _WIN32
    wchar_t wbuf[MAX_PATH * 4];
    DWORD n = GetTempPathW((DWORD)(sizeof(wbuf) / sizeof(wbuf[0])), wbuf);
    if (n == 0 || n >= sizeof(wbuf) / sizeof(wbuf[0])) return 0;
    std::string s;
    from_wide(wbuf, (int)n, s);
    while (s.size() > 1 && (s[s.size() - 1] == '\\' || s[s.size() - 1] == '/'))
        s.pop_back();
    // QDir::tempPath historically returns forward slashes on Windows.
    to_forward_seps(s);
    if (!write_out(s, out, out_size)) return 0;
    return 1;
#else
    const char *tmp = getenv("TMPDIR");
    if (!tmp || !*tmp) tmp = "/tmp";
    std::string s = tmp;
    while (s.size() > 1 && s[s.size() - 1] == '/') s.pop_back();
    return write_out(s, out, out_size) ? 1 : 0;
#endif
}

int mc_path_exe_dir(char *out, size_t out_size) {
#ifdef _WIN32
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), (DWORD)buf.size());
        if (n == 0) break;
        if (n < buf.size() - 1) {
            std::string full;
            from_wide(buf.data(), (int)n, full);
            size_t slash = full.find_last_of("\\/");
            if (slash != std::string::npos) full.resize(slash);
            to_native_seps(full);
            return write_out(full, out, out_size) ? 1 : 0;
        }
        if (buf.size() >= 65536) break;
        buf.resize(buf.size() * 2);
    }
    std::string cwd = current_dir();
    to_native_seps(cwd);
    return write_out(cwd, out, out_size) ? 1 : 0;
#elif defined(__linux__)
    char buf[PATH_MAX];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        char *slash = strrchr(buf, '/');
        if (slash) *slash = '\0';
        return write_out(std::string(buf), out, out_size) ? 1 : 0;
    }
    std::string cwd = current_dir();
    return write_out(cwd, out, out_size) ? 1 : 0;
#else
    std::string cwd = current_dir();
    return write_out(cwd, out, out_size) ? 1 : 0;
#endif
}

long mc_path_filesize(const char *path) {
    if (!path || !path[0]) return -1;
#ifdef _WIN32
    std::wstring w = to_wide(path);
    if (w.empty()) return -1;
    WIN32_FILE_ATTRIBUTE_DATA data;
    if (!GetFileAttributesExW(w.c_str(), GetFileExInfoStandard, &data)) return -1;
    LARGE_INTEGER sz;
    sz.HighPart = (LONG)data.nFileSizeHigh;
    sz.LowPart = (DWORD)data.nFileSizeLow;
    return (long)sz.QuadPart;
#else
    struct stat st;
    if (stat(path, &st) != 0) return -1;
    return (long)st.st_size;
#endif
}

// ---- execute-bit helpers for native libraries ----

#ifdef __APPLE__
static bool ends_with_dot_lib(const QString &name) {
    return name.endsWith(".so", Qt::CaseInsensitive)
        || name.endsWith(".dylib", Qt::CaseInsensitive);
}
#endif

void mc_path_set_natives_executable(const char *natives_dir) {
    if (!natives_dir || natives_dir[0] == '\0') return;
#if defined(_WIN32)
    // Windows has no executable permission bits; nothing to do.
    (void)natives_dir;
#elif defined(__APPLE__)
    QDir dir(QString::fromUtf8(natives_dir));
    QStringList dirs = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &sub : dirs) {
        QDir subdir(dir.path() + QDir::separator() + sub);
        QStringList files = subdir.entryList(
            QStringList() << "*.so" << "*.SO" << "*.dylib" << "*.DYLIB",
            QDir::Files, QDir::Name);
        for (const QString &f : files) {
            QFile file(subdir.absoluteFilePath(f));
            QFile::Permissions perms = file.permissions();
            if (!(perms & QFileDevice::ExeOwner)) {
                perms |= QFileDevice::ExeOwner;
                if (!file.setPermissions(perms))
                    mc_warn("Failed to set executable bit: %s", f.toUtf8().constData());
            }
        }
    }
    QStringList topFiles = dir.entryList(
        QStringList() << "*.so" << "*.SO" << "*.dylib" << "*.DYLIB",
        QDir::Files, QDir::Name);
    for (const QString &f : topFiles) {
        QFile file(dir.absoluteFilePath(f));
        QFile::Permissions perms = file.permissions();
        if (!(perms & QFileDevice::ExeOwner)) {
            perms |= QFileDevice::ExeOwner;
            if (!file.setPermissions(perms))
                mc_warn("Failed to set executable bit: %s", f.toUtf8().constData());
        }
    }
#else
    // Linux/POSIX: chmod matching .so/.dylib names.
    struct Walker {
        static bool is_lib(const char *name) {
            size_t n = strlen(name);
            auto ends = [&](const char *ext) {
                size_t e = strlen(ext);
                return n >= e && strcasecmp(name + n - e, ext) == 0;
            };
            return ends(".so") || ends(".dylib");
        }
        static void walk(const std::string &dir) {
            DIR *d = opendir(dir.c_str());
            if (!d) return;
            struct dirent *de;
            while ((de = readdir(d)) != nullptr) {
                if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
                std::string full = dir + "/" + de->d_name;
                struct stat st;
                if (stat(full.c_str(), &st) != 0) continue;
                if (S_ISDIR(st.st_mode)) {
                    walk(full);
                } else if (is_lib(de->d_name)) {
                    if (!(st.st_mode & S_IXUSR)) {
                        if (chmod(full.c_str(), st.st_mode | S_IXUSR) != 0)
                            mc_warn("Failed to set executable bit: %s", de->d_name);
                    }
                }
            }
            closedir(d);
        }
    };
    Walker::walk(natives_dir);
#endif
}

int mc_remove_macos_quarantine(const char *dir) {
#ifdef __APPLE__
    if (!dir || dir[0] == '\0') return 0;
    QDir qdir(QString::fromUtf8(dir));
    QStringList allEntries = qdir.entryList(
        QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
    for (const QString &entry : allEntries) {
        QString fullPath = qdir.absoluteFilePath(entry);
        QFileInfo fi(fullPath);
        if (fi.isDir()) {
            mc_remove_macos_quarantine(fullPath.toUtf8().constData());
            continue;
        }
        if (!ends_with_dot_lib(entry) && entry != "java" && entry != "javac")
            continue;
        QProcess proc;
        proc.setProgram("xattr");
        proc.setArguments(QStringList() << "-d" << "com.apple.quarantine" << fullPath);
        proc.start();
        proc.waitForFinished(3000);
        if (proc.exitCode() != 0)
            mc_debug("xattr removal failed for %s (code=%d)",
                     entry.toUtf8().constData(), proc.exitCode());
    }
    return 0;
#else
    (void)dir;
    return 0;
#endif
}
