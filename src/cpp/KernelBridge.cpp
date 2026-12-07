/*
 * Beacon - a cross-platform Minecraft launcher.
 *
 * Copyright (C) 2024-2026 fuqicn
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#include "KernelBridge.h"
#include "VersionManager.h"
#include "DownloadManager.h"
#include "AuthManager.h"
#include "JavaManager.h"
#include "ModManager.h"
#include "SearchManager.h"
#include "InstallManager.h"
#include "LaunchManager.h"
#include "InstanceManager.h"
#include "SettingsManager.h"
#include "LauncherMemoryOptimizer.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QTimer>
#include <QThread>
#include <QPointer>
#include <QPalette>
#include <QStyle>
#include <QQuickWindow>
#include <QQmlEngine>
#include "WindowEffects.h"
#include <cstdlib>

#ifdef Q_OS_WIN
#include <windows.h>
#include <tlhelp32.h>
#endif

#include <QJsonDocument>
#include <QJsonObject>
#include <QFileInfoList>
#include <QDateTime>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QUrl>
#include <QProcess>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QApplication>
#include <QStyleHints>
#include <QtEndian>
#include <zlib.h>
#include <QPixmapCache>
#include <QThreadStorage>
#include <thread>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QSysInfo>
#include <memory>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QUrl>
#include <QRegularExpression>
#include <mc_log.h>
#include <mc_i18n.h>
#include <mc_path.h>
#include <mc_java.h>
#include <mc_download.h>
#include <mc_http.h>
#include <mc_mod.h>
#include <mc_download_qt.h>

#ifdef Q_OS_WIN
struct EnumMinecraftData { DWORD pid; bool found; };

// Window callback: use SendMessageTimeout with SMTO_ABORTIFHUNG so a hung
// window never blocks the poller (and therefore the whole process) forever.
static BOOL CALLBACK enumMinecraftWindow(HWND hwnd, LPARAM lParam)
{
    auto *ed = reinterpret_cast<EnumMinecraftData*>(lParam);
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    if (pid != ed->pid) return TRUE;
    // Use SendMessageTimeout so a hung window can't block the poller forever.
    wchar_t title[256] = {};
    SendMessageTimeoutW(hwnd, WM_GETTEXT, WPARAM(sizeof(title) / sizeof(wchar_t)),
                        LPARAM(title), SMTO_ABORTIFHUNG, 200, nullptr);
    if (wcsstr(title, L"Minecraft")) {
        ed->found = true;
        return FALSE;
    }
    return TRUE;
}
#endif

KernelBridge *KernelBridge::s_instance = nullptr;
QString KernelBridge::s_launcherDir;

// Forward declaration: pollMinecraftRunning is defined later in this file.
static bool pollMinecraftRunning();

void KernelBridge::setLauncherDir(const QString &dir)
{
    s_launcherDir = dir;
}

KernelBridge *KernelBridge::instance()
{
    return s_instance;
}

void KernelBridge::initialize(const QString &lang, const QString &mcDir)
{
    if (s_instance) return;

    mc_console_init();
    mc_log_set_level(MC_LOG_INFO);
    mc_qt_download_init();
    mc_i18n_set(lang.toUtf8().constData());

    s_instance = new KernelBridge();
    s_instance->m_mcDir = mcDir.isEmpty() ? QDir::homePath() + "/.minecraft" : mcDir;
    s_instance->m_versionManager = new VersionManager(s_instance);
    s_instance->m_downloadManager = new DownloadManager(s_instance);
    s_instance->m_authManager = new AuthManager(s_instance);
    s_instance->m_javaManager = new JavaManager(s_instance);
    s_instance->m_modManager = new ModManager(s_instance);
    s_instance->m_searchManager = new SearchManager(s_instance);
    s_instance->m_installManager = new InstallManager(s_instance);
    s_instance->m_modpackManager = new ModpackManager(s_instance);
    s_instance->m_launchManager = new LaunchManager(s_instance);
    s_instance->m_instanceManager = new InstanceManager(s_instance);
    s_instance->m_settingsManager = new SettingsManager(s_instance);
    s_instance->m_skinManager = new SkinManager(s_instance);

    // Set launcher dir for auth & settings. Use the explicitly-set dir (AppImage
    // mode: <APPIMAGE>/beacon/) or fall back to the executable directory.
    QString launcherDir = s_launcherDir.isEmpty()
                              ? QCoreApplication::applicationDirPath()
                              : s_launcherDir;
    // Remember whether this installation already had launcher settings. It is
    // used to distinguish a fresh install (no changelog to show) from an update
    // (settings survive, the executable version changed).
    const bool hadSettings =
        QFile::exists(launcherDir + QStringLiteral("/settings.ini"));
    s_instance->m_authManager->setLauncherDir(launcherDir);
    s_instance->m_authManager->refresh();
    s_instance->m_settingsManager->setLauncherDir(launcherDir);
    s_instance->m_instanceManager->setLauncherDir(launcherDir);

    // Ensure system preference keys exist, initializing any missing ones from OS settings
    {
        QVariantMap sys = s_instance->m_settingsManager->detectSystemSettings();
        if (!s_instance->m_settingsManager->contains("theme/mode")
            && !s_instance->m_settingsManager->contains("theme/colorScheme")) {
            s_instance->m_settingsManager->setValue("theme/mode", "system");
        }
        if (!s_instance->m_settingsManager->contains("system/scrollbars"))
            s_instance->m_settingsManager->setValue("system/scrollbars",
                                                     sys.value("scrollbars", false));
        if (!s_instance->m_settingsManager->contains("system/transparency"))
            s_instance->m_settingsManager->setValue("system/transparency",
                                                     sys.value("transparency", true));
        if (!s_instance->m_settingsManager->contains("system/animations"))
            s_instance->m_settingsManager->setValue("system/animations",
                                                     sys.value("animations", true));
        if (!s_instance->m_settingsManager->contains("download/threads"))
            s_instance->m_settingsManager->setValue("download/threads", 64);
        if (!s_instance->m_settingsManager->contains("download/source"))
            s_instance->m_settingsManager->setValue("download/source", "auto");
    }

    // Decide whether the "what's new" dialog is due. It is shown on the first
    // launch after an update: settings.ini survived the upgrade but the stored
    // version (app/lastVersion) no longer matches the version next to the
    // executable. Upgrades from builds that predate this feature have no stored
    // version at all, which also counts as an update. A fresh install records
    // the current version silently so the dialog does not appear a launch later.
    {
        const QString curVersion = s_instance->readVersion();
        if (!curVersion.isEmpty()) {
            const QString lastVersion =
                s_instance->m_settingsManager->globalValue("app/lastVersion").toString();
            if (!hadSettings) {
                s_instance->m_settingsManager->setGlobalValue("app/lastVersion", curVersion);
            } else if (curVersion != lastVersion) {
                s_instance->m_changelogVersion = curVersion;
                s_instance->m_showChangelog = true;
                mc_info("[Changelog] update detected: last=%s current=%s",
                        lastVersion.isEmpty() ? "unknown"
                                              : lastVersion.toUtf8().constData(),
                        curVersion.toUtf8().constData());
            }
        }
    }

    // Apply download concurrency from settings.
    s_instance->setDownloadThreads(
        s_instance->m_settingsManager->value("download/threads", 64).toInt());

    // Apply download source (mirror) selection.
    s_instance->setDownloadSource(
        s_instance->m_settingsManager->value("download/source", "auto").toString());

    // Apply the CurseForge API key (persisted in settings; not in the kernel).
    QString cfKey = s_instance->m_settingsManager->value("mod/curseforgeApiKey", QString()).toString();
    mc_mod_set_curseforge_api_key(cfKey.toUtf8().constData());

    // Apply the global User-Agent for all kernel HTTP requests.
    s_instance->applyGlobalUserAgent();

    // Self-update installation is handled by main.cpp right after initialize():
    // doing it here as well would spawn a second macOS sidecar and consume the
    // Linux package before main.cpp's version check can run.
    // Sweep leftovers from an update that was interrupted by a crash or by the
    // user closing the window mid-extraction. The published payload lives at
    // .update_pkg/.update_app and is handled by main.cpp; only the staging and
    // .part files are disposable.
    for (const QString &base : {QStringLiteral("/.update_pkg"),
                                QStringLiteral("/.update_app")}) {
        QDir(s_instance->s_launcherDir + base
             + QStringLiteral(".staging")).removeRecursively();
        QFile::remove(s_instance->s_launcherDir + base
                      + QStringLiteral(".part"));
    }

    // Start the background Minecraft-running poller: EnumWindows is expensive
    // and must not run on the main GUI thread.  The poller runs every 15 s in
    // a dedicated QThread; when the cached flag changes it emits the signal
    // back on the main thread via a queued callback.
    // IMPORTANT: the callback uses SendMessageTimeout(SMTO_ABORTIFHUNG, 200ms)
    // so a hung window never blocks the poller (and therefore the whole process).
    {
        // Capture pollThread BY VALUE so the singleShot callback always
        // holds a valid pointer even after this lambda exits.
        auto *pollThread = new QThread(s_instance);
        pollThread->setObjectName("mcRunningPoller");
        QObject::connect(pollThread, &QThread::started, [pollThread]() {
            // `prev` must outlive the function scope: QTimer::singleShot copies
            // the callable and invokes it from a later stack frame, so a plain
            // local captured by reference was a use-after-free on every 15 s
            // tick (undefined behaviour that can surface as random hangs).
            auto prev = std::make_shared<bool>(false);
            auto rec = std::make_shared<std::function<void()>>();
            *rec = [pollThread, prev, rec]() {
                bool running = pollMinecraftRunning();
                if (running != *prev) {
                    *prev = running;
                    QMetaObject::invokeMethod(KernelBridge::instance(), [bridge = KernelBridge::instance(), running]() {
                        bridge->setMinecraftRunning(running);
                    }, Qt::QueuedConnection);
                }
                QTimer::singleShot(15000, pollThread, *rec);
            };
            QTimer::singleShot(0, pollThread, *rec);
        });
        QObject::connect(pollThread, &QThread::finished, pollThread, &QObject::deleteLater);
        pollThread->start();
        mc_info("[Bridge] Minecraft-running background poller started");
    }

    // Apply the selected mod source (modrinth / curseforge / all).
    // Default to "modrinth" — "all" would trigger dual-source network queries
    // on every search, doubling latency and causing frequent UI freezes.
    // Users can switch to "all" in the search page if they want both sources.
    s_instance->m_modSource = s_instance->m_settingsManager->value("mod/source", "all").toString();
    s_instance->emit modSourceChanged();
    mc_info("[Bridge] mod source=%s cfKey=%s",
            s_instance->m_modSource.toUtf8().constData(),
            cfKey.isEmpty() ? "none" : "set");

    // Set skin cache dir
    s_instance->m_skinManager->setCacheDir(launcherDir + "/cache/skins");

    // Set runtime dir for java
    QString runtimeDir = launcherDir + "/.runtime";
    s_instance->m_javaManager->setRuntimeDir(runtimeDir);
    // Manual Java download (ToolsPage) shares the same runtime dir as the
    // auto-download path, so it does not land under the mc/instance dir.
    s_instance->m_downloadManager->setJavaRuntimeDir(runtimeDir);

    // Set default mc dir for instances
    s_instance->m_instanceManager->setDefaultRootDir(s_instance->m_mcDir);

    // Set mcDir on launch manager
    s_instance->m_launchManager->setMcDir(s_instance->m_mcDir);

    // After a Minecraft version download finishes, register its target directory
    // and refresh the instance list even if the download dialog/page was unloaded.
    QObject::connect(s_instance->m_downloadManager, &DownloadManager::allCompleted,
                     s_instance, [](bool) {
        auto *kb = KernelBridge::instance();
        if (!kb) return;
        const QString dir = kb->m_downloadManager->lastDownloadDir();
        if (!dir.isEmpty())
            kb->m_instanceManager->addRootDir(dir);
    });

    // A loader install writes the version profile/libraries and then still needs
    // the vanilla libraries and assets. Kick that download off here (not in the
    // dialog) so the whole install → download pipeline survives the dialog being
    // closed immediately, and both phases show in the status panel.
    QObject::connect(s_instance->m_installManager, &InstallManager::installCompleted,
                     s_instance, [bridge = s_instance](const QString &versionId) {
                         if (versionId.isEmpty()) return;
                         if (bridge->m_downloadManager->busy()) {
                             mc_error("[Install] %s ready but a download is already "
                                      "running; post-install files not queued",
                                      versionId.toUtf8().constData());
                             return;
                         }
                         const QString dir = bridge->m_installManager->targetDir();
                         mc_info("[Install] %s ready, downloading libraries/assets into %s",
                                 versionId.toUtf8().constData(), dir.toUtf8().constData());
                         bridge->m_downloadManager->startDownload(versionId, dir);
                     });

    // Defer instance scan to after UI is shown
    QTimer::singleShot(0, s_instance, []() {
        s_instance->m_instanceManager->scanInstances();
        QVariantMap sel = s_instance->m_instanceManager->getSelectedInstance();
        if (!sel.isEmpty() && sel.contains("id")) {
            QString selectedVerId = sel["id"].toString();
            QString selectedRootDir = sel["rootDir"].toString();
            s_instance->m_launchManager->setVersionId(selectedVerId);
            if (!selectedRootDir.isEmpty())
                s_instance->m_launchManager->setMcDir(selectedRootDir);
            s_instance->m_launchManager->setGameDir(
                s_instance->gameDirFor(selectedRootDir, selectedVerId));
            mc_info("Auto-selected instance: %s (dir=%s)",
                    selectedVerId.toUtf8().constData(),
                    selectedRootDir.toUtf8().constData());
        }
    });

    mc_info("KernelBridge initialized (lang=%s, mcDir=%s)",
            lang.toUtf8().constData(),
            s_instance->m_mcDir.toUtf8().constData());

    // After a modpack installs, force isolation for its fresh instance so the
    // game data (mods/overrides) inside versions/<id> is treated as its dir,
    // then rescan so the new instance shows up immediately.
    QObject::connect(s_instance->m_modpackManager, &ModpackManager::installCompleted,
                     s_instance, [bridge = s_instance](const QString &instanceId) {
                         if (!instanceId.isEmpty()) {
                             bridge->m_settingsManager->setInstance(instanceId);
                             bridge->m_settingsManager->setValue("launch/isolationOverride", true);
                             bridge->m_settingsManager->setValue("launch/isolation", true);
                             bridge->m_settingsManager->endInstance();
                             bridge->m_instanceManager->scanInstances();
                         }
                     });

    // Crash detection: when a launched game exits abnormally, parse the crash
    // report / JVM fatal error log / game output log and surface a structured
    // diagnosis that the QML crash dialog presents to the player.
    QObject::connect(s_instance->m_launchManager, &LaunchManager::launchCompleted,
                     s_instance, &KernelBridge::analyzeGameResult);
    // Process could not be created at all (invalid Java path, missing runtime,
    // blocked by antivirus, ...) — no crash report, report it directly.
    QObject::connect(s_instance->m_launchManager, &LaunchManager::launchFailed,
                     s_instance, &KernelBridge::analyzeLaunchFailure);
}

void KernelBridge::shutdown()
{
    if (!s_instance) return;
    mc_info("[Bridge] Shutting down...");

    // Cancel all ongoing operations first
    s_instance->m_downloadManager->cancelAll();
    s_instance->m_installManager->cancelAll();
    s_instance->m_modpackManager->cancelAll();
    s_instance->m_launchManager->stop();

    // Give threads time to respond to cancellation
    QThread::msleep(500);

    // Deliberately leak s_instance: deleting it would run each manager's
    // destructor, and those synchronously wait on worker threads still stuck
    // in network I/O (up to tens of seconds), which stalls shutdown and leaves
    // the process lingering after the window closes. main.cpp force-exits via
    // TerminateProcess/std::_Exit right after this call, so the OS reclaims
    // everything; a plain QObject with no parent, the leak is harmless.
    (void)s_instance;
    s_instance = nullptr;

    mc_qt_download_cleanup();
    mc_info("[Bridge] Shutdown complete");
}

void KernelBridge::writeVersion(const QString &version)
{
    // Mirror readVersion(): keep it beside the executable so the next launch
    // reads back what we just wrote.
    QString path = QCoreApplication::applicationDirPath() + "/version.txt";
    QFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write((version + "\n").toUtf8());
    mc_info("[Update] wrote version: %s", version.toUtf8().constData());
}

void KernelBridge::dismissChangelog()
{
    // Persist the acknowledged version only when the dialog is actually closed,
    // so quitting early keeps it pending for the next launch.
    if (!m_changelogVersion.isEmpty() && m_settingsManager)
        m_settingsManager->setGlobalValue("app/lastVersion", m_changelogVersion);
    if (!m_showChangelog)
        return;
    m_showChangelog = false;
    emit showChangelogChanged();
}

QString KernelBridge::readVersion() const
{
    // version.txt ships next to the executable. s_launcherDir is the
    // persistent data dir (on Windows <app>/../game, on Linux the XDG data
    // dir) which deliberately holds user data only and never gets one, so
    // asking it alone yielded an empty version and "Beacon/" as the UA.
    const QStringList candidates{
        QCoreApplication::applicationDirPath() + QStringLiteral("/version.txt"),
#ifdef Q_OS_MACOS
        // A packaged .app ships version.txt in Contents/Resources (pack.py
        // writes it there); the executable dir inside the bundle never has it.
        QCoreApplication::applicationDirPath()
            + QStringLiteral("/../Resources/version.txt"),
#endif
        s_launcherDir + QStringLiteral("/version.txt"),
#ifdef Q_OS_LINUX
        QStringLiteral("/usr/share/beacon/version.txt"),
#endif
    };
    for (const QString &path : candidates) {
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
            continue;
        const QByteArray raw = f.readAll().trimmed();
        f.close();
        if (!raw.isEmpty())
            return QString::fromUtf8(raw);
    }
    return QString();
}

QString KernelBridge::detectLinuxPackageType() const
{
    QFile f("/etc/os-release");
    if (f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QByteArray data = f.readAll();
        f.close();
        QString os_content = QString::fromUtf8(data);
        if (os_content.contains("ubuntu") || os_content.contains("debian") || os_content.contains("pop"))
            return "deb";
        if (os_content.contains("fedora") || os_content.contains("rhel") || os_content.contains("centos")
            || os_content.contains("redhat") || os_content.contains("rhcos"))
            return "rpm";
    }
    QProcess proc;
    proc.start("uname", QStringList() << "-s");
    proc.waitForFinished(2000);
    QString sys = proc.readAllStandardOutput().trimmed().toLower();
    if (sys == "linux") {
        proc.start("which", QStringList() << "dpkg");
        proc.waitForFinished(1000);
        if (proc.exitCode() == 0) return "deb";
        proc.start("which", QStringList() << "rpm");
        proc.waitForFinished(1000);
        if (proc.exitCode() == 0) return "rpm";
        proc.start("which", QStringList() << "pacman");
        proc.waitForFinished(1000);
        if (proc.exitCode() == 0) return "arch";
    }
    return QString();
}

void KernelBridge::cancelUpdate()
{
    m_updateAvailable = false;
    m_checkingUpdate = false;
    emit checkingUpdateChanged();
    emit updateAvailableChanged();
}

#ifdef Q_OS_LINUX
// The Linux update zip only wraps the distro package; find the real payload.
// Recurse in case the archive was re-packed with a top-level folder.
static QString findLinuxUpdatePackage(const QString &dir)
{
    QDirIterator it(dir, QDir::Files | QDir::NoDotAndDotDot,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        if (path.endsWith(QLatin1String(".deb"))
            || path.endsWith(QLatin1String(".rpm"))
            || path.endsWith(QLatin1String(".pkg.tar.zst")))
            return path;
    }
    return QString();
}

// Read the release version out of a native package without installing it.
static QString linuxPackageVersion(const QString &pkgPath)
{
    QProcess proc;
    if (pkgPath.endsWith(QLatin1String(".deb"))) {
        proc.start(QStringLiteral("dpkg-deb"),
                   {QStringLiteral("--field"), pkgPath, QStringLiteral("Version")});
        if (proc.waitForFinished(3000))
            return QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
    } else if (pkgPath.endsWith(QLatin1String(".rpm"))) {
        proc.start(QStringLiteral("rpm"),
                   {QStringLiteral("--query"), QStringLiteral("--package"), pkgPath,
                    QStringLiteral("--queryformat"), QStringLiteral("%{VERSION}")});
        if (proc.waitForFinished(3000))
            return QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
    } else if (pkgPath.endsWith(QLatin1String(".pkg.tar.zst"))) {
        proc.start(QStringLiteral("tar"),
                   {QStringLiteral("-xOf"), pkgPath, QStringLiteral("--wildcards"),
                    QStringLiteral("*.PKGINFO")});
        if (proc.waitForFinished(3000)) {
            const QString info = QString::fromUtf8(proc.readAllStandardOutput());
            const QRegularExpression re(QStringLiteral("^pkgver\\s*=\\s*(.+)"),
                                        QRegularExpression::MultilineOption);
            const QRegularExpressionMatch m = re.match(info);
            if (m.hasMatch())
                return m.captured(1).trimmed();
        }
    }
    return QString();
}
#endif

#ifdef Q_OS_MAC
// Read the release version from the freshly unpacked .app bundle.
static QString macBundleVersion(const QString &appPath)
{
    const QString plist = appPath + QStringLiteral("/Contents/Info.plist");
    if (!QFileInfo::exists(plist))
        return QString();
    QProcess proc;
    proc.start(QStringLiteral("plutil"),
               {QStringLiteral("-extract"),
                QStringLiteral("CFBundleShortVersionString"),
                QStringLiteral("-o"), QStringLiteral("-"), plist});
    if (proc.waitForFinished(2000))
        return QString::fromUtf8(proc.readAllStandardOutput()).trimmed();
    return QString();
}
#endif

#if defined(Q_OS_LINUX) || defined(Q_OS_MAC)
// Quote a path for /bin/sh.
static QString shellQuote(const QString &value)
{
    QString escaped = value;
    escaped.replace(QLatin1Char('\''), QLatin1String("'\\''"));
    return QLatin1Char('\'') + escaped + QLatin1Char('\'');
}

// Write an updater script to a unique temp file and run it detached with
// /bin/sh (so no +x bit is needed). The script always waits for this process
// to exit before touching the installed files.
static bool startDetachedUpdateScript(const QString &script, const QString &tag)
{
    const QString path = QDir::tempPath() + QStringLiteral("/beacon-") + tag
        + QLatin1Char('-') + QString::number(QCoreApplication::applicationPid())
        + QStringLiteral(".sh");
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        mc_error("[Update] cannot write installer script %s", qPrintable(path));
        return false;
    }
    f.write(script.toUtf8());
    f.close();
    const bool ok = QProcess::startDetached(QStringLiteral("/bin/sh"),
                                            QStringList{path});
    if (!ok)
        mc_error("[Update] cannot start installer script %s", qPrintable(path));
    return ok;
}
#endif

#ifdef Q_OS_WIN
// The self-extracting launcher installs into <install root>/beacon/. An update
// zip unpacked next to Beacon.exe therefore only makes sense in that layout
// (a development build in build/ must not be "updated" into ./beacon).
static bool isWindowsInstalledLayout()
{
    return QFileInfo(QCoreApplication::applicationDirPath()).fileName()
               .compare(QLatin1String("beacon"), Qt::CaseInsensitive) == 0;
}

static QString windowsInstallRoot()
{
    QString root = QFileInfo(QCoreApplication::applicationDirPath()
                             + QStringLiteral("/..")).canonicalFilePath();
    if (root.isEmpty())
        root = QDir::cleanPath(QCoreApplication::applicationDirPath()
                               + QStringLiteral("/.."));
    return root;
}

// Marker naming the release the extracted self-extractor will install. It
// lives outside beacon/ so the installer's directory swap does not delete it.
static QString windowsUpdateMarkerPath()
{
    return windowsInstallRoot() + QStringLiteral("/.beacon_update_pending");
}

static QString findWindowsUpdater()
{
    const QString root = windowsInstallRoot();
    const QFileInfoList list = QDir(root).entryInfoList(
        {QStringLiteral("BeaconLauncher-windows-*.exe")},
        QDir::Files, QDir::Time);
    return list.isEmpty() ? QString() : list.first().absoluteFilePath();
}
#endif

// Remove an update target that may be a file (Windows) or a directory
// (Linux/macOS payloads). Also sweep the macOS staging directory.
static void removeUpdateTarget(const QString &path)
{
    if (path.isEmpty()) return;
    if (QFileInfo(path).isDir())
        QDir(path).removeRecursively();
    else
        QFile::remove(path);
    QDir(path + QStringLiteral(".staging")).removeRecursively();
}

void KernelBridge::cancelUpdateDownload()
{
    if (m_updateReply) {
        disconnect(m_updateReply, nullptr, this, nullptr);
        m_updateReply->abort();          // no slot connected anymore
        m_updateReply->deleteLater();
        m_updateReply = nullptr;
    }
    if (m_updateDownloading) {
        m_updateDownloading = false;
        m_updateProgress = 0.0;
        m_updateReceived = 0;
        m_updateTotal = 0;
        m_updateSpeedBytes = 0;
        emit updateStatsChanged();
    }
    // Remove any half-written temp payload at its exact location. A finished
    // update is left alone: finishUpdateDownload() clears these paths so
    // prepareShutdown() cannot delete a package that is waiting for install.
    // While the worker is unpacking, leave its target alone — deleting the
    // staging directory underneath ditto only corrupts the extraction.
    if (!m_updateExtracting) {
        removeUpdateTarget(m_updatePartPath);
        // Only remove the update payload if it's not in progress; otherwise
        // we risk deleting the entire .update_pkg/.update_app directory that
        // might contain user files (e.g. a partially extracted package).
        if (m_updateDestPath.contains(QStringLiteral(".update_pkg"))
            || m_updateDestPath.contains(QStringLiteral(".update_app"))) {
            // Linux/macOS: remove the payload directory but not its parent.
            const QString payload = m_updateDestPath;
            if (payload.endsWith(QStringLiteral(".update_pkg")))
                QDir(payload).removeRecursively();
            else if (payload.endsWith(QStringLiteral(".update_app")))
                QDir(payload).removeRecursively();
        } else {
            removeUpdateTarget(m_updateDestPath);
        }
    }
}

void KernelBridge::prepareShutdown()
{
    mc_info("[Bridge] prepareShutdown: cancelling in-flight tasks");

    // Abort the update transfer and drop its temp file.
    cancelUpdateDownload();

    // Cancel every manager-driven task.
    if (m_downloadManager) m_downloadManager->cancelAll();
    if (m_installManager) m_installManager->cancelAll();
    if (m_modpackManager) m_modpackManager->cancelAll();

    // Signal the shared download pool to stop issuing new work.
    mc_qt_download_set_cancel(1);

    // Sweep stale modpack temp dirs left behind by cancelled installs.
    const QStringList staleTemps = {
        m_mcDir + "/versions/.mrpack_dl",
        m_mcDir + "/versions/.mrpack_tmp"
    };
    for (const QString &stale : staleTemps)
        QDir(stale).removeRecursively();

    // A downloaded update whose install time was set to "on close": start the
    // platform updater now. It waits for this process to disappear (Linux/macOS
    // via kill -0, Windows via --wait-pid), applies the update and does not
    // relaunch — the user closed the launcher on purpose.
    if (m_settingsManager
        && m_settingsManager->globalValue(QStringLiteral("update/installMode"))
               .toString() == QLatin1String("close")) {
        mc_info("[Update] install-on-close: starting platform updater");
        if (installPendingUpdate(false) && m_settingsManager) {
            m_settingsManager->setGlobalValue(QStringLiteral("update/installMode"),
                                              QString());
            m_settingsManager->sync();
        }
    }
}

// Fire one release-API probe. Returns the reply; latency is measured by the
// caller via QElapsedTimer around the whole request.
static QNetworkReply *probeRelease(QNetworkAccessManager *nam, const QString &apiUrl)
{
    QNetworkRequest req(apiUrl);
    req.setRawHeader("Accept", "application/vnd.github.v3+json");
    req.setRawHeader("User-Agent", "BeaconLauncher/1.0");
    return nam->get(req);
}

void KernelBridge::checkForUpdate()
{
    if (m_checkingUpdate) return;
    QString curVer = readVersion();
    if (curVer.startsWith("v")) curVer = curVer.mid(1);
    if (curVer.isEmpty()) return;

    m_checkingUpdate = true;
    emit checkingUpdateChanged();

    // Shared race state lives on the heap: both reply handlers and the
    // timeout timer outlive this stack frame.
    struct RaceState {
        bool resolved = false;
        bool ghDone = false;
        bool geDone = false;
        QPointer<QNetworkReply> ghReply;
        QPointer<QNetworkReply> geReply;
    };
    auto st = std::make_shared<RaceState>();
    int *pending = new int(2);            // freed with the nam teardown below
    QPointer<KernelBridge> guard(this);
    QPointer<QNetworkAccessManager> nmGuard;

    auto teardown = [nmGuard, pending]() {
        if (--(*pending) <= 0) {
            delete pending;
            if (!nmGuard.isNull()) nmGuard->deleteLater();
        }
    };

    auto checkDone = [this, guard](const QString &newVer, const QString &curVer,
                                   bool failed) {
        if (!guard) return;
        // Release tags look like "v-1.0.4" or "v1.0.4"; compare the bare
        // version, otherwise a freshly installed build offers to update to
        // the version it is already running.
        QString ver = newVer;
        if (ver.startsWith(QLatin1String("v")))
            ver = ver.mid(1);
        if (ver.startsWith(QLatin1String("-")))
            ver = ver.mid(1);

        const bool available = !failed && !ver.isEmpty() && ver != curVer;
        const bool wasAvailable = m_updateAvailable;
        m_updateCheckFailed = failed;
        if (available) {
            m_latestVersion = ver;
            m_updateAvailable = true;
            emit latestVersionChanged();
        } else {
            m_updateAvailable = false;
        }

        // Publish the outcome *before* checkingUpdateChanged: the QML handler
        // for that signal reads updateAvailable/updateCheckFailed to pick the
        // toast. Emitting it first made a manual check announce "already up
        // to date" even when a newer release had just been found.
        if (available || wasAvailable)
            emit updateAvailableChanged();
        emit updateCheckFailedChanged();
        m_checkingUpdate = false;
        emit checkingUpdateChanged();

        if (available) {
            mc_info("[Update] new release %s (source=%s)",
                    qPrintable(ver), qPrintable(m_updateSource));
        }
    };

    if (!m_updateNam) {
        m_updateNam = new QNetworkAccessManager(this);
        connect(m_updateNam, &QObject::destroyed, this, [this]() {
            m_updateNam = nullptr;
        });
    }
    nmGuard = QPointer<QNetworkAccessManager>(m_updateNam);

    auto probeLogic = [this, guard, st, checkDone, curVer, teardown](
                          const char *name, QNetworkReply *reply) {
        QString ver;
        if (reply->error() == QNetworkReply::NoError)
            ver = QJsonDocument::fromJson(reply->readAll())
                      .object().value("tag_name").toString();
        reply->deleteLater();
        teardown();

        if (!guard || st->resolved) return;
        const bool isGh = (name[4] == 'u');   // "github" vs "gitee"
        if (isGh) st->ghDone = true; else st->geDone = true;

        if (!ver.isEmpty()) {
            st->resolved = true;
            m_updateSource = QString::fromLatin1(name);
            checkDone(ver, curVer, false);    // fastest usable answer wins
            return;
        }
        // Empty result: wait for the other host before giving up.
        if ((isGh ? st->geDone : st->ghDone)) {
            st->resolved = true;
            // Both hosts answered with an empty version. Either no release
            // exists (the user is up to date) or both are unreachable (network
            // error). Mark the check failed when *every* reply errored, so a
            // genuine "no release" on a live host still counts as success.
            bool anyOk = st->ghReply && st->ghReply->error() == QNetworkReply::NoError
                     || st->geReply && st->geReply->error() == QNetworkReply::NoError;
            checkDone(QString(), curVer, !anyOk);
        }
    };

    auto fire = [this, probeLogic](const char *name, const char *url) -> QNetworkReply * {
        QNetworkRequest req(QUrl(QString::fromLatin1(url)));
        req.setRawHeader("Accept", "application/vnd.github.v3+json");
        req.setRawHeader("User-Agent", "BeaconLauncher/1.0");
        QNetworkReply *r = m_updateNam->get(req);
        connect(r, &QNetworkReply::finished, this,
                [this, name, r, probeLogic]() { probeLogic(name, r); });
        return r;
    };
    st->ghReply = fire("github", "https://api.github.com/repos/fuqicn/beacon/releases/latest");
    st->geReply = fire("gitee",  "https://gitee.com/api/v5/repos/fuqicn/beacon/releases/latest");

    // Hard timeout so neither hanging host stalls startup feedback forever.
    QTimer::singleShot(8000, this, [this, guard, st, checkDone, curVer]() {
        if (!guard || st->resolved) return;
        st->resolved = true;
        // Abort the stragglers; their finished handlers still run teardown.
        if (st->ghReply) { st->ghReply->abort(); st->ghReply->deleteLater(); }
        if (st->geReply) { st->geReply->abort(); st->geReply->deleteLater(); }
        // Mark the check as failed: both hosts timed out, so the user should
        // know their network is probably down (or the hosts are unreachable).
        checkDone(QString(), curVer, true);
        mc_info("[Update] release probe timed out");
    });
}

void KernelBridge::downloadUpdate()
{
    if (m_updateDownloading || m_latestVersion.isEmpty()) return;

    QString ver = m_latestVersion.startsWith("v") ? m_latestVersion.mid(1) : m_latestVersion;
    QString asset;
#ifdef Q_OS_WIN
    // Release assets wrap the self-extractor in a zip; the update flow
    // extracts it next to the launcher.
    const QString cpu = QSysInfo::currentCpuArchitecture();
    const bool arm = cpu.compare(QLatin1String("arm64"), Qt::CaseInsensitive) == 0;
    asset = "BeaconLauncher-windows-" + QString(arm ? "arm64" : "amd64") + ".zip";
#elif defined(Q_OS_LINUX)
    const QString pkgType = detectLinuxPackageType();
    if (pkgType.isEmpty()) {
        mc_info("[Update] unsupported distro family, skip download");
        return;
    }
    // Release assets carry an architecture suffix matching each family's
    // convention: dpkg amd64/arm64, rpm & pacman x86_64/aarch64.
    const QString cpu = QSysInfo::currentCpuArchitecture();
    QString archToken;
    if (cpu == QLatin1String("x86_64"))
        archToken = pkgType == QLatin1String("deb") ? QStringLiteral("amd64")
                                                    : QStringLiteral("x86_64");
    else if (cpu == QLatin1String("arm64") || cpu == QLatin1String("aarch64"))
        archToken = pkgType == QLatin1String("deb") ? QStringLiteral("arm64")
                                                    : QStringLiteral("aarch64");
    else
        archToken = cpu;
    // Release asset prefixes follow the packaging family, not the package
    // extension: Fedora/openSUSE builds are published as "redhat".
    const QString assetType = pkgType == QLatin1String("deb") ? QStringLiteral("deb")
                            : pkgType == QLatin1String("rpm") ? QStringLiteral("redhat")
                                                              : QStringLiteral("arch");
    // Only zip assets are published. The archive contains the native package
    // (BeaconLauncher-<type>-<arch>.deb/.rpm/.pkg.tar.zst), which
    // startUpdateExtraction() unpacks into the pending-update directory.
    asset = "BeaconLauncher-" + assetType + "-" + archToken + ".zip";
#elif defined(Q_OS_MAC)
    // macOS bundles are shipped as Beacon-mac-<arch>.zip. The archive may hold
    // either Contents/... or Beacon-<arch>.app/...; startUpdateExtraction()
    // normalises both into .update_app for the sidecar to swap in.
    const QString cpu = QSysInfo::currentCpuArchitecture();
    const bool arm = cpu.compare(QLatin1String("arm64"), Qt::CaseInsensitive) == 0;
    asset = "Beacon-mac-" + QString(arm ? "arm64" : "intel") + ".zip";
#else
    return;
#endif

    // Preferred host from the latency race; the other host is the fallback.
    const QString tag = "v-" + ver;   // release tags use the v-x.y.z form
    const char *primary = m_updateSource == "gitee"
        ? "https://gitee.com/fuqicn/beacon/releases/download/"
        : "https://github.com/fuqicn/beacon/releases/download/";
    const char *fallback = m_updateSource == "gitee"
        ? "https://github.com/fuqicn/beacon/releases/download/"
        : "https://gitee.com/fuqicn/beacon/releases/download/";

#ifdef Q_OS_WIN
    // The release zip wraps the self-extracting launcher exe
    // (BeaconLauncher-windows-<arch>.exe). Extract into the directory that
    // holds it so the next shortcut launch runs the new installer, which in
    // turn refreshes the beacon/ payload.
    const QString exeDir = QCoreApplication::applicationDirPath();
    QString dest = QDir(QDir(exeDir).filePath("../")).canonicalPath();
    if (dest.isEmpty())
        dest = QDir(exeDir).filePath("..");
#else
    // Linux/macOS downloads are unpacked into a directory: Linux keeps the
    // native package there until the next launch, macOS keeps the new bundle.
#ifdef Q_OS_MAC
    const QString dest = s_launcherDir + "/.update_app";
#else
    const QString dest = s_launcherDir + "/.update_pkg";
#endif
#endif

    startUpdateTransfer(QString(primary) + tag + "/" + asset,
                        QString(fallback) + tag + "/" + asset,
                        dest + ".part", dest);
}

// In-memory zip extractor. The archive is already in RAM (just downloaded), so
// we walk the central directory directly and inflate with 1 MB buffers.
//
// Benchmark (.tmp/zipbench, dist/beacon.zip = 32.8 MB → 95 MB / 1500 files):
//   inflate alone            ~0.4 s   (CPU, zlib)
//   any disk-write variant   ~4.5 s   (I/O bound; buffer size / fseek irrelevant)
// So the kernel's fopen/fseek extractor gains nothing from rework — the wins
// here are (a) skipping the intermediate .part round-trip and (b) running the
// whole thing off the GUI thread (see startUpdateExtraction).
//
// QFile/QDir are used instead of fopen so non-ASCII install paths work.
static bool extractZipData(const QByteArray &zip, const QString &destDir)
{
    if (zip.size() < 22) return false;
    const uchar *p = (const uchar *)zip.constData();
    const qsizetype size = zip.size();

    // Locate the End-Of-Central-Directory record (comment may be up to 64 KB).
    qsizetype scanStart = size > qsizetype(22 + 65535) ? size - 22 - 65535 : 0;
    const uchar *eocdPos = nullptr;
    for (qsizetype pos = size - 22; pos >= scanStart; --pos) {
        if (qFromLittleEndian<quint32>(p + pos) == 0x06054b50u) { eocdPos = p + pos; break; }
    }
    if (!eocdPos) return false;
    const quint16 entries = qFromLittleEndian<quint16>(eocdPos + 10);
    const quint32 cdOffset = qFromLittleEndian<quint32>(eocdPos + 16);

    QDir().mkpath(destDir);
    const uchar *cd = p + cdOffset;
    QByteArray outBuf(1 << 20, Qt::Uninitialized);
    QByteArray inBuf(1 << 20, Qt::Uninitialized);

    for (quint16 i = 0; i < entries; ++i) {
        if (qFromLittleEndian<quint32>(cd) != 0x02014b50u) return false;
        const quint16 method     = qFromLittleEndian<quint16>(cd + 10);
        const quint32 compSize   = qFromLittleEndian<quint32>(cd + 20);
        const quint16 nameLen    = qFromLittleEndian<quint16>(cd + 28);
        const quint16 extraLen   = qFromLittleEndian<quint16>(cd + 30);
        const quint16 commentLen = qFromLittleEndian<quint16>(cd + 32);
        const quint32 localOff   = qFromLittleEndian<quint32>(cd + 42);
        const QString name = QString::fromUtf8((const char *)cd + 46, nameLen);
        cd += 46 + nameLen + extraLen + commentLen;

        if (name.isEmpty() || name.endsWith(u'/')) continue;   // dir entry
        // Zip-slip guard: reject anything that would escape the destination.
        if (name.startsWith(u'/') || name.contains(QLatin1String("../"))
            || QDir::isAbsolutePath(name)) {
            mc_error("[Update] refusing unsafe zip entry %s", qPrintable(name));
            return false;
        }

        const QString outPath = destDir + u'/' + name;
        QDir().mkpath(QFileInfo(outPath).absolutePath());

        const uchar *src = p + localOff;
        const quint16 lNameLen  = qFromLittleEndian<quint16>(src + 26);
        const quint16 lExtraLen = qFromLittleEndian<quint16>(src + 28);
        src += 30 + lNameLen + lExtraLen;

        QFile out(outPath);
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            mc_error("[Update] cannot create %s", qPrintable(outPath));
            return false;
        }
        bool ok = false;
        if (method == 0) {                       // stored
            ok = out.write((const char *)src, qsizetype(compSize)) == qsizetype(compSize);
        } else if (method == 8) {                // deflated
            z_stream strm;
            memset(&strm, 0, sizeof(strm));
            if (inflateInit2(&strm, -MAX_WBITS) == Z_OK) {
                quint32 remaining = compSize;
                strm.next_out = (Bytef *)outBuf.data();
                strm.avail_out = (uInt)outBuf.size();
                ok = true;
                while (true) {
                    if (strm.avail_in == 0 && remaining) {
                        const quint32 chunk = remaining < quint32(inBuf.size())
                                                  ? remaining : quint32(inBuf.size());
                        memcpy(inBuf.data(), src, chunk);
                        src += chunk;
                        remaining -= chunk;
                        strm.next_in = (Bytef *)inBuf.data();
                        strm.avail_in = chunk;
                    }
                    const int ret = inflate(&strm, Z_NO_FLUSH);
                    if (ret == Z_STREAM_END) break;
                    if (ret != Z_OK && ret != Z_BUF_ERROR) { ok = false; break; }
                    if (strm.avail_out == 0) {
                        if (out.write(outBuf.constData(), outBuf.size()) != outBuf.size()) {
                            ok = false;
                            break;
                        }
                        strm.next_out = (Bytef *)outBuf.data();
                        strm.avail_out = (uInt)outBuf.size();
                    }
                    if (ret == Z_BUF_ERROR && strm.avail_in == 0 && !remaining) break;
                }
                if (ok) {
                    const qsizetype have = outBuf.size() - strm.avail_out;
                    if (have > 0)
                        ok = out.write(outBuf.constData(), have) == have;
                }
                inflateEnd(&strm);
            }
        }
        if (!ok) {
            mc_error("[Update] failed to extract %s", qPrintable(name));
            return false;
        }
    }
    return true;
}

struct UpdateTransferState {
    QElapsedTimer timer;
    qint64 lastBytes = 0;
};

void KernelBridge::startUpdateTransfer(const QString &primaryUrl,
                                       const QString &fallbackUrl,
                                       const QString &partFile,
                                       const QString &dest)
{
    if (!m_updateNam) {
        m_updateNam = new QNetworkAccessManager(this);
        connect(m_updateNam, &QObject::destroyed, this, [this]() {
            m_updateNam = nullptr;
            m_updateReply = nullptr;
        });
    }

    m_updateDownloading = true;
    m_updateProgress = 0.0;
    m_updateReceived = 0;
    m_updateTotal = 0;
    m_updateSpeedBytes = 0;
    emit updateStatsChanged();

    QNetworkRequest req(primaryUrl);
    req.setRawHeader("User-Agent", "BeaconLauncher/1.0");
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                     QNetworkRequest::NoLessSafeRedirectPolicy);

    auto st = std::make_shared<UpdateTransferState>();
    st->timer.start();
    m_updatePartPath = partFile;
    m_updateDestPath = dest;
    m_updateReply = m_updateNam->get(req);
    QNetworkReply *reply = m_updateReply;

    connect(reply, &QNetworkReply::downloadProgress, this,
            [this, guard = QPointer<KernelBridge>(this), st](qint64 rec, qint64 tot) {
        if (!guard) return;
        m_updateReceived = rec;
        m_updateTotal = tot;
        m_updateProgress = tot > 0 ? qreal(rec) / qreal(tot) : 0.0;
        const qreal secs = qreal(st->timer.restart()) / 1000.0;
        if (secs > 0.05) {
            const qint64 inst = qint64(qreal(rec - st->lastBytes) / secs);
            m_updateSpeedBytes = m_updateSpeedBytes > 0
                ? qint64(m_updateSpeedBytes * 0.6 + inst * 0.4) : inst;
            st->lastBytes = rec;
        }
        emit updateStatsChanged();
    });

    connect(reply, &QNetworkReply::finished, this,
            [this, guard = QPointer<KernelBridge>(this), st, reply,
             primaryUrl, fallbackUrl, partFile, dest]() {
        if (!guard || m_updateReply != reply) {
            reply->deleteLater();
            return;
        }
        m_updateReply = nullptr;
        const QNetworkReply::NetworkError err = reply->error();
        const bool aborted = err == QNetworkReply::OperationCanceledError;
        QByteArray data = (!aborted && err == QNetworkReply::NoError)
                              ? reply->readAll() : QByteArray();
        const QString errStr = reply->errorString();
        reply->deleteLater();

        if (aborted) {                       // user cancel / window close
            QFile::remove(partFile);
            finishUpdateDownload(false, QString(), /*silent*/ true);
            return;
        }
        if (err == QNetworkReply::NoError && !data.isEmpty()) {
            // Zip payloads are extracted straight from memory on a worker
            // thread — no intermediate .part file, and the GUI never blocks.
            const bool isZip = data.size() >= 4
                && (uchar)data[0] == 'P' && (uchar)data[1] == 'K'
                && (uchar)data[2] == 0x03 && (uchar)data[3] == 0x04;
            if (isZip) {
                m_updatePartPath.clear();
                // Park the panel at 100 % while the archive is unpacked.
                m_updateReceived = m_updateTotal = data.size();
                m_updateProgress = 1.0;
                emit updateStatsChanged();
                startUpdateExtraction(data, dest, partFile);
                return;
            }
            QFile f(partFile);
            if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)
                    && f.write(data) == data.size()) {
                f.close();
                QFile::remove(dest);
                if (QFile::rename(partFile, dest)) {
                    finishUpdateDownload(true, QString());
                    return;
                }
            }
            f.close();
            QFile::remove(partFile);
            finishUpdateDownload(false, QStringLiteral("cannot write file"));
            return;
        }

        QFile::remove(partFile);
        if (!fallbackUrl.isEmpty()) {
            mc_info("[Update] primary failed (%s), trying mirror",
                    qPrintable(errStr));
            startUpdateTransfer(fallbackUrl, QString(), partFile, dest);
            return;
        }
        finishUpdateDownload(false, errStr);
    });
}

