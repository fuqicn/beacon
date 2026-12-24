/*
 * MIT License
 *
 * Copyright (c) 2026 fuqicn
 *
 * SPDX-License-Identifier: MIT
 */
#include "mc_java.h"
#include <cstdlib>
#include <cstring>
#include <cstdio>
#include <string>
#include <vector>
#include <algorithm>
#include <thread>
#include <atomic>
#include <deque>

#include <QtCore/QDir>
#include <QtCore/QFileInfo>
#include <QtCore/QProcess>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QtGlobal>

// All filesystem and process access goes through Qt Core so the scanner works
// identically on every platform without platform-specific system libraries.

static QString normalize_dir_path(QString s) {
    s = QDir::fromNativeSeparators(s);
    while (s.size() > 3 && s.endsWith(QLatin1Char('/')))
        s.chop(1);
    return s;
}

static QString join_path(const QString &base, const QString &leaf) {
    if (base.isEmpty()) return leaf;
    if (base.endsWith(QLatin1Char('/'))) return base + leaf;
    return base + QLatin1Char('/') + leaf;
}

static bool is_bin_name(const QString &name) {
#if defined(Q_OS_WIN)
    return name.compare(QStringLiteral("bin"), Qt::CaseInsensitive) == 0;
#else
    return name == QStringLiteral("bin");
#endif
}

static bool ci_contains_any(const QString &value, const char *const *needles) {
    const QString lower = value.toLower();
    for (int i = 0; needles[i]; i++)
        if (lower.contains(QLatin1String(needles[i]))) return true;
    return false;
}

// Prune only well-known cache trees directly below LOCALAPPDATA; Java runtimes
// installed by launchers (Programs, Microsoft/WinGet/jdk, explicit Minecraft
// runtime path, etc.) are still scanned. This avoids walking tens of
// thousands of unrelated cache directories on every invocation.
static bool skip_localappdata_child(const QString &root,
                                    const QString &parent,
                                    const QString &name) {
    if (parent.compare(root, Qt::CaseInsensitive) == 0) {
        static const char *skipped[] = {
            "cache", "npm-cache", "pip", "Packages", "Temp",
            "Google", "EBWebView", "PowerToys", nullptr
        };
        for (int i = 0; skipped[i]; i++)
            if (name.compare(QLatin1String(skipped[i]), Qt::CaseInsensitive) == 0)
                return true;
        return false;
    }
    const QString ms = join_path(root, QStringLiteral("Microsoft"));
    if (parent.compare(ms, Qt::CaseInsensitive) == 0) {
        // Edge/OneDrive/Windows caches live here; keep only Java-looking trees.
        static const char *keep[] = {
            "java", "jdk", "jre", "openjdk", "winget", nullptr
        };
        return !ci_contains_any(name, keep);
    }
    return false;
}

// Below the first two levels of LOCALAPPDATA, only descend into directories
// whose path still looks Java-related. Launcher-installed runtimes always
// carry a jdk/jre/java/runtime-style component; unrelated application data
// (browser caches, Electron stores, game caches, ...) is pruned here instead
// of being walked entry by entry.
static bool path_has_java_hint(const QString &path) {
    static const char *hints[] = {
        "java", "jdk", "jre", "jbr", "jvm", "runtime", "temurin",
        "zulu", "azul", "corretto", "adoptium", "liberica", "graal",
        "openjdk", "winget", "minecraft", "forge", "eclipse",
        "jetbrains", "intellij", "android", "semeru", "dragonwell",
        "kona", "bellsoft", "sapmachine", "oracle", nullptr
    };
    return ci_contains_any(path, hints);
}

static int scan_path_env(std::vector<std::string> &results) {
    const QString path = qEnvironmentVariable("PATH");
    if (path.isEmpty()) return (int)results.size();
#if defined(Q_OS_WIN)
    const QString java_name = QStringLiteral("java.exe");
#else
    const QString java_name = QStringLiteral("java");
#endif
    const QStringList dirs = path.split(QDir::listSeparator(), Qt::SkipEmptyParts);
    for (QString dir : dirs) {
        while (!dir.isEmpty() &&
               (dir.front() == QLatin1Char('"') ||
                dir.front() == QLatin1Char(' ') ||
                dir.front() == QLatin1Char('\t')))
            dir.remove(0, 1);
        while (!dir.isEmpty() &&
               (dir.back() == QLatin1Char('"') ||
                dir.back() == QLatin1Char(' ') ||
                dir.back() == QLatin1Char('\t')))
            dir.chop(1);
        if (dir.isEmpty()) continue;
        const QString exe = QDir(dir).absoluteFilePath(java_name);
        const QFileInfo fi(exe);
        if (fi.exists() && !fi.isDir())
            results.push_back(exe.toUtf8().constData());
    }
#if defined(Q_OS_WIN)
    // "where java" also searches the current directory.
    {
        const QString exe = join_path(QDir::currentPath(), java_name);
        const QFileInfo fi(exe);
        if (fi.exists() && !fi.isDir())
            results.push_back(exe.toUtf8().constData());
    }
#endif
    return (int)results.size();
}