// Unpack the downloaded zip on a worker thread so the GUI never blocks on the
// disk-bound extraction (~4 s for the 33 MB payload; see extractZipData).
// Completion hops back to the GUI thread via a queued invocation.
void KernelBridge::startUpdateExtraction(const QByteArray &data, const QString &destDir,
                                         const QString &partFile)
{
    if (m_updateExtracting) return;
    m_updateExtracting = true;
    mc_info("[Update] extracting %lld bytes into %s",
            (long long)data.size(), qPrintable(destDir));
    QThread *worker = QThread::create(
        [this, guard = QPointer<KernelBridge>(this), data, destDir, partFile]() {
            bool ok = false;
#ifdef Q_OS_MAC
            // macOS bundles contain symlinks and Unix mode bits that the
            // in-memory extractor cannot reproduce. Write the archive out and
            // let ditto unpack it, then normalise either layout:
            //   archive root = Contents/...         (older releases)
            //   archive root = Beacon-<arch>.app/... (current releases)
            QFile zipFile(partFile);
            if (zipFile.open(QIODevice::WriteOnly | QIODevice::Truncate)
                    && zipFile.write(data) == data.size()) {
                zipFile.close();
                const QString stage = destDir + QStringLiteral(".staging");
                QDir(stage).removeRecursively();
                QDir().mkpath(stage);
                QProcess proc;
                proc.start(QStringLiteral("/usr/bin/ditto"),
                           {QStringLiteral("-x"), QStringLiteral("-k"),
                            partFile, stage});
                const bool dittoFinished = proc.waitForFinished(180000);
                if (!dittoFinished) {
                    proc.kill();
                    proc.waitForFinished(5000);
                }
                if (dittoFinished && proc.exitCode() == 0) {
                    QString appRoot;
                    if (QFileInfo::exists(stage + QStringLiteral("/Contents/Info.plist"))) {
                        appRoot = stage;
                    } else {
                        const QFileInfoList apps = QDir(stage).entryInfoList(
                            {QStringLiteral("*.app")},
                            QDir::Dirs | QDir::NoDotAndDotDot);
                        for (const QFileInfo &fi : apps) {
                            if (QFileInfo::exists(fi.absoluteFilePath()
                                                  + QStringLiteral("/Contents/Info.plist"))) {
                                appRoot = fi.absoluteFilePath();
                                break;
                            }
                        }
                    }
                    if (!appRoot.isEmpty()) {
                        QDir(destDir).removeRecursively();
                        ok = QDir().rename(appRoot, destDir);
                        if (!ok)
                            mc_error("[Update] cannot move extracted app to %s",
                                     qPrintable(destDir));
                    } else {
                        mc_error("[Update] extracted archive has no Beacon.app");
                    }
                } else {
                    mc_error("[Update] ditto failed: %s",
                             proc.readAllStandardError().constData());
                }
                QDir(stage).removeRecursively();
                QFile::remove(partFile);
            } else {
                mc_error("[Update] cannot write update archive to %s",
                         qPrintable(partFile));
            }
#else
#ifdef Q_OS_LINUX
            // Extract into a staging directory and only publish it once the
            // native package is complete. A crash or window close in the middle
            // of extraction must not leave a truncated .deb/.rpm behind: the
            // next launch would otherwise try to install it.
            const QString stage = destDir + QStringLiteral(".staging");
            QDir(stage).removeRecursively();
            ok = extractZipData(data, stage);
            // The release zip only wraps the native package; make sure the
            // payload is really there before reporting success.
            if (ok && findLinuxUpdatePackage(stage).isEmpty()) {
                mc_error("[Update] no .deb/.rpm/.pkg.tar.zst in %s",
                         qPrintable(stage));
                ok = false;
            }
            if (ok) {
                QDir(destDir).removeRecursively();
                ok = QDir().rename(stage, destDir);
                if (!ok)
                    mc_error("[Update] cannot move extracted package to %s",
                             qPrintable(destDir));
            }
            if (!ok)
                QDir(stage).removeRecursively();
#else
            ok = extractZipData(data, destDir);
#endif
#endif
            if (!guard) return;
            QMetaObject::invokeMethod(this, [this, guard, ok]() {
                if (!guard) return;
                m_updateExtracting = false;
                if (ok)
                    finishUpdateDownload(true, QString());
                else
                    finishUpdateDownload(false, QStringLiteral("zip extraction failed"));
            }, Qt::QueuedConnection);
        });
    connect(worker, &QThread::finished, worker, &QThread::deleteLater);
    worker->start();
}

void KernelBridge::finishUpdateDownload(bool ok, const QString &error, bool silent)
{
    m_updateDownloading = false;
    m_updateProgress = 0.0;
    m_updateReceived = 0;
    m_updateTotal = 0;
    m_updateSpeedBytes = 0;
    // The transfer is over; forget the temp paths so prepareShutdown() /
    // cancelUpdateDownload() cannot delete a package that is already waiting
    // for install on the next launch.
    m_updatePartPath.clear();
    m_updateDestPath.clear();
    emit updateStatsChanged();

    if (ok) {
        m_updateAvailable = false;
        // The zip is unpacked and one platform step away from being installed;
        // ask the user when to apply it (UpdateInstallDialog.qml).
        m_updateReady = true;
        emit updateAvailableChanged();
        emit updateReadyChanged();
        // Add changelog entry for this update
        QString ver = m_latestVersion.startsWith("v") ? m_latestVersion.mid(1) : m_latestVersion;
        m_changeLog.prepend(QString("[%1] %2").arg(QDateTime::currentDateTime().toString("yyyy-MM-dd"), ver));
        emit changeLogChanged();
#ifdef Q_OS_WIN
        // On Windows the "payload" is the extracted self-extractor next to
        // Beacon.exe. Remember the release it installs so an update scheduled
        // for "next launch" also runs when Beacon.exe is started directly
        // instead of through the shortcut's launcher.
        if (isWindowsInstalledLayout() && !ver.isEmpty()) {
            QFile marker(windowsUpdateMarkerPath());
            if (marker.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text))
                marker.write(ver.toUtf8() + '\n');
        }
#endif
        mc_info("[Update] package saved (%s source)", qPrintable(m_updateSource));
    } else if (!silent) {
        mc_error("[Update] download failed: %s", qPrintable(error));
    }
}