static int scan_directory(const char *root, int max_depth, std::vector<std::string> &results,
                          bool prune_localappdata = false) {
    if (!root || !*root) return (int)results.size();
    const QString rootw = normalize_dir_path(QString::fromUtf8(root));
    if (rootw.isEmpty() || !QFileInfo(rootw).isDir())
        return (int)results.size();

#if defined(Q_OS_WIN)
    const QString java_rel = QStringLiteral("bin/java.exe");
#else
    const QString java_rel = QStringLiteral("bin/java");
#endif

    unsigned hw = std::thread::hardware_concurrency();
    size_t max_threads = hw ? std::min<size_t>((size_t)hw, 8) : 4;
    if (max_threads < 1) max_threads = 1;

    struct ScanTask { QString path; int depth; };
    auto scan_one = [&](const QString &d, int depth,
                        std::vector<std::string> &found,
                        std::vector<ScanTask> &children) {
        QDir dir(d);
        dir.setFilter(QDir::Dirs | QDir::NoDotAndDotDot);
        dir.setSorting(QDir::NoSort);
        const QStringList names = dir.entryList();
        bool has_bin = false;
        for (const QString &name : names) {
            if (is_bin_name(name))
                has_bin = true;
            if (depth + 1 >= max_depth)
                continue;
            const QString child = join_path(d, name);
            if (prune_localappdata) {
                if (skip_localappdata_child(rootw, d, name))
                    continue;
                // Unconditionally walk the first two levels; deeper
                // directories must still look Java-related.
                if (depth + 1 >= 3) {
                    if (!path_has_java_hint(child))
                        continue;
                    children.push_back(ScanTask{child, depth + 1});
                    continue;
                }
            }
            children.push_back(ScanTask{child, depth + 1});
        }
        if (has_bin) {
            const QString exe = join_path(d, java_rel);
            if (QFileInfo::exists(exe))
                found.push_back(exe.toUtf8().constData());
        }
    };

    std::vector<ScanTask> initial;
    scan_one(rootw, 0, results, initial);
    if (initial.empty()) return (int)results.size();

    // For small trees a plain sequential walk avoids thread creation costs.
    // Larger trees share one persistent worker pool across all depths instead
    // of spawning/joining threads on every level.
    if (initial.size() < 12 || max_threads <= 1) {
        std::deque<ScanTask> pending(initial.begin(), initial.end());
        std::vector<ScanTask> children;
        while (!pending.empty()) {
            ScanTask t = std::move(pending.front());
            pending.pop_front();
            children.clear();
            scan_one(t.path, t.depth, results, children);
            for (auto &c : children) pending.push_back(std::move(c));
        }
        return (int)results.size();
    }

    // Partition the top-level subtrees statically across workers. This avoids
    // a shared queue and condition-variable handoff on every directory while
    // still reusing one pool for the whole walk.
    std::atomic<size_t> next_tree{0};
    size_t nt = std::min(max_threads, initial.size());
    std::vector<std::vector<std::string>> thread_found(nt);
    std::vector<std::thread> threads;
    threads.reserve(nt);
    for (size_t ti = 0; ti < nt; ti++) {
        threads.emplace_back([&, ti]() {
            auto &local_found = thread_found[ti];
            std::vector<ScanTask> stack;
            std::vector<ScanTask> children;
            for (;;) {
                size_t j = next_tree.fetch_add(1);
                if (j >= initial.size()) break;
                stack.clear();
                stack.push_back(initial[j]);
                while (!stack.empty()) {
                    ScanTask task = std::move(stack.back());
                    stack.pop_back();
                    children.clear();
                    scan_one(task.path, task.depth, local_found, children);
                    for (auto &c : children) stack.push_back(std::move(c));
                }
            }
        });
    }
    for (auto &t : threads) t.join();
    for (auto &v : thread_found)
        if (!v.empty()) results.insert(results.end(), v.begin(), v.end());
    return (int)results.size();
}