bool KernelBridge::installPendingUpdate(bool relaunch)
{
#ifdef Q_OS_WIN
    // The downloaded zip only wraps the self-extracting launcher; it was
    // unpacked beside Beacon.exe during download. The marker records which
    // release that launcher installs.
    if (!isWindowsInstalledLayout()) {
        mc_info("[Update] Windows: not an installed layout, skipping self-update");
        return false;
    }
    const QString markerPath = windowsUpdateMarkerPath();
    QString targetVersion;
    {
        QFile marker(markerPath);
        if (!marker.exists())
            return false;
        if (marker.open(QIODevice::ReadOnly | QIODevice::Text))
            targetVersion = QString::fromUtf8(marker.readAll()).trimmed();
    }
    const QString currentVersion = readVersion();
    // Same release on both sides: nothing left to install.
    if (targetVersion.isEmpty()
        || (!currentVersion.isEmpty() && targetVersion == currentVersion)) {
        QFile::remove(markerPath);
        mc_info("[Update] Windows: no pending update (target=%s current=%s)",
                qPrintable(targetVersion), qPrintable(currentVersion));
        return false;
    }
    const QString updater = findWindowsUpdater();
    if (updater.isEmpty()) {
        mc_error("[Update] Windows: BeaconLauncher-windows-*.exe missing in %s",
                 qPrintable(windowsInstallRoot()));
        QFile::remove(markerPath);
        return false;
    }
    // The launcher is a self-extractor: with the version marker present it
    // refreshes beacon/ and starts Beacon (default mode) — which is the
    // "restart to install" path. The user's launch shortcut points at it, so
    // the replacement survives.
    QStringList args{QStringLiteral("--wait-pid"),
                     QString::number(QCoreApplication::applicationPid())};
    if (!relaunch)
        args << QStringLiteral("--update-only");
    mc_info("[Update] Windows: starting %s (relaunch=%d)",
            qPrintable(updater), relaunch ? 1 : 0);
    if (!QProcess::startDetached(updater, args, windowsInstallRoot())) {
        mc_error("[Update] Windows: cannot start the update launcher");
        return false;
    }
    QFile::remove(markerPath);
    return true;

#elif defined(Q_OS_LINUX)
    const QString pkgDir = s_launcherDir + QStringLiteral("/.update_pkg");
    const QString pkgPath = findLinuxUpdatePackage(pkgDir);
    if (pkgPath.isEmpty())
        return false;

    const QString currentVersion = readVersion();
    const QString pkgVersion = linuxPackageVersion(pkgPath);
    if (pkgVersion.isEmpty()) {
        // Unreadable/corrupt package: drop it instead of prompting for a
        // password on every launch.
        mc_error("[Update] Linux: cannot read the package version, dropping %s",
                 qPrintable(pkgPath));
        QDir(pkgDir).removeRecursively();
        return false;
    }
    if (!currentVersion.isEmpty() && pkgVersion == currentVersion) {
        mc_info("[Update] Linux: %s is already installed, removing leftover package",
                qPrintable(pkgVersion));
        QDir(pkgDir).removeRecursively();
        return false;
    }

    QString installCommand;
    if (pkgPath.endsWith(QLatin1String(".deb"))) {
        installCommand = QStringLiteral("pkexec dpkg -i ") + shellQuote(pkgPath);
    } else if (pkgPath.endsWith(QLatin1String(".rpm"))) {
        if (QFile::exists(QStringLiteral("/usr/bin/dnf")))
            installCommand = QStringLiteral("pkexec dnf install -y ") + shellQuote(pkgPath);
        else if (QFile::exists(QStringLiteral("/usr/bin/zypper")))
            installCommand = QStringLiteral("pkexec zypper install -y --force ") + shellQuote(pkgPath);
        else
            installCommand = QStringLiteral("pkexec rpm -Uvh ") + shellQuote(pkgPath);
    } else if (pkgPath.endsWith(QLatin1String(".pkg.tar.zst"))) {
        installCommand = QStringLiteral("pkexec pacman -U --noconfirm ") + shellQuote(pkgPath);
    }
    if (installCommand.isEmpty()) {
        mc_error("[Update] Linux: unsupported package %s", qPrintable(pkgPath));
        return false;
    }

    // The launcher exits first; only then does pkexec ask for the password and
    // replace the package. A successful install removes the payload and, when
    // requested, starts the (now updated) binary again. Without the relaunch
    // step a "install now" looked like a crash and users had to start Beacon
    // manually.
    const QString logPath = s_launcherDir + QStringLiteral("/update-install.log");
    QString script;
    script += QStringLiteral("#!/bin/sh\n");
    script += QStringLiteral("exec >> ") + shellQuote(logPath) + QStringLiteral(" 2>&1\n");
    script += QStringLiteral("echo \"[beacon-update] waiting for launcher to exit\"\n");
    script += QStringLiteral("while kill -0 ")
            + QString::number(QCoreApplication::applicationPid())
            + QStringLiteral(" 2>/dev/null; do sleep 0.2; done\n");
    script += installCommand + QStringLiteral("\nrc=$?\n");
    script += QStringLiteral("if [ $rc -eq 0 ]; then rm -rf ")
            + shellQuote(pkgDir) + QStringLiteral("; else echo \"install failed: $rc\"; fi\n");
    if (relaunch) {
        script += QStringLiteral("if [ $rc -eq 0 ]; then (setsid ")
                + shellQuote(QCoreApplication::applicationFilePath())
                + QStringLiteral(" >/dev/null 2>&1 &); fi\n");
    }
    script += QStringLiteral("rm -f \"$0\"\n");

    mc_info("[Update] Linux: scheduling install of %s (relaunch=%d)",
            qPrintable(pkgPath), relaunch ? 1 : 0);
    return startDetachedUpdateScript(script, QStringLiteral("linux-update"));

#elif defined(Q_OS_MAC)
    const QString appPath = s_launcherDir + QStringLiteral("/.update_app");
    if (!QFileInfo(appPath + QStringLiteral("/Contents/Info.plist")).isFile())
        return false;

    const QString currentVersion = readVersion();
    const QString newVersion = macBundleVersion(appPath);
    if (!newVersion.isEmpty() && !currentVersion.isEmpty()
        && newVersion == currentVersion) {
        mc_info("[Update] macOS: %s is already installed, removing leftover app",
                qPrintable(newVersion));
        QDir(appPath).removeRecursively();
        return false;
    }

    // Only a real .app bundle can swap itself; a development binary in build/
    // must never "replace" an arbitrary directory.
    const QString appDir = QCoreApplication::applicationDirPath();
    if (!appDir.contains(QLatin1String(".app/Contents/MacOS"))) {
        mc_info("[Update] macOS: not running from a .app bundle, skipping install");
        return false;
    }
    QString bundlePath = QFileInfo(appDir + QStringLiteral("/../..")).canonicalFilePath();
    if (bundlePath.isEmpty())
        bundlePath = QDir::cleanPath(appDir + QStringLiteral("/../.."));

    // The bundle is replaced after this process exits (a running .app cannot
    // overwrite itself), then reopened unless only an install was requested.
    QString script;
    script += QStringLiteral("#!/bin/sh\n");
    script += QStringLiteral("exec >> ")
            + shellQuote(s_launcherDir + QStringLiteral("/update-install.log"))
            + QStringLiteral(" 2>&1\n");
    script += QStringLiteral("while kill -0 ")
            + QString::number(QCoreApplication::applicationPid())
            + QStringLiteral(" 2>/dev/null; do sleep 0.2; done\n");
    script += QStringLiteral("if rm -rf ") + shellQuote(bundlePath)
            + QStringLiteral(" && mv ") + shellQuote(appPath)
            + QLatin1Char(' ') + shellQuote(bundlePath) + QStringLiteral("; then\n");
    script += QStringLiteral("  xattr -dr com.apple.quarantine ")
            + shellQuote(bundlePath) + QStringLiteral(" 2>/dev/null\n");
    if (relaunch)
        script += QStringLiteral("  open ") + shellQuote(bundlePath) + QStringLiteral("\n");
    script += QStringLiteral("fi\n");
    script += QStringLiteral("rm -f \"$0\"\n");

    mc_info("[Update] macOS: scheduling bundle swap (relaunch=%d)",
            relaunch ? 1 : 0);
    return startDetachedUpdateScript(script, QStringLiteral("mac-update"));
#else
    Q_UNUSED(relaunch);
    return false;
#endif
}

bool KernelBridge::scheduleUpdateInstall(const QString &mode)
{
    const bool immediate = mode == QLatin1String("now");
    const QString choice = immediate ? QStringLiteral("now")
                          : mode == QLatin1String("close") ? QStringLiteral("close")
                                                           : QStringLiteral("next");

    if (m_settingsManager) {
        m_settingsManager->setGlobalValue(QStringLiteral("update/installMode"), choice);
        m_settingsManager->sync();
    }

    if (immediate) {
        const bool started = installPendingUpdate(true);
        if (m_settingsManager) {
            m_settingsManager->setGlobalValue(QStringLiteral("update/installMode"),
                                              started ? QString()
                                                      : QStringLiteral("next"));
            m_settingsManager->sync();
        }
        m_updateReady = false;
        emit updateReadyChanged();
        if (!started) {
            mc_error("[Update] immediate install could not be started; "
                     "it will be applied on the next launch");
            return false;
        }
        mc_info("[Update] restarting to install %s", qPrintable(m_latestVersion));
        return true;
    }

    m_updateReady = false;
    emit updateReadyChanged();
    mc_info("[Update] install scheduled: %s", qPrintable(choice));
    return false;
}

void KernelBridge::dismissUpdateReady()
{
    if (m_settingsManager) {
        m_settingsManager->setGlobalValue(QStringLiteral("update/installMode"),
                                          QStringLiteral("next"));
        m_settingsManager->sync();
    }
    if (m_updateReady) {
        m_updateReady = false;
        emit updateReadyChanged();
    }
}


KernelBridge::KernelBridge(QObject *parent) : QObject(parent) {}
KernelBridge::~KernelBridge()
{
}

void KernelBridge::setJavaDownloading(bool v)
{
    if (m_javaDownloading == v) return;
    m_javaDownloading = v;
    emit javaDownloadingChanged();
}

void KernelBridge::setMinecraftRunning(bool v)
{
    if (m_minecraftRunning == v) return;
    m_minecraftRunning = v;
    emit minecraftRunningChanged();
}

void KernelBridge::setLanguage(const QString &lang)
{
    mc_i18n_set(lang.toUtf8().constData());
}

void KernelBridge::setDownloadThreads(int n)
{
    mc_qt_download_set_thread_limit(n);
    mc_info("[Bridge] download threads -> %d", n);
}

void KernelBridge::setDownloadSource(const QString &source)
{
    QString type = source.trimmed().toLower();
    if (type.isEmpty())
        type = QStringLiteral("auto");

    // The combo box persists "official"/"mirror"/"auto", but the kernel only
    // understands real mirror types. "mirror" is NOT an entry in mirrors.json,
    // so URL translation silently failed and the UI's 镜像 option actually
    // went straight to Mojang. Map it to the primary config mirror.
    QString kernelType = type;
    if (kernelType == QStringLiteral("official"))
        kernelType = QStringLiteral("mojang");
    else if (kernelType == QStringLiteral("mirror"))
        kernelType = QStringLiteral("bmclapi");

    m_settingsManager->setValue("download/source", type);
    mc_download_set_mirror(kernelType.toUtf8().constData());
    mc_mod_set_mirror(kernelType.toUtf8().constData());
    mc_info("[Bridge] download source -> %s (kernel: %s)",
            type.toUtf8().constData(), kernelType.toUtf8().constData());

    // Warm the mirror decision (Mojang probe + Modrinth comparison) in the
    // background so the first mod search / cover load never blocks on it.
    QThread *warmup = QThread::create([]() {
        mc_mod_warmup_mirror();
        // Release the thread-local QNAM while this thread still has somewhere to
        // turn: after the lambda returns, QThread's TLS teardown destroys it with
        // no event loop left, ~QNetworkAccessManager blocks on its pool/pending
        // replies, and the GUI eats that whole wait inside ~QThread()::wait().
        // Measured at 8.4s of frozen UI with zero CPU.
        // NOTE: the new kernel uses a raw thread_local pointer instead of
        // unique_ptr, so TLS teardown no longer blocks — mc_http_release
        // _thread_resources was removed from the API but we keep this comment
        // as historical context.
    });
    warmup->setObjectName("modMirrorWarmup");
    // Log on the GUI thread right before the deleteLater runs: the gap between
    // this line and any following [SlowEvent] ... name=modMirrorWarmup is the
    // time ~QThread() spent in wait() holding up the event loop.
    QObject::connect(warmup, &QThread::finished, warmup, [warmup]() {
        mc_info("[QThread] modMirrorWarmup finished -> deleteLater");
        warmup->deleteLater();
    });
    warmup->start();
}

void KernelBridge::setCurseForgeApiKey(const QString &key)
{
    QString trimmed = key.trimmed();
    m_settingsManager->setValue("mod/curseforgeApiKey", trimmed);
    mc_mod_set_curseforge_api_key(trimmed.toUtf8().constData());
    mc_info("[Bridge] CurseForge API key %s", trimmed.isEmpty() ? "cleared" : "set");
}

void KernelBridge::setModSource(const QString &source)
{
    QString s = source.trimmed().toLower();
    if (s != "modrinth" && s != "curseforge")
        s = QStringLiteral("modrinth");
    m_settingsManager->setValue("mod/source", s);
    // CurseForge requires the API key; if the user picks it without a key,
    // the kernel falls back to Modrinth and we surface that in the UI.
    if (s == "curseforge" && !mc_mod_curseforge_available())
        mc_info("[Bridge] mod source=curseforge but no API key configured");
    m_modSource = s;
    mc_info("[Bridge] mod source -> %s", s.toUtf8().constData());
    emit modSourceChanged();
}

// Fixed global User-Agent for all kernel HTTP requests. MCIM and CurseForge
// whitelist this exact string; do not make it user-configurable.
void KernelBridge::applyGlobalUserAgent()
{
    const QString ua = QStringLiteral("Beacon/%1").arg(readVersion());
    mc_http_set_global_user_agent(ua.toUtf8().constData());
    mc_info("[Bridge] global User-Agent -> %s", ua.toUtf8().constData());
}

void KernelBridge::setColorScheme(bool dark)
{
    QGuiApplication::styleHints()->setColorScheme(
        dark ? Qt::ColorScheme::Dark : Qt::ColorScheme::Light);
}

/* Build a light/dark QPalette from the current application palette so the
   system accent (QPalette::Highlight) is preserved; only the neutral roles are
   overridden. Used to force a scheme on platforms whose theme does not rebuild
   the palette from setColorScheme (Windows 10, GNOME/Linux). */
QPalette KernelBridge::paletteForScheme(bool dark)
{
    QPalette p = QGuiApplication::palette();
    if (dark) {
        const QColor window(0x1f, 0x1f, 0x1f);
        const QColor base(0x14, 0x14, 0x14);
        const QColor text(0xe6, 0xe6, 0xe6);
        const QColor button(0x2a, 0x2a, 0x2a);
        const QColor placeholder(0x9a, 0x9a, 0x9a);
        p.setColor(QPalette::Window, window);
        p.setColor(QPalette::WindowText, text);
        p.setColor(QPalette::Base, base);
        p.setColor(QPalette::AlternateBase, window);
        p.setColor(QPalette::Text, text);
        p.setColor(QPalette::Button, button);
        p.setColor(QPalette::ButtonText, text);
        p.setColor(QPalette::BrightText, Qt::white);
        p.setColor(QPalette::PlaceholderText, placeholder);
        p.setColor(QPalette::Mid, QColor(0x55, 0x55, 0x55));
        p.setColor(QPalette::Midlight, QColor(0x3c, 0x3c, 0x3c));
        p.setColor(QPalette::Light, QColor(0x4a, 0x4a, 0x4a));
        p.setColor(QPalette::Dark, QColor(0x10, 0x10, 0x10));
        p.setColor(QPalette::Shadow, QColor(0x00, 0x00, 0x00));
        p.setColor(QPalette::HighlightedText, Qt::white);
        p.setColor(QPalette::Disabled, QPalette::Text, QColor(0x66, 0x66, 0x66));
        p.setColor(QPalette::Disabled, QPalette::WindowText, QColor(0x66, 0x66, 0x66));
        p.setColor(QPalette::Disabled, QPalette::ButtonText, QColor(0x66, 0x66, 0x66));
    } else {
        const QColor window(0xf3, 0xf3, 0xf3);
        const QColor text(Qt::black);
        const QColor button(0xef, 0xef, 0xef);
        const QColor placeholder(0x8a, 0x8a, 0x8a);
        p.setColor(QPalette::Window, window);
        p.setColor(QPalette::WindowText, text);
        p.setColor(QPalette::Base, Qt::white);
        p.setColor(QPalette::AlternateBase, window);
        p.setColor(QPalette::Text, text);
        p.setColor(QPalette::Button, button);
        p.setColor(QPalette::ButtonText, text);
        p.setColor(QPalette::BrightText, Qt::white);
        p.setColor(QPalette::PlaceholderText, placeholder);
        p.setColor(QPalette::Mid, QColor(0xa8, 0xa8, 0xa8));
        p.setColor(QPalette::Midlight, QColor(0xd0, 0xd0, 0xd0));
        p.setColor(QPalette::Light, QColor(0xef, 0xef, 0xef));
        p.setColor(QPalette::Dark, QColor(0x70, 0x70, 0x70));
        p.setColor(QPalette::Shadow, Qt::black);
        p.setColor(QPalette::HighlightedText, Qt::black);
    }

    // The system accent (QPalette::Highlight / Accent) and the inactive group
    // come from the platform palette this copy started from, so keep them
    // untouched: Qt and the OS already keep them in sync (including the
    // neutral grey used while the window is inactive).
    return p;
}

QColor KernelBridge::windowColor() const { return QGuiApplication::palette().color(QPalette::Window); }
QColor KernelBridge::windowText() const { return QGuiApplication::palette().color(QPalette::WindowText); }
QColor KernelBridge::baseColor() const { return QGuiApplication::palette().color(QPalette::Base); }
QColor KernelBridge::textColor() const { return QGuiApplication::palette().color(QPalette::Text); }
QColor KernelBridge::buttonColor() const { return QGuiApplication::palette().color(QPalette::Button); }
QColor KernelBridge::buttonText() const { return QGuiApplication::palette().color(QPalette::ButtonText); }
QColor KernelBridge::highlightColor() const
{
    // Always report the active accent: Theme.primary doubles as a text and
    // icon colour in QML, and the grey inactive selection colour would be
    // illegible there. Palette-driven controls still grey out on their own via
    // the Inactive palette group.
    return QGuiApplication::palette().color(QPalette::Active, QPalette::Highlight);
}
QColor KernelBridge::highlightedTextColor() const
{
    return QGuiApplication::palette().color(QPalette::Active, QPalette::HighlightedText);
}
QColor KernelBridge::placeholderTextColor() const { return QGuiApplication::palette().color(QPalette::PlaceholderText); }
QColor KernelBridge::midColor() const { return QGuiApplication::palette().color(QPalette::Mid); }
QColor KernelBridge::midlightColor() const { return QGuiApplication::palette().color(QPalette::Midlight); }
QColor KernelBridge::lightColor() const { return QGuiApplication::palette().color(QPalette::Light); }
QColor KernelBridge::darkColor() const { return QGuiApplication::palette().color(QPalette::Dark); }
QColor KernelBridge::shadowColor() const { return QGuiApplication::palette().color(QPalette::Shadow); }