static bool run_version_capture(const char *java_path, std::string &err_out, std::string &out_out) {
    QProcess proc;
    proc.setProcessChannelMode(QProcess::MergedChannels);
    proc.setStandardInputFile(QProcess::nullDevice());
#if defined(Q_OS_WIN)
    proc.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        const unsigned long CREATE_NO_WINDOW = 0x08000000UL;
        args->flags |= CREATE_NO_WINDOW;
    });
#endif
    proc.start(QString::fromUtf8(java_path), QStringList() << QStringLiteral("-version"));
    if (!proc.waitForFinished(5000)) {
        proc.kill();
        proc.waitForFinished(1000);
        return false;
    }
    const QByteArray so = proc.readAllStandardOutput();
    const QByteArray se = proc.readAllStandardError();
    out_out.assign(so.constData(), (size_t)so.size());
    err_out.assign(se.constData(), (size_t)se.size());
    return true;
}

static int parse_java_version(const char *java_path, McJavaRuntime *rt) {
    memset(rt, 0, sizeof(*rt));
    strncpy(rt->path, java_path, sizeof(rt->path) - 1);

    const QString jp = QString::fromUtf8(java_path);
#if defined(Q_OS_WIN)
    const QString javac_name = QStringLiteral("javac.exe");
#else
    const QString javac_name = QStringLiteral("javac");
#endif
    const QString javac_path = join_path(QFileInfo(jp).absolutePath(), javac_name);
    rt->is_jdk = QFileInfo::exists(javac_path) ? 1 : 0;

    std::string err_out, out_out;
    if (!run_version_capture(java_path, err_out, out_out)) return 0;
    if (err_out.empty()) err_out.swap(out_out);
    const char *str = err_out.c_str();

    const char *ver_start = strstr(str, "version \"");
    if (ver_start) {
        ver_start += 9;
        const char *ver_end = strchr(ver_start, '"');
        if (ver_end) {
            size_t vlen = (size_t)(ver_end - ver_start);
            if (vlen < sizeof(rt->version)) {
                memcpy(rt->version, ver_start, vlen);
                rt->version[vlen] = '\0';
            }
            int major = 0, v1 = 0, v2 = 0;
            if (sscanf(ver_start, "%d.%d", &v1, &v2) >= 1) {
                major = (v1 == 1) ? v2 : v1;
            }
            rt->major_version = major;
        }
    }

    rt->is_64bit = (strstr(str, "64-Bit") != nullptr || strstr(str, "64bit") != nullptr ||
                    strstr(str, "amd64") != nullptr || strstr(str, "x64") != nullptr) ? 1 : 0;

    const char *vendor = "Unknown";
    if (strstr(str, "Temurin") || strstr(str, "Eclipse")) vendor = "Eclipse Temurin";
    else if (strstr(str, "Liberica") || strstr(str, "BellSoft")) vendor = "BellSoft Liberica";
    else if (strstr(str, "Zulu") || strstr(str, "Azul")) vendor = "Azul Zulu";
    else if (strstr(str, "Corretto") || strstr(str, "Amazon")) vendor = "Amazon Corretto";
    else if (strstr(str, "Microsoft")) vendor = "Microsoft";
    else if (strstr(str, "Semeru") || strstr(str, "IBM")) vendor = "IBM Semeru";
    else if (strstr(str, "Dragonwell")) vendor = "Alibaba Dragonwell";
    else if (strstr(str, "GraalVM")) vendor = "GraalVM";
    else if (strstr(str, "Java(TM)") || strstr(str, "Oracle")) vendor = "Oracle";
    else if (strstr(str, "Kona")) vendor = "Tencent Kona";
    else if (strstr(str, "JetBrains")) vendor = "JetBrains";
    else if (strstr(str, "OpenJDK")) vendor = "OpenJDK";
    strncpy(rt->vendor, vendor, sizeof(rt->vendor) - 1);
    return 1;
}