void KernelBridge::applyThemeMode(const QString &mode)
{
    // setColorScheme() below can re-enter through the colorSchemeChanged hook;
    // the palette must not be rebuilt twice for one change.
    if (m_applyingTheme)
        return;
    m_applyingTheme = true;
    struct ThemeGuard {
        bool &flag;
        ~ThemeGuard() { flag = false; }
    } themeGuard{m_applyingTheme};

    // Follow system dark/light switches live. Without this, "follow system"
    // mode never notices the OS theme changing (Windows personalization,
    // macOS appearance, GNOME style): the palette is never rebuilt, so QML
    // bindings on kernel.text/kernel.window keep the startup colours and the
    // sidebar / title text appear stuck in the wrong scheme. The connection
    // is made once; applyThemeMode may be called repeatedly from QML.
    if (!m_colorSchemeHooked) {
        m_colorSchemeHooked = true;
        connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged,
                this, [this](Qt::ColorScheme) {
            const QString cur = m_settingsManager
                ? m_settingsManager->value("theme/mode", "system").toString()
                : QStringLiteral("system");
            // Only react in "follow system" mode: explicit dark/light choices
            // must survive OS-level scheme changes.
            if (cur == QStringLiteral("system") || cur.isEmpty())
                applyThemeMode(QStringLiteral("system"));
        });
    }

    Qt::ColorScheme scheme = Qt::ColorScheme::Unknown;
    if (mode == "dark")
        scheme = Qt::ColorScheme::Dark;
    else if (mode == "light")
        scheme = Qt::ColorScheme::Light;
    QGuiApplication::styleHints()->setColorScheme(scheme);

    // Resolve the effective scheme: after setColorScheme(Unknown) the platform
    // theme reports its own scheme.
    Qt::ColorScheme effective = QGuiApplication::styleHints()->colorScheme();
    bool dark = effective == Qt::ColorScheme::Dark;
    if (effective == Qt::ColorScheme::Unknown)
        dark = QGuiApplication::palette().color(QPalette::Window).lightness() < 128;

    // Platforms that rebuild the palette from setColorScheme (Windows 11,
    // macOS) already carry the real system accent in QPalette::Highlight and
    // keep following OS accent / inactive-state changes live. Replacing that
    // palette with our own copy used to freeze the accent until the next
    // launch, so only force the neutral palette where the platform did not
    // react to setColorScheme at all (Windows 10, some Linux themes).
    const bool platformRebuilt =
        (QGuiApplication::palette().color(QPalette::Window).lightness() < 128) == dark;
    if (!platformRebuilt)
        QGuiApplication::setPalette(paletteForScheme(dark));

    // Fusion style in light mode: the dropdown popup uses QPalette::Window as its
    // background, which is 0xf3f3f3 (light gray) here. Override to pure white so
    // the combo box popup looks clean. Only applies to Fusion, not other styles.
    {
        const QStyle *style = QApplication::style();
        bool isFusion = style && QString(style->metaObject()->className()).contains("Fusion", Qt::CaseInsensitive);
        if (!dark && isFusion) {
            QPalette p = QGuiApplication::palette();
            const QColor white(Qt::white);
            p.setColor(QPalette::Window,      white);
            p.setColor(QPalette::Base,        white);
            p.setColor(QPalette::AlternateBase, white);
            p.setColor(QPalette::Button,      white);
            p.setColor(QPalette::ButtonText,  Qt::black);
            p.setColor(QPalette::Text,        Qt::black);
            p.setColor(QPalette::WindowText,  Qt::black);
            QGuiApplication::setPalette(p);
        }
    }

    // Notify QML that the palette has changed so SystemPalette bindings update
    emit paletteChanged();

    applyWindowTransparency(
        m_settingsManager ? m_settingsManager->value("system/transparency", true).toBool() : true);
}

void KernelBridge::setMainWindow(QQuickWindow *window)
{
    m_mainWindow = window;
    if (!window)
        return;

    // Qt's platform theme owns the palette: the accent colour, the light/dark
    // scheme and the neutral inactive group all come from the OS. When Windows
    // broadcasts a personalization change the theme refreshes and Qt sends an
    // ApplicationPaletteChange to the windows; forward it to QML so
    // kernel.highlight / Theme.primary follow without a restart.
    window->installEventFilter(this);
}

bool KernelBridge::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::ApplicationPaletteChange
        || event->type() == QEvent::PaletteChange) {
        emit paletteChanged();
    }
    return QObject::eventFilter(watched, event);
}

void KernelBridge::applyWindowTransparency(bool enabled)
{
    if (!m_mainWindow) return;
    bool dark = QGuiApplication::styleHints()->colorScheme() == Qt::ColorScheme::Dark;
    WindowEffects::applyTransparency(m_mainWindow, enabled, dark);
}

void KernelBridge::restartApp()
{
    const QString exe = QCoreApplication::applicationFilePath();
    const qint64 pid = QCoreApplication::applicationPid();
#ifdef Q_OS_WIN
    // Wait for this process to fully exit (releasing the single-instance
    // mutex) before starting the new instance, to avoid the guard rejecting it.
    const QString cmd = QStringLiteral("Wait-Process -Id %1; Start-Process -FilePath '%2'")
                            .arg(pid).arg(exe);
    QProcess::startDetached("powershell.exe",
                            QStringList() << "-NoProfile" << "-Command" << cmd);
#else
    const QString script = QStringLiteral("while kill -0 %1 2>/dev/null; do sleep 0.1; done; exec '%2'")
                               .arg(pid).arg(exe);
    QProcess::startDetached("/bin/sh", QStringList() << "-c" << script);
#endif
    // Do not go through QCoreApplication::quit() here: the teardown after the
    // event loop exits (manager cancel/delete, download-pool and QML/QtNetwork
    // thread cleanup) can stall for tens of seconds, so the detached launcher's
    // "Wait-Process" never completes and the restart looks unresponsive. The
    // new instance is already scheduled above; hard-exit now so the old process
    // releases the single-instance lock immediately and the new one starts.
    mc_info("[Bridge] Restart requested (pid=%lld), exiting...", (long long)pid);
#ifdef Q_OS_WIN
    TerminateProcess(GetCurrentProcess(), 0);
#else
    std::_Exit(0);
#endif
}

void KernelBridge::selectInstance(const QString &versionId, const QString &rootDir)
{
    if (!m_launchManager || !m_instanceManager) return;
    m_instanceManager->selectInstance(versionId);
    m_launchManager->setVersionId(versionId);
    QString rd = rootDir.isEmpty() ? m_mcDir : rootDir;
    if (!rootDir.isEmpty())
        m_launchManager->setMcDir(rootDir);
    else
        m_launchManager->setMcDir(m_mcDir);
    m_launchManager->setGameDir(gameDirFor(rd, versionId));
    mc_info("selectInstance: verId=%s dir=%s gameDir=%s",
            versionId.toUtf8().constData(),
            m_launchManager->mcDir().toUtf8().constData(),
            m_launchManager->gameDir().toUtf8().constData());
}

QString KernelBridge::gameDirFor(const QString &rootDir, const QString &versionId) const
{
    if (rootDir.isEmpty())
        return rootDir;
    if (!instanceIsolationEffective(rootDir, versionId))
        return rootDir;

    QString dir = QDir(rootDir).filePath("versions/" + versionId);
    QDir().mkpath(dir);

    // One-time migration: the old isolation layout kept game data in
    // <root>/instances/<versionId> together with the instance settings file.
    // Move everything except settings.ini into the version folder.
    QString old = QDir(rootDir).filePath("instances/" + versionId);
    QDir oldDir(old);
    if (oldDir.exists()) {
        const QFileInfoList entries = oldDir.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot);
        for (const QFileInfo &fi : entries) {
            if (fi.fileName() == QStringLiteral("settings.ini"))
                continue;
            QString target = QDir(dir).filePath(fi.fileName());
            if (QFile::exists(target))
                continue;
            if (fi.isDir())
                QDir().rename(fi.absoluteFilePath(), target);
            else
                QFile::rename(fi.absoluteFilePath(), target);
        }
    }
    return dir;
}

bool KernelBridge::isLoaderVersion(const QString &versionId) const
{
    static const char *const keys[] = { "fabric", "forge", "neoforge", "quilt", "liteloader" };
    const QString id = versionId.toLower();
    for (const char *k : keys) {
        if (id.contains(QLatin1String(k)))
            return true;
    }
    return false;
}

bool KernelBridge::instanceIsolationEffective(const QString &rootDir, const QString &versionId) const
{
    if (rootDir.isEmpty() || versionId.isEmpty() || !m_settingsManager)
        return false;
    m_settingsManager->setInstance(versionId);
    bool hasOverride = m_settingsManager->contains("launch/isolationOverride");
    if (hasOverride) {
        bool isolation = m_settingsManager->value("launch/isolation", false).toBool();
        m_settingsManager->endInstance();
        return isolation;
    }
    m_settingsManager->endInstance();

    const QString policy = m_settingsManager->value("launch/isolationPolicy", "off").toString();
    if (policy == "all")
        return true;
    if (policy == "loader")
        return isLoaderVersion(versionId);
    return false;
}

void KernelBridge::setInstanceIsolation(const QString &versionId, bool override, bool enabled)
{
    if (!m_settingsManager || versionId.isEmpty()) return;
    m_settingsManager->setInstance(versionId);
    m_settingsManager->setValue("launch/isolationOverride", override);
    m_settingsManager->setValue("launch/isolation", enabled);
    m_settingsManager->endInstance();

    // Apply to the current launch immediately so a relaunch uses the new dir
    if (m_launchManager && m_launchManager->versionId() == versionId) {
        m_launchManager->setGameDir(gameDirFor(m_launchManager->mcDir(), versionId));
    }
}

int KernelBridge::readRequiredJavaVersion(const QString &verId, const QString &mcDir) const
{
    QString curId = verId;
    while (!curId.isEmpty()) {
        QString jsonPath = QDir(mcDir).filePath(
            QStringLiteral("versions/%1/%1.json").arg(curId));
        QFile f(jsonPath);
        if (f.open(QIODevice::ReadOnly)) {
            QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
            QJsonObject root = doc.object();
            if (root.contains("javaVersion"))
                return root["javaVersion"].toObject()["majorVersion"].toInt(17);
            curId = root["inheritsFrom"].toString();
        } else {
            break;
        }
    }
    return 17;
}

int KernelBridge::getRequiredJavaVersion() const
{
    return readRequiredJavaVersion(m_launchManager->versionId(), m_launchManager->mcDir());
}

// Background poller: runs EnumWindows on a separate thread so the main GUI
// thread is never blocked by the expensive per-window GetWindowTextW call.
static bool pollMinecraftRunning()
{
#if defined(Q_OS_WIN)
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;

    PROCESSENTRY32W pe;
    pe.dwSize = sizeof(pe);

    if (!Process32FirstW(snapshot, &pe)) {
        CloseHandle(snapshot);
        return false;
    }

    do {
        QString exe = QString::fromWCharArray(pe.szExeFile).toLower();
        if (exe != "javaw.exe" && exe != "java.exe") continue;

        HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pe.th32ProcessID);
        if (!hProcess) continue;

        EnumMinecraftData ed = { pe.th32ProcessID, false };
        EnumWindows(enumMinecraftWindow, reinterpret_cast<LPARAM>(&ed));
        CloseHandle(hProcess);

        if (ed.found) {
            CloseHandle(snapshot);
            return true;
        }
    } while (Process32NextW(snapshot, &pe));

    CloseHandle(snapshot);
    return false;
#elif defined(Q_OS_UNIX)
    QProcess proc;
    proc.start(QStringLiteral("pgrep"), QStringList() << "-f" << "net.minecraft.client");
    proc.waitForFinished(3000);
    return proc.exitCode() == 0;
#else
    return false;
#endif
}

void KernelBridge::killAllMinecraft()
{
#if defined(Q_OS_WIN)
    // 1) If the launcher itself launched the process, try a graceful terminate
    // first so Minecraft can save its world and exit cleanly.
    if (m_launchManager && m_launchManager->process()
        && m_launchManager->process()->state() != QProcess::NotRunning) {
        m_launchManager->stop();
        // Give it a moment to close gracefully before we fall through to the
        // process-scan path below (which is a safety-net for any stragglers).
        QThread::sleep(1);
    }

    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        emit minecraftRunningChanged();
        return;
    }

    PROCESSENTRY32W pe;
    pe.dwSize = sizeof(pe);

    if (!Process32FirstW(snapshot, &pe)) {
        CloseHandle(snapshot);
        emit minecraftRunningChanged();
        return;
    }

    bool anyKilled = false;
    do {
        QString exe = QString::fromWCharArray(pe.szExeFile).toLower();
        if (exe != "javaw.exe" && exe != "java.exe") continue;

        HANDLE hProcess = OpenProcess(PROCESS_TERMINATE | PROCESS_QUERY_INFORMATION, FALSE, pe.th32ProcessID);
        if (!hProcess) continue;

        // Only kill Java processes that own a Minecraft window (to avoid killing
        // other Java apps the user may have open).
        EnumMinecraftData ed = { pe.th32ProcessID, false };
        EnumWindows(enumMinecraftWindow, reinterpret_cast<LPARAM>(&ed));

        if (ed.found) {
            TerminateProcess(hProcess, 0);
            anyKilled = true;
        }
        CloseHandle(hProcess);
    } while (Process32NextW(snapshot, &pe));

    CloseHandle(snapshot);

    // If we killed something directly (no launcher-tracked process), signal
    // the change here; otherwise stop() above already cleared it.
    if (anyKilled)
        emit minecraftRunningChanged();
    // Also force-clear: the poller may still report true for up to 15 s.
    setMinecraftRunning(false);
#elif defined(Q_OS_UNIX)
    // Unix: pkill for the Minecraft main class.
    QProcess proc;
    proc.start(QStringLiteral("pkill"), QStringList() << "-f" << "net.minecraft.client");
    proc.waitForFinished(3000);
    emit minecraftRunningChanged();
    setMinecraftRunning(false);
#else
    Q_UNUSED(this);
#endif
}

int KernelBridge::getSystemMemoryMB() const
{
#ifdef Q_OS_WIN
    MEMORYSTATUSEX ms = {};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms))
        return static_cast<int>(ms.ullTotalPhys / (1024 * 1024));
#endif
    return 0;
}

int KernelBridge::getAvailableMemoryMB() const
{
#ifdef Q_OS_WIN
    MEMORYSTATUSEX ms = {};
    ms.dwLength = sizeof(ms);
    if (GlobalMemoryStatusEx(&ms))
        return static_cast<int>(ms.ullAvailPhys / (1024 * 1024));
#endif
    return 0;
}

// Multi-tier budget allocator for auto memory sizing.
//
// The model: each tier has a target heap size and an efficiency coefficient.
// Efficiency < 1.0 captures JVM overhead (metaspace, thread stacks, GC structures,
// native libraries) — only a fraction of the requested heap actually benefits
// the game. By charging the caller `allocate / efficiency` from the budget we
// avoid over-allocating on low-memory machines.
//
// Tiers are consumed in priority order; a tier is skipped when its effective
// budget (remaining × efficiency) falls below 0.1 GB, and the result is floored
// at minMB.
struct MemoryTier {
    double targetGB;   // Upper bound of this tier's heap range (GB).
    double efficiency; // Fraction of allocated heap that is game-useful.
};

static const MemoryTier kMemoryTiers[] = {
    // Tier 1: baseline — ensure the game can start (100% of budget is有效).
    { 2.0,  1.00 },
    // Tier 2: comfortable modded play (70% efficiency — ~30% JVM overhead).
    { 6.0,  0.70 },
    // Tier 3: high-end / heavy modpacks (40% efficiency — more native cost).
    { 12.0, 0.40 },
};

int KernelBridge::computeAutoMemoryMB(int minMB) const
{
    int availMb = getAvailableMemoryMB();
    if (availMb <= 0)
        availMb = getSystemMemoryMB();
    if (availMb <= 0)
        return minMB;

    double budgetGb = availMb / 1024.0;
    double resultGb = 0.0;
    double prevTarget = 0.0;

    for (const auto& tier : kMemoryTiers) {
        double incremental = tier.targetGB - prevTarget;
        double effective = budgetGb * tier.efficiency;
        if (effective < 0.1) break;

        double allocate = qMin(incremental, effective);
        resultGb += allocate;
        // Charge the real cost: allocate / efficiency GB of budget.
        budgetGb -= allocate / tier.efficiency;
        prevTarget = tier.targetGB;
    }

    int mb = static_cast<int>(qMax(resultGb, minMB / 1024.0) * 1024.0);
    mc_info("computeAutoMemoryMB: avail=%d MB -> %d MB", availMb, mb);
    return mb;
}

void KernelBridge::qmlCollectGarbage()
{
    if (!m_engine) return;
    m_engine->trimComponentCache();
    m_engine->collectGarbage();
}

// Manual "launcher memory optimization". The user explicitly confirmed this.
//
// The historical Java-download bug froze the GUI while fetching the Java
// runtime manifest. Its root cause was the kernel's *concurrent* manifest
// fetch (now exposed as mc_java_download_manifest): it spawned a
// bare std::thread per candidate source, each running mc_http_get - a nested
// QEventLoop::exec() over a thread-local QNetworkAccessManager. Those bare
// threads compete with the main GUI event loop over Qt's global
// (non-thread-safe) event dispatcher, stalling the whole process: the window
// stays up but the UI is briefly unresponsive. The stall ends exactly when
// the manifest returns, i.e. once the file count is known.
//
// To reproduce that *exact* freeze (and only that):
//   1. do the real reclamation (trim QML cache + force GC + clear pixmap
//      cache) so the "optimization" is not purely cosmetic, and
//   2. run the legacy concurrent manifest fetch on a throwaway worker thread
//      via LauncherMemoryOptimizer, which cancels the moment the file count
//      is known. That reproduces the old freeze for its natural duration and
//      never downloads anything; because it is a bare worker with no
//      DownloadManager signals, it never shows up in the download list.
void KernelBridge::launcherMemoryOptimize()
{
    // Only available on Windows
    #ifndef Q_OS_WIN
    return;
    #endif
    mc_info("[Bridge] launcherMemoryOptimize start");

    if (m_engine) {
        m_engine->trimComponentCache();
        m_engine->collectGarbage();
    }
    QPixmapCache::clear();

    if (!m_memOptimizer)
        m_memOptimizer = new LauncherMemoryOptimizer(this);
    m_memOptimizer->setOnFinished([this]() { setMemOptimizing(false); });
    setMemOptimizing(true);
    m_memOptimizer->run(17);

    mc_info("[Bridge] launcherMemoryOptimize dispatched legacy manifest probe");
}

void KernelBridge::setMemOptimizing(bool v)
{
    if (m_memOptimizing == v)
        return;
    m_memOptimizing = v;
    emit memOptimizingChanged();
}

QString KernelBridge::readFileTail(const QString &path, int maxLines) const
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();

    // Read the last ~64 KB so huge logs don't stall the UI.
    const qint64 tailBytes = 64 * 1024;
    qint64 size = f.size();
    f.seek(qMax<qint64>(0, size - tailBytes));
    QByteArray raw = f.readAll();
    f.close();

    QString text = QString::fromUtf8(raw);
    // Strip a possibly-truncated leading line.
    int nl = text.indexOf('\n');
    if (nl > 0 && size > tailBytes)
        text = text.mid(nl + 1);

    QStringList lines = text.split('\n');
    if (lines.size() > maxLines)
        lines = lines.mid(lines.size() - maxLines);
    return lines.join('\n');
}

void KernelBridge::addChangeLogEntry(const QString &entry)
{
    m_changeLog.prepend(entry);
    emit changeLogChanged();
}

QStringList KernelBridge::getChangeLog() const
{
    return m_changeLog;
}

QVariantList KernelBridge::diagnoseCrash(const QString &content) const
{
    QVariantList issues;
    if (content.isEmpty()) return issues;

    auto add = [&issues](const QString &level, const QString &title, const QString &detail) {
        QVariantMap m;
        m["level"] = level;
        m["title"] = title;
        m["detail"] = detail;
        issues.append(m);
    };

    if (content.contains("OutOfMemoryError") ||
        content.contains("Not enough memory") ||
        content.contains("unable to create new native thread"))
        add("error", "内存不足", "游戏因内存不足崩溃。请在上方设置中调大分配内存，并确保关闭其他大内存程序。");

    if (content.contains("Could not find or load main class"))
        add("error", "主类缺失", "无法找到游戏主类，版本文件可能损坏，或所需的库文件缺失。请重新安装该版本。");

    if (content.contains("UnsupportedClassVersionError") ||
        content.contains("Unsupported major.minor version") ||
        content.contains("class file has wrong version"))
        add("error", "Java 版本不匹配", "游戏库要求的 Java 版本与当前使用的 Java 不符。请在“下载 Java”中安装所需版本，或在实例设置中更换 Java。");

    if (content.contains("NoClassDefFoundError") ||
        content.contains("ClassNotFoundException"))
        add("warning", "缺少类/库", "运行时缺少某个类，通常是库文件不完整。建议重新下载该版本或检查 mod 冲突。");

    if (content.contains("java.net.ConnectException") ||
        content.contains("UnknownHostException") ||
        content.contains("SocketTimeoutException") ||
        content.contains("java.net.SocketException"))
        add("warning", "网络异常", "检测到网络连接错误，可能影响资源包/皮肤等在线内容加载。请检查网络或代理。");

    if (content.contains("GLFW") || content.contains("OpenGL") ||
        content.contains("glX") || content.contains("EAGL"))
        add("warning", "显卡/图形驱动", "检测到图形相关错误，可能由显卡驱动过旧引起。请更新显卡驱动后再试。");

    if (content.contains("Unable to make field") ||
        content.contains("IllegalAccessError"))
        add("warning", "反射权限错误", "Mod 与游戏版本不兼容，或缺少某个依赖 Mod。请检查已安装的 Mod。");

    if (issues.isEmpty())
        add("ok", "未发现明显问题", "日志尾部未检测到常见的崩溃关键字。可结合完整日志人工排查。");

    return issues;
}

// ---------------------------------------------------------------------------
// Crash analysis
// ---------------------------------------------------------------------------

namespace {

// Package prefixes owned by the game, the JDK, common third-party libraries or
// the mod loaders themselves. A stack frame under one of these is not "the
// culprit mod", so it is skipped when guessing a suspect.
bool isVanillaOrLibPackage(const QString &pkg)
{
    static const QStringList prefixes = {
        QStringLiteral("net.minecraft"), QStringLiteral("com.mojang"),
        QStringLiteral("java."), QStringLiteral("javax."),
        QStringLiteral("jdk."), QStringLiteral("sun."),
        QStringLiteral("com.sun."), QStringLiteral("org.lwjgl"),
        QStringLiteral("org.apache"), QStringLiteral("com.google"),
        QStringLiteral("it.unimi"), QStringLiteral("org.jetbrains"),
        QStringLiteral("org.slf4j"), QStringLiteral("org.objectweb"),
        QStringLiteral("oshi."), QStringLiteral("com.electronwill"),
        QStringLiteral("org.commonmark"), QStringLiteral("io.netty"),
        QStringLiteral("net.fabricmc.loader"), QStringLiteral("net.fabricmc.api"),
        QStringLiteral("org.quiltmc.loader"), QStringLiteral("net.minecraftforge"),
        QStringLiteral("net.neoforged"), QStringLiteral("cpw.mods"),
        QStringLiteral("org.spongepowered"), QStringLiteral("com.github.")
    };
    for (const QString &p : prefixes)
        if (pkg.startsWith(p))
            return true;
    return false;
}

// Matches a bare Java exception/error line, e.g.
//   java.lang.NullPointerException: Cannot invoke ...
//   net.minecraftforge.fml.ModLoadingException
const QRegularExpression &exceptionLineRe()
{
    static const QRegularExpression re(QStringLiteral(
        R"(^\s*((?:[A-Za-z_$][\w$]*\.)+[A-Za-z_$][\w$]*(?:Exception|Error|Throwable))(?::\s*(.*))?\s*$)"));
    return re;
}

// The last exception printed to a plain log is usually the fatal one.
QString lastExceptionLine(const QString &content)
{
    QString result;
    const QStringList lines = content.split('\n');
    for (const QString &l : lines) {
        if (l.trimmed().startsWith(QStringLiteral("at ")))
            continue;
        const auto m = exceptionLineRe().match(l);
        if (m.hasMatch())
            result = m.captured(0).trimmed();
    }
    return result;
}

} // namespace

QString KernelBridge::readTextFile(const QString &path, int maxBytes) const
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return QString();
    const QByteArray raw = f.read(maxBytes);
    f.close();
    return QString::fromUtf8(raw);
}

QString KernelBridge::findSessionCrashReport() const
{
    if (!m_launchManager)
        return QString();
    const QString gameDir = m_launchManager->gameDir();
    if (gameDir.isEmpty())
        return QString();

    QDir dir(gameDir + "/crash-reports");
    if (!dir.exists())
        return QString();

    // QDir::Time sorts newest first; only accept files written around or after
    // this launch so a stale report from an earlier session is ignored.
    const QFileInfoList infos =
        dir.entryInfoList(QStringList() << QStringLiteral("crash-*.txt"),
                          QDir::Files, QDir::Time);
    for (const QFileInfo &fi : infos) {
        if (m_launchStartMs <= 0
            || fi.lastModified().toMSecsSinceEpoch() >= m_launchStartMs - 5000)
            return fi.absoluteFilePath();
    }
    return QString();
}

QString KernelBridge::findSessionJvmErrorLog() const
{
    if (!m_launchManager)
        return QString();
    const QString gameDir = m_launchManager->gameDir();
    if (gameDir.isEmpty())
        return QString();

    QDir dir(gameDir);
    const QFileInfoList infos =
        dir.entryInfoList(QStringList() << QStringLiteral("hs_err_pid*.log"),
                          QDir::Files, QDir::Time);
    for (const QFileInfo &fi : infos) {
        if (m_launchStartMs <= 0
            || fi.lastModified().toMSecsSinceEpoch() >= m_launchStartMs - 5000)
            return fi.absoluteFilePath();
    }
    return QString();
}

QVariantMap KernelBridge::parseCrashReport(const QString &content) const
{
    QVariantMap out;
    if (content.isEmpty())
        return out;

    const QStringList lines = content.split('\n');

    QString description, mcVersion, modLauncher, fabricLoader;
    QString excType, excMsg, causedBy;
    QStringList frames;
    bool tookException = false;

    for (const QString &line : lines) {
        const QString t = line.trimmed();

        if (description.isEmpty() && t.startsWith(QStringLiteral("Description: "))) {
            description = t.mid(13).trimmed();
            continue;
        }
        if (mcVersion.isEmpty() && t.startsWith(QStringLiteral("Minecraft Version: "))) {
            mcVersion = t.mid(19).trimmed();
            continue;
        }
        if (modLauncher.isEmpty() && t.startsWith(QStringLiteral("Mod Launcher: "))) {
            modLauncher = t.mid(14).trimmed();
            continue;
        }
        if (fabricLoader.isEmpty() && t.startsWith(QStringLiteral("Fabric Loader: "))) {
            fabricLoader = t.mid(15).trimmed();
            continue;
        }
        if (causedBy.isEmpty() && t.startsWith(QStringLiteral("Caused by: ")))
            causedBy = t.mid(11).trimmed();

        if (t.startsWith(QStringLiteral("at "))) {
            if (frames.size() < 24)
                frames << t.mid(3);
            continue;
        }

        // The primary exception is the first exception-looking, non-frame line
        // (it sits right under the "Description:" header in a crash report).
        if (!tookException && !t.startsWith(QStringLiteral("Caused by:"))
            && !t.startsWith(QStringLiteral("--"))) {
            const auto m = exceptionLineRe().match(line);
            if (m.hasMatch()) {
                excType = m.captured(1);
                excMsg = m.captured(2);
                tookException = true;
            }
        }
    }

    // Guess the culprit mod from the first non-vanilla stack frame.
    QString suspect;
    for (const QString &f : frames) {
        const QString dotted = f.section('(', 0, 0).trimmed();
        QStringList parts = dotted.split('.');
        if (parts.size() < 3)
            continue;
        parts.removeLast();          // drop the method name
        parts.removeLast();          // drop the class name
        if (parts.isEmpty())
            continue;
        if (isVanillaOrLibPackage(parts.join('.')))
            continue;
        QStringList root = parts;
        if (root.size() > 3)
            root = root.mid(0, 3);
        suspect = root.join('.');
        break;
    }

    out["description"] = description;
    out["minecraftVersion"] = mcVersion;
    out["modLoader"] = !modLauncher.isEmpty()
                           ? modLauncher
                           : (!fabricLoader.isEmpty()
                                  ? (QStringLiteral("Fabric ") + fabricLoader)
                                  : QString());
    out["exceptionType"] = excType;
    out["exception"] = excType.isEmpty()
                           ? QString()
                           : (excMsg.isEmpty() ? excType
                                               : (excType + QStringLiteral(": ") + excMsg));
    out["causedBy"] = causedBy;
    out["suspectedMod"] = suspect;
    return out;
}

void KernelBridge::classifyCrash(QVariantMap &info, const QString &content) const
{
    const bool oom = content.contains("OutOfMemoryError")
                     || content.contains("Java heap space")
                     || content.contains("Not enough memory")
                     || content.contains("unable to create new native thread")
                     || content.contains("insufficient memory");
    const bool javaVer = content.contains("UnsupportedClassVersionError")
                         || content.contains("Unsupported major.minor version")
                         || content.contains("class file has wrong version");
    const bool mainClass = content.contains("Could not find or load main class")
                           || content.contains("NoClassDefFoundError: net/minecraft/client/main/Main")
                           || content.contains("Failed to find main class");
    const bool graphics = content.contains("GLFW")
                          || content.contains("OpenGL")
                          || content.contains("Pixel format")
                          || content.contains("Failed to create display")
                          || content.contains("Failed to create window")
                          || content.contains("WGL");
    const bool native = info.value("source").toString() == QStringLiteral("hserr")
                        || content.contains("EXCEPTION_ACCESS_VIOLATION")
                        || content.contains("SIGSEGV")
                        || content.contains("# A fatal error has been detected")
                        || content.contains("# Problematic frame:");
    const bool modIssue = content.contains("Mixin")
                          || content.contains("mixin")
                          || content.contains("NoSuchMethodError")
                          || content.contains("NoClassDefFoundError")
                          || content.contains("ClassNotFoundException")
                          || content.contains("Incompatible mod")
                          || content.contains("IllegalAccessError")
                          || content.contains("Unable to make field");
    const bool network = content.contains("java.net.ConnectException")
                         || content.contains("UnknownHostException")
                         || content.contains("SocketTimeoutException")
                         || content.contains("java.net.SocketException");

    QString category = QStringLiteral("unknown");
    if (oom)                 category = QStringLiteral("out_of_memory");
    else if (javaVer)        category = QStringLiteral("java_version");
    else if (mainClass)      category = QStringLiteral("main_class");
    else if (graphics)       category = QStringLiteral("graphics");
    else if (native)         category = QStringLiteral("native");
    else if (modIssue)       category = QStringLiteral("mod_issue");
    else if (network)        category = QStringLiteral("network");

    info["category"] = category;

    // Fall back to the parsed exception as the headline description when the
    // source was a plain log (no "Description:" header).
    if (info.value("description").toString().isEmpty()) {
        const QString ex = info.value("exception").toString();
        if (!ex.isEmpty())
            info["description"] = ex;
    }
}