int mc_java_find_all(McJavaRuntime *runtimes, int max) {
    if (!runtimes || max <= 0) return 0;
    std::vector<std::string> paths;
    paths.reserve(32);

    scan_path_env(paths);

    {
        const QString cwd = QDir::currentPath();
        if (!cwd.isEmpty()) {
            auto scan_cwd = [&](const QString &leaf, int depth) {
                const QString p = QDir(cwd).absoluteFilePath(leaf);
                scan_directory(p.toUtf8().constData(), depth, paths);
            };
            scan_cwd(QStringLiteral(".runtime"), 4);
            scan_cwd(QStringLiteral("runtime"), 4);
            scan_cwd(QStringLiteral("java-runtime"), 4);
            scan_directory(cwd.toUtf8().constData(), 2, paths);
        }
    }

#if defined(Q_OS_WIN)
    const char *win_common[] = {
        "C:\\Program Files\\Java",
        "C:\\Program Files (x86)\\Java",
        "C:\\Program Files\\Eclipse Adoptium",
        "C:\\Program Files\\Eclipse Foundation",
        "C:\\Program Files\\Microsoft",
    };
    for (const char *p : win_common) scan_directory(p, 4, paths);

    const QString localAppData = qEnvironmentVariable("LOCALAPPDATA");
    if (!localAppData.isEmpty()) {
        const QString lad = normalize_dir_path(localAppData);
        scan_directory(lad.toUtf8().constData(), 6, paths, true);
        const QString msPath = QDir(lad).absoluteFilePath(
            QStringLiteral("Packages/Microsoft.4297127D64EC6_8wekyb3d8bbwe/LocalCache/Local/runtime"));
        scan_directory(msPath.toUtf8().constData(), 4, paths);
    }
    const QString userProfile = qEnvironmentVariable("USERPROFILE");
    if (!userProfile.isEmpty()) {
        const QString mcRt = QDir(userProfile).absoluteFilePath(QStringLiteral(".minecraft/runtime"));
        scan_directory(mcRt.toUtf8().constData(), 4, paths);
    }
#elif defined(Q_OS_MACOS)
    scan_directory("/Library/Java/JavaVirtualMachines", 3, paths);
    scan_directory("/System/Library/Java/JavaVirtualMachines", 3, paths);
    scan_directory("/usr/local", 4, paths);
    scan_directory("/opt/homebrew/Cellar", 3, paths);
#else
    scan_directory("/usr/lib/jvm", 3, paths);
    scan_directory("/usr/local", 4, paths);
    scan_directory("/opt", 3, paths);
#endif

    std::sort(paths.begin(), paths.end());
    paths.erase(std::unique(paths.begin(), paths.end()), paths.end());

    if (paths.empty()) return 0;

    if (paths.size() <= 2) {
        int count = 0;
        for (auto &p : paths) {
            if (count >= max) break;
            McJavaRuntime rt;
            if (parse_java_version(p.c_str(), &rt))
                runtimes[count++] = rt;
        }
        return count;
    }

    size_t n = paths.size();
    std::vector<McJavaRuntime> parsed(n);
    std::vector<char> valid(n, 0);
    std::atomic<size_t> next_idx{0};
    unsigned hw = std::thread::hardware_concurrency();
    size_t nthreads = std::min<size_t>(n, hw ? std::min<unsigned>(hw, 8) : 4);
    if (nthreads < 1) nthreads = 1;
    std::vector<std::thread> workers;
    workers.reserve(nthreads);
    for (size_t t = 0; t < nthreads; t++) {
        workers.emplace_back([&]() {
            for (;;) {
                size_t i = next_idx.fetch_add(1);
                if (i >= n) break;
                McJavaRuntime rt;
                if (parse_java_version(paths[i].c_str(), &rt)) {
                    parsed[i] = rt;
                    valid[i] = 1;
                }
            }
        });
    }
    for (auto &w : workers) w.join();
    int count = 0;
    for (size_t i = 0; i < n && count < max; i++) {
        if (valid[i]) runtimes[count++] = parsed[i];
    }
    return count;
}

int mc_java_find_best(McJavaRuntime *rt) {
    McJavaRuntime all[MC_JAVA_MAX];
    int count = mc_java_find_all(all, MC_JAVA_MAX);
    if (count == 0) return 0;

    int best = 0;
    for (int i = 1; i < count; i++) {
        if (all[i].major_version > all[best].major_version ||
            (all[i].major_version == all[best].major_version &&
             all[i].is_jdk && !all[best].is_jdk)) {
            best = i;
        }
    }
    *rt = all[best];
    return 1;
}