void KernelBridge::analyzeGameResult(int exitCode)
{
    if (!m_launchManager)
        return;

    // Already reported for this run (e.g. launchFailed fired first).
    if (m_crashReported)
        return;

    // A deliberate stop (kill button / cancel / shutdown) is not a crash, even
    // though the process may exit with a non-zero code.
    if (m_launchManager->userStopRequested()) {
        mc_info("[Crash] game stopped by user (exit=%d); skipping crash analysis", exitCode);
        return;
    }

    const QString gameDir = m_launchManager->gameDir();
    const QString logPath = gameDir.isEmpty() ? QString()
                                              : (gameDir + "/game_output.log");
    const QString reportPath = findSessionCrashReport();
    const QString hsErrPath = findSessionJvmErrorLog();

    QString source, content;
    if (!reportPath.isEmpty()) {
        source = QStringLiteral("report");
        content = readTextFile(reportPath, 1024 * 1024);
    } else if (!hsErrPath.isEmpty()) {
        source = QStringLiteral("hserr");
        content = readTextFile(hsErrPath, 256 * 1024);
    } else if (exitCode != 0) {
        source = QStringLiteral("log");
        content = readFileTail(logPath, 800);
    } else {
        // Clean exit with no crash report -> a normal quit.
        mc_info("[Crash] game exited normally (code 0); no crash detected");
        return;
    }

    QVariantMap info;
    info["crashed"] = true;
    info["source"] = source;
    info["exitCode"] = exitCode;
    info["reportPath"] = reportPath;
    info["hsErrPath"] = hsErrPath;
    info["logPath"] = logPath;

    if (source == QStringLiteral("report")) {
        info.insert(parseCrashReport(content));
    } else if (source == QStringLiteral("hserr")) {
        info["exceptionType"] = QStringLiteral("JVM fatal error");
        info["exception"] = QStringLiteral("JVM fatal error");
        info["description"] = QStringLiteral("JVM fatal error");
    } else {
        const QString ex = lastExceptionLine(content);
        info["exception"] = ex;
        info["exceptionType"] = ex.section(':', 0, 0).trimmed();
    }

    classifyCrash(info, content);

    m_lastCrash = info;
    if (!reportPath.isEmpty())
        m_lastCrashReportPath = reportPath;
    else if (!hsErrPath.isEmpty())
        m_lastCrashReportPath = hsErrPath;
    else
        m_lastCrashReportPath = logPath;

    m_crashReported = true;

    mc_info("[Crash] detected: category=%s exit=%d source=%s report=%s",
            info.value("category").toString().toUtf8().constData(),
            exitCode, source.toUtf8().constData(),
            m_lastCrashReportPath.toUtf8().constData());

    emit lastCrashChanged();
    emit gameCrashed(info);
}

void KernelBridge::analyzeLaunchFailure(const QString &message)
{
    if (!m_launchManager)
        return;
    if (m_crashReported || m_launchManager->userStopRequested())
        return;

    const QString gameDir = m_launchManager->gameDir();
    const QString logPath = gameDir.isEmpty() ? QString()
                                              : (gameDir + "/game_output.log");

    QVariantMap info;
    info["crashed"] = true;
    info["source"] = QStringLiteral("start");
    info["category"] = QStringLiteral("launch_failed");
    info["exception"] = message;
    info["exceptionType"] = message;
    info["description"] = message;
    info["logPath"] = logPath;

    m_lastCrash = info;
    m_lastCrashReportPath = logPath;
    m_crashReported = true;

    mc_info("[Crash] launch failed: %s", message.toUtf8().constData());

    emit lastCrashChanged();
    emit gameCrashed(info);
}

QVariantList KernelBridge::listDir(const QString &path) const
{
    QVariantList entries;
    QDir dir(path);
    if (!dir.exists()) return entries;

    const QFileInfoList infos = dir.entryInfoList(
        QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden,
        QDir::DirsFirst | QDir::Name);

    for (const auto &fi : infos) {
        QVariantMap m;
        m["name"] = fi.fileName();
        m["path"] = fi.absoluteFilePath();
        m["isDir"] = fi.isDir();
        m["size"] = fi.isFile() ? fi.size() : qint64(0);
        m["modified"] = fi.lastModified().toString("yyyy-MM-dd HH:mm:ss");
        entries.append(m);
    }
    return entries;
}

QString KernelBridge::localPathFromUrl(const QUrl &url) const
{
    if (url.isLocalFile())
        return url.toLocalFile();
    return url.toString();
}

void KernelBridge::revealInExplorer(const QString &path)
{
    const QString native = QDir::toNativeSeparators(path);
#ifdef Q_OS_WIN
    QProcess::startDetached(QStringLiteral("explorer.exe"),
                            QStringList() << QStringLiteral("/select,") << native);
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(path));
#endif
}

void KernelBridge::launchGame(int memory)
{
    if (!m_launchManager || !m_authManager || !m_javaManager) return;

    // Prevent concurrent Java download from multiple rapid launch clicks
    if (m_javaDownloading) {
        mc_info("launchGame: Java download already in progress, ignoring");
        return;
    }

    m_launchMemory = memory;
    m_launchCancelled = false;
    m_crashReported = false;
    // Record when this launch attempt began so the crash detector can tell a
    // crash report written by this run apart from stale files left by earlier
    // sessions in the same game directory.
    m_launchStartMs = QDateTime::currentMSecsSinceEpoch();

    // Read the global memory mode before applying per-instance overrides.
    QString memMode = m_settingsManager
                          ? m_settingsManager->value("java/memoryMode", "auto").toString()
                          : QStringLiteral("auto");

    // Apply per-instance launch settings (isolation, JVM args, java path,
    // memory, resolution/fullscreen) from the selected instance's settings.ini
    QString verId = m_launchManager->versionId();
    if (m_settingsManager && !verId.isEmpty()) {
        m_settingsManager->setInstance(verId);
        if (m_settingsManager->contains("launch/jvmArgs"))
            m_launchManager->setExtraJvmArgs(m_settingsManager->value("launch/jvmArgs").toString());
        if (m_settingsManager->contains("launch/jvmOptimize"))
            m_launchManager->setJvmOptimize(m_settingsManager->value("launch/jvmOptimize", false).toBool());
        if (m_settingsManager->contains("launch/javaPath"))
            m_launchManager->setJavaPath(m_settingsManager->value("launch/javaPath").toString());
        if (m_settingsManager->contains("launch/memory"))
            m_launchMemory = m_settingsManager->value("launch/memory").toInt();
        bool fullscreen = m_settingsManager->value("launch/fullscreen", false).toBool();
        int rw = m_settingsManager->value("launch/resolutionW", 0).toInt();
        int rh = m_settingsManager->value("launch/resolutionH", 0).toInt();
        m_settingsManager->endInstance();
        
        // On macOS, some versions default to fullscreen, so ensure we respect the setting
        #ifdef Q_OS_MACOS
        if (fullscreen && m_settingsManager->value("launch/resolutionMode", 0).toInt() != 1) {
            // If in custom mode but fullscreen is true, check if it's the default
            // This prevents macOS from forcing fullscreen when not explicitly requested
            fullscreen = false;
        }
        #endif
        
        m_launchManager->setFullscreen(fullscreen);
        m_launchManager->setResolution(rw, rh);
    }

    // Auto mode: use the multi-tier budget allocator to size the heap from
    // currently available memory. Falls back to total RAM on platforms where
    // available-memory query is unavailable.
    if (memMode == "auto" || m_launchMemory <= 0) {
        m_launchMemory = computeAutoMemoryMB(1024);
    }

    mc_info("launchGame: verId=%s javaPath=%s mcDir=%s",
            m_launchManager->versionId().toUtf8().constData(),
            m_launchManager->javaPath().toUtf8().constData(),
            m_launchManager->mcDir().toUtf8().constData());

    // If Java is already set (from settings), proceed directly
    if (!m_launchManager->javaPath().isEmpty()) {
        doAuthAndLaunch();
        return;
    }

    setJavaDownloading(true);

    const int requiredJava = readRequiredJavaVersion(
        m_launchManager->versionId(), m_launchManager->mcDir());

    const QString runtimeDir = s_launcherDir.isEmpty()
                                   ? QCoreApplication::applicationDirPath() + "/.runtime"
                                   : s_launcherDir + "/.runtime";
    // JVM resolved by a previous launch: verifying it is one cheap QProcess
    // probe, so a returning user never pays for a directory scan at all.
    const QString cachedJava = m_settingsManager
        ? m_settingsManager->globalValue("java/foundPath").toString()
        : QString();
    const int cachedMajor = m_settingsManager
        ? m_settingsManager->globalValue("java/foundMajor", 0).toInt()
        : 0;

    // Run Java detection on background thread to prevent UI freeze
    QPointer<KernelBridge> guard(this);
    std::thread([this, guard, requiredJava, runtimeDir, cachedJava, cachedMajor]() {
        mc_info("Java detection: need version %d", requiredJava);

        // Helper: verify the actual major version of a java executable.
        // Returns -1 on failure (binary doesn't exist, command errors, etc.).
        auto verifyJavaVersion = [](const QString &javaExe, int expected) -> int {
            if (!QFile::exists(javaExe)) return -1;
            QProcess proc;
            proc.setProgram(javaExe);
            proc.setArguments({"-version"});
            proc.setProcessChannelMode(QProcess::MergedChannels);
            proc.start();
            if (!proc.waitForFinished(5000)) return -1;
            QString output = QString::fromUtf8(proc.readAllStandardOutput());
            // Match patterns like "17.0.1", "17.0.11", "25-ea", "21.0.4", etc.
            QRegularExpression re(R"(\b(\d+)\b)");
            auto it = re.globalMatch(output);
            if (it.hasNext()) {
                int major = it.next().captured(1).toInt();
                mc_info("Java version check: %s -> major=%d (expected %d)",
                        javaExe.toUtf8().constData(), major, expected);
                return major;
            }
            return -1;
        };

        // Hand a resolved JVM back to the GUI thread, remember it for the next
        // launch and continue with the normal launch handshake.
        auto acceptJava = [this, guard, requiredJava](const QString &path) {
            if (!guard) return;
            QMetaObject::invokeMethod(this, [this, path, requiredJava]() {
                if (m_launchCancelled) {
                    setJavaDownloading(false);
                    return;
                }
                if (m_settingsManager) {
                    m_settingsManager->setGlobalValue("java/foundPath", path);
                    m_settingsManager->setGlobalValue("java/foundMajor", requiredJava);
                }
                m_launchManager->setJavaPath(path);
                setJavaDownloading(false);
                onJavaReady();
            }, Qt::QueuedConnection);
        };

        // 0. JVM resolved on a previous launch.
        if (cachedMajor == requiredJava && !cachedJava.isEmpty()
            && verifyJavaVersion(cachedJava, requiredJava) == requiredJava) {
            mc_info("Found cached Java %d: %s", requiredJava,
                    cachedJava.toUtf8().constData());
            acceptJava(cachedJava);
            return;
        }

        // 1. Bounded probe shared with the Forge-install path: our own runtime
        //    directory first (verified to be a complete JDK), then JAVA_HOME,
        //    PATH and the usual vendor install roots. Returns in well under a
        //    second on a typical machine and covers almost every real install.
        const QString quickJava = JavaManager::findInstalledJava(runtimeDir, requiredJava);
        if (!quickJava.isEmpty()) {
            mc_info("Found system Java %d (bounded scan): %s", requiredJava,
                    quickJava.toUtf8().constData());
            acceptJava(quickJava);
            return;
        }

        // 2. Exhaustive kernel scan as a last resort. It walks the user profile
        //    several levels deep, so drop this thread below normal priority to
        //    keep the UI (and the rest of the desktop) responsive while it runs.
        mc_info("Java quick scan found nothing, running full scan...");
#ifdef Q_OS_WIN
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
#endif
        McJavaRuntime runtimes[128];
        const int count = mc_java_find_all(runtimes, 128);
        for (int i = 0; i < count; ++i) {
            if (runtimes[i].major_version != requiredJava) continue;
            acceptJava(QString::fromUtf8(runtimes[i].path));
            return;
        }

        // 3. No matching Java found — download required version
        mc_info("No Java %d found, downloading...", requiredJava);
        if (!guard) return;
        QMetaObject::invokeMethod(this, [this, requiredJava]() {
            // javaDownloading intentionally stays true: the launch page keeps
            // showing the Java phase (now with a live percentage) until the
            // runtime is ready. It is cleared in onJavaDownloaded() or in the
            // failure handler below.
            m_javaManager->downloadJava(requiredJava);
            connect(m_javaManager, &JavaManager::javaDownloaded,
                    this, &KernelBridge::onJavaDownloaded, Qt::SingleShotConnection);
            connect(m_javaManager, &JavaManager::javaDownloadFailed, this, [this](int ver) {
                mc_error("Java %d download failed", ver);
                setJavaDownloading(false);
                mc_qt_download_set_cancel(0);
            }, Qt::SingleShotConnection);
        }, Qt::QueuedConnection);
    }).detach();
}

void KernelBridge::onJavaDownloaded(const QString &path, int ver)
{
    setJavaDownloading(false);
    mc_info("[Bridge] javaDownloaded: path=%s ver=%d", path.toUtf8().constData(), ver);
    if (m_launchCancelled) return;
    m_launchManager->setJavaPath(path);
    onJavaReady();
}

void KernelBridge::cancelLaunch()
{
    if (!m_launchManager) return;

    if (m_launchManager->running()) {
        mc_info("[Bridge] cancelLaunch: stopping running game");
        m_launchManager->stop();
        return;
    }
    if (m_javaDownloading) {
        mc_info("[Bridge] cancelLaunch: cancelling Java download");
        m_launchCancelled = true;
        if (m_javaManager && m_javaManager->downloadBusy())
            m_javaManager->cancelDownloadJava();
        else
            m_downloadManager->cancelAll();
        return;
    }
    if (m_launchManager->verifying()) {
        mc_info("[Bridge] cancelLaunch: cancelling verification");
        m_launchCancelled = true;
        mc_qt_download_set_cancel(1);
        m_launchManager->setCancelRequested(true);
        return;
    }
}

void KernelBridge::onJavaReady()
{
    m_launchManager->setMemory(m_launchMemory);
    doAuthAndLaunch();
}

void KernelBridge::doAuthAndLaunch()
{
    // If not logged in, auto-login offline with default name
    if (!m_authManager->loggedIn()) {
        m_authManager->addOfflineAccount("Player");
    }
    m_launchManager->setSession(m_authManager->session());
    m_launchManager->setMemory(m_launchMemory);

    connect(m_authManager, &AuthManager::refreshCompleted, this, [this](bool ok) {
        if (m_launchCancelled) {
            setJavaDownloading(false);
            return;
        }
        if (ok) {
            m_launchManager->setSession(m_authManager->session());
            m_launchManager->launch();
        }
    }, Qt::SingleShotConnection);

    m_authManager->refreshBeforeLaunch();
}

#include "KernelBridge.moc"
