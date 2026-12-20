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
#ifndef KERNELBRIDGE_H
#define KERNELBRIDGE_H

#include <QObject>
#include <QString>
#include <QDir>
#include <QUrl>
#include <QPalette>

#include "VersionManager.h"
#include "DownloadManager.h"
#include "AuthManager.h"
#include "JavaManager.h"
#include "ModManager.h"
#include "SearchManager.h"
#include "InstallManager.h"
#include "ModpackManager.h"
#include "LaunchManager.h"
#include "InstanceManager.h"
#include "SettingsManager.h"
#include "SkinManager.h"

class LauncherMemoryOptimizer;

class QQuickWindow;
class QQmlEngine;
class QEvent;
class QNetworkAccessManager;
class QNetworkReply;

class KernelBridge : public QObject
{
    Q_OBJECT
    Q_PROPERTY(VersionManager *versionManager READ versionManager CONSTANT)
    Q_PROPERTY(DownloadManager *downloadManager READ downloadManager CONSTANT)
    Q_PROPERTY(AuthManager *authManager READ authManager CONSTANT)
    Q_PROPERTY(JavaManager *javaManager READ javaManager CONSTANT)
    Q_PROPERTY(ModManager *modManager READ modManager CONSTANT)
    Q_PROPERTY(SearchManager *searchManager READ searchManager CONSTANT)
    Q_PROPERTY(InstallManager *installManager READ installManager CONSTANT)
    Q_PROPERTY(ModpackManager *modpackManager READ modpackManager CONSTANT)
    Q_PROPERTY(LaunchManager *launchManager READ launchManager CONSTANT)
    Q_PROPERTY(InstanceManager *instanceManager READ instanceManager CONSTANT)
    Q_PROPERTY(SettingsManager *settingsManager READ settingsManager CONSTANT)
    Q_PROPERTY(SkinManager *skinManager READ skinManager CONSTANT)
    Q_PROPERTY(QString mcDir READ mcDir CONSTANT)
    Q_PROPERTY(bool javaDownloading READ javaDownloading NOTIFY javaDownloadingChanged)
    Q_PROPERTY(bool memOptimizing READ memOptimizing NOTIFY memOptimizingChanged)
    Q_PROPERTY(QString modSource READ modSource NOTIFY modSourceChanged)
    // First launch after an update: the "what's new" dialog stays pending until
    // the user dismisses it (main.qml binds the dialog to these properties).
    Q_PROPERTY(bool showChangelog READ showChangelog NOTIFY showChangelogChanged)
    Q_PROPERTY(QString changelogVersion READ changelogVersion NOTIFY showChangelogChanged)
    // Kernel version: last git commit short-hash of the bundled kernel,
    // baked in at build time via -DKERNEL_GIT_HASH="...".
    Q_PROPERTY(QString kernelVersion READ kernelVersion CONSTANT)

public:
    static KernelBridge *instance();
    static void initialize(const QString &lang = "zh", const QString &mcDir = QString());
    static void setLauncherDir(const QString &dir);
    static void shutdown();

    VersionManager *versionManager() const { return m_versionManager; }
    DownloadManager *downloadManager() const { return m_downloadManager; }
    AuthManager *authManager() const { return m_authManager; }
    JavaManager *javaManager() const { return m_javaManager; }
    ModManager *modManager() const { return m_modManager; }
    SearchManager *searchManager() const { return m_searchManager; }
    InstallManager *installManager() const { return m_installManager; }
    ModpackManager *modpackManager() const { return m_modpackManager; }
    LaunchManager *launchManager() const { return m_launchManager; }
    InstanceManager *instanceManager() const { return m_instanceManager; }
    SettingsManager *settingsManager() const { return m_settingsManager; }
    SkinManager *skinManager() const { return m_skinManager; }

    QString mcDir() const { return m_mcDir; }
    QString kernelVersion() const {
#ifdef KERNEL_GIT_HASH_SHORT
        return QStringLiteral(KERNEL_GIT_HASH_SHORT);
#else
        return QStringLiteral("unknown");
#endif
    }
    void setMcDir(const QString &dir) { m_mcDir = dir; }
    // Registers the main window so system palette changes (accent colour,
    // light/dark, inactive state) are forwarded to QML.
    void setMainWindow(QQuickWindow *window);
    void setEngine(QQmlEngine *engine) { m_engine = engine; }

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

public:

Q_INVOKABLE void setLanguage(const QString &lang);
    Q_INVOKABLE void setColorScheme(bool dark);
    Q_INVOKABLE void applyThemeMode(const QString &mode);
    Q_INVOKABLE void applyWindowTransparency(bool enabled);
    Q_INVOKABLE void restartApp();

    static QPalette paletteForScheme(bool dark);
    // Palette color properties for QML - these reflect the actual application palette
    // and are used to override SystemPalette on platforms where it doesn't update.
    Q_PROPERTY(QColor window      READ windowColor      NOTIFY paletteChanged)
    Q_PROPERTY(QColor windowText  READ windowText      NOTIFY paletteChanged)
    Q_PROPERTY(QColor base        READ baseColor       NOTIFY paletteChanged)
    Q_PROPERTY(QColor text        READ textColor       NOTIFY paletteChanged)
    Q_PROPERTY(QColor button      READ buttonColor     NOTIFY paletteChanged)
    Q_PROPERTY(QColor buttonText  READ buttonText      NOTIFY paletteChanged)
    Q_PROPERTY(QColor highlight   READ highlightColor  NOTIFY paletteChanged)
    Q_PROPERTY(QColor highlightedText READ highlightedTextColor NOTIFY paletteChanged)
    Q_PROPERTY(QColor placeholderText READ placeholderTextColor NOTIFY paletteChanged)
    Q_PROPERTY(QColor mid         READ midColor        NOTIFY paletteChanged)
    Q_PROPERTY(QColor midlight    READ midlightColor   NOTIFY paletteChanged)
    Q_PROPERTY(QColor light       READ lightColor      NOTIFY paletteChanged)
    Q_PROPERTY(QColor dark        READ darkColor       NOTIFY paletteChanged)
    Q_PROPERTY(QColor shadow      READ shadowColor     NOTIFY paletteChanged)
    Q_INVOKABLE QColor windowColor() const;
    Q_INVOKABLE QColor windowText() const;
    Q_INVOKABLE QColor baseColor() const;
    Q_INVOKABLE QColor textColor() const;
    Q_INVOKABLE QColor buttonColor() const;
    Q_INVOKABLE QColor buttonText() const;
    Q_INVOKABLE QColor highlightColor() const;
    Q_INVOKABLE QColor highlightedTextColor() const;
    Q_INVOKABLE QColor placeholderTextColor() const;
    Q_INVOKABLE QColor midColor() const;
    Q_INVOKABLE QColor midlightColor() const;
    Q_INVOKABLE QColor lightColor() const;
    Q_INVOKABLE QColor darkColor() const;
    Q_INVOKABLE QColor shadowColor() const;
    // Version management (used by auto-update)
    Q_INVOKABLE QString readVersion() const;
    Q_INVOKABLE void writeVersion(const QString &version);
    // Changelog: set during initialize() when the shipped version differs from
    // the last one the user acknowledged. dismissChangelog() persists it so the
    // dialog is shown exactly once per update.
    bool showChangelog() const { return m_showChangelog; }
    QString changelogVersion() const { return m_changelogVersion; }
    Q_INVOKABLE void dismissChangelog();
    // Race GitHub vs Gitee release APIs, pick the lower-latency source.
    Q_INVOKABLE void checkForUpdate();
    Q_INVOKABLE void downloadUpdate();
    // Apply a downloaded update. Returns true when an updater was started and
    // the caller must exit immediately. With relaunch=false the platform
    // updater only installs (Windows: --update-only; Linux/macOS: no relaunch).
    Q_INVOKABLE bool installPendingUpdate(bool relaunch = true);
    // After the download finishes the user picks when to install:
    //   "now"   -> install + restart immediately (returns true: close window)
    //   "close" -> install when Beacon exits
    //   "next"  -> install on the next launch
    Q_INVOKABLE bool scheduleUpdateInstall(const QString &mode);
    // Close the install prompt without scheduling (payload stays and installs
    // on the next launch).
    Q_INVOKABLE void dismissUpdateReady();
    Q_INVOKABLE void cancelUpdate();          // dismiss the prompt
    Q_INVOKABLE void cancelUpdateDownload();  // abort transfer + delete temp file
    Q_INVOKABLE void addChangeLogEntry(const QString &entry);
    Q_INVOKABLE QStringList getChangeLog() const;
    // Window-close hook: cancel every in-flight task and sweep temp files.
    Q_INVOKABLE void prepareShutdown();

private:
    void startUpdateTransfer(const QString &primaryUrl, const QString &fallbackUrl,
                             const QString &partFile, const QString &dest);
    void startUpdateExtraction(const QByteArray &data, const QString &destDir,
                               const QString &partFile);
    void finishUpdateDownload(bool ok, const QString &error, bool silent = false);

public:
    Q_PROPERTY(QStringList changeLog READ getChangeLog NOTIFY changeLogChanged)
    Q_PROPERTY(bool checkingUpdate READ checkingUpdate NOTIFY checkingUpdateChanged)
    Q_PROPERTY(bool updateAvailable READ updateAvailable NOTIFY updateAvailableChanged)
    Q_PROPERTY(bool updateCheckFailed READ updateCheckFailed NOTIFY updateCheckFailedChanged)
    Q_PROPERTY(QString latestVersion READ latestVersion NOTIFY latestVersionChanged)
    Q_PROPERTY(bool updateDownloading READ updateDownloading NOTIFY updateStatsChanged)
    Q_PROPERTY(qreal updateProgress READ updateProgress NOTIFY updateStatsChanged)
    Q_PROPERTY(qint64 updateReceived READ updateReceived NOTIFY updateStatsChanged)
    Q_PROPERTY(qint64 updateTotal READ updateTotal NOTIFY updateStatsChanged)
    Q_PROPERTY(qint64 updateSpeedBytes READ updateSpeedBytes NOTIFY updateStatsChanged)
    // True once a downloaded update has been unpacked and is waiting for the
    // user to choose when it should be installed (drives UpdateInstallDialog).
    Q_PROPERTY(bool updateReady READ updateReady NOTIFY updateReadyChanged)
    bool updateAvailable() const { return m_updateAvailable; }
    bool checkingUpdate() const { return m_checkingUpdate; }
    bool updateCheckFailed() const { return m_updateCheckFailed; }
    bool updateReady() const { return m_updateReady; }
    QString latestVersion() const { return m_latestVersion; }
    bool updateDownloading() const { return m_updateDownloading; }
    qreal updateProgress() const { return m_updateProgress; }
    qint64 updateReceived() const { return m_updateReceived; }
    qint64 updateTotal() const { return m_updateTotal; }
    qint64 updateSpeedBytes() const { return m_updateSpeedBytes; }
    Q_INVOKABLE void launchGame(int memory = 4096);
    Q_INVOKABLE void cancelLaunch();
    Q_INVOKABLE void selectInstance(const QString &versionId, const QString &rootDir = QString());
    Q_INVOKABLE void setDownloadThreads(int n);
    Q_INVOKABLE void setDownloadSource(const QString &source);
    Q_INVOKABLE void setCurseForgeApiKey(const QString &key);
    Q_INVOKABLE void setModSource(const QString &source);
    // Fixed global User-Agent for all kernel HTTP requests (not user-configurable).
    void applyGlobalUserAgent();

    // Game directory for an instance: rootDir when version isolation is off,
    // otherwise rootDir/versions/<versionId>. Old data
    // under rootDir/instances/<versionId> is migrated on first access.
    Q_INVOKABLE QString gameDirFor(const QString &rootDir, const QString &versionId) const;
    Q_INVOKABLE void setInstanceIsolation(const QString &versionId, bool override, bool enabled);
    // Effective isolation: instance override if set, otherwise the global policy
    // ("off" | "loader" | "all").
    Q_INVOKABLE bool instanceIsolationEffective(const QString &rootDir, const QString &versionId) const;
    // True when the version id names a mod loader (Fabric/Forge/NeoForge/Quilt/LiteLoader).
    Q_INVOKABLE bool isLoaderVersion(const QString &versionId) const;

    Q_INVOKABLE int getRequiredJavaVersion() const;
    // Cached Minecraft-running flag: updated by the background poller,
    // exposed as a QML-accessible property so the main-thread Timer
    // can check it without blocking the event loop.
    Q_PROPERTY(bool minecraftRunning READ minecraftRunning NOTIFY minecraftRunningChanged)
    bool minecraftRunning() const { return m_minecraftRunning; }
    void setMinecraftRunning(bool v);
    Q_INVOKABLE void killAllMinecraft();
    // Total physical memory in MB (Win32 GlobalMemoryStatusEx; returns 0 on other OSes).
    Q_INVOKABLE int getSystemMemoryMB() const;
    // Available physical memory in MB at the time of call (Win32 GlobalMemoryStatusEx; returns 0 on other OSes).
    Q_INVOKABLE int getAvailableMemoryMB() const;
    // Compute an auto memory tier based on the multi-tier budget allocator.
    // Returns the recommended heap size in MB (at least minMB, defaults to 1024).
    Q_INVOKABLE int computeAutoMemoryMB(int minMB = 1024) const;
    // Auto-update helpers
    Q_INVOKABLE QString detectLinuxPackageType() const;
    Q_INVOKABLE void qmlCollectGarbage();
    // Explicit, user-confirmed memory reclaim that reproduces the historical
    // Java-download freeze (legacy concurrent manifest fetch on a worker
    // thread, cancelled once the file count is known; never downloads).
    Q_INVOKABLE void launcherMemoryOptimize();

    // Log viewer helpers
    Q_INVOKABLE QString readFileTail(const QString &path, int maxLines = 400) const;
    Q_INVOKABLE QVariantList diagnoseCrash(const QString &content) const;

    // Crash analysis: when a launched game exits abnormally, parse the
    // generated crash report (crash-reports/crash-*.txt), the JVM fatal error
    // log (hs_err_pid*.log) or the game output log and expose a structured,
    // human-readable diagnosis for the automatic crash dialog.
    Q_INVOKABLE QString readTextFile(const QString &path, int maxBytes = 262144) const;
    Q_INVOKABLE QString lastCrashReportPath() const { return m_lastCrashReportPath; }
    Q_PROPERTY(QVariantMap lastCrash READ lastCrash NOTIFY lastCrashChanged)
    QVariantMap lastCrash() const { return m_lastCrash; }

    // File manager helpers
    Q_INVOKABLE QVariantList listDir(const QString &path) const;
    Q_INVOKABLE void revealInExplorer(const QString &path);
    // Folder pickers hand QML a url. Converting it in QML via
    // url.toString().replace(/^file:\/\//, "") keeps a leading "/E:/..." on
    // Windows, which QDir cannot resolve (instances/installs silently land
    // nowhere). Always round-trip through QUrl::toLocalFile().
    Q_INVOKABLE QString localPathFromUrl(const QUrl &url) const;

    bool javaDownloading() const { return m_javaDownloading; }
    void setJavaDownloading(bool v);
    bool memOptimizing() const { return m_memOptimizing; }
    void setMemOptimizing(bool v);
    QString modSource() const { return m_modSource; }

signals:
    void javaDownloadingChanged();
    void memOptimizingChanged();
    void modSourceChanged();
    void minecraftRunningChanged();
    void paletteChanged();
    void updateAvailableChanged();
    void checkingUpdateChanged();
    void updateCheckFailedChanged();
    void latestVersionChanged();
    void changeLogChanged();
    void showChangelogChanged();
    void updateStatsChanged();
    void updateReadyChanged();
    // Emitted once per abnormal game exit with a structured, parsed diagnosis
    // (title/detail/category/exception/suspected mod/...). The QML crash dialog
    // listens to this to inform the player.
    void gameCrashed(const QVariantMap &info);
    void lastCrashChanged();

private:
    void doAuthAndLaunch();
    void onJavaReady();
    void onJavaDownloaded(const QString &path, int ver);

    // Crash detection/parsing helpers.
    void analyzeGameResult(int exitCode);
    // Process could not be created at all (no crash report available).
    void analyzeLaunchFailure(const QString &message);
    QString findSessionCrashReport() const;
    QString findSessionJvmErrorLog() const;
    QVariantMap parseCrashReport(const QString &content) const;
    void classifyCrash(QVariantMap &info, const QString &content) const;

    int readRequiredJavaVersion(const QString &verId, const QString &mcDir) const;
    explicit KernelBridge(QObject *parent = nullptr);
    ~KernelBridge() override;

    static KernelBridge *s_instance;
    static QString s_launcherDir;

    QString m_mcDir;
    int m_launchMemory = 4096;
    bool m_javaDownloading = false;
    bool m_memOptimizing = false;
    QString m_modSource = "modrinth";
    bool m_launchCancelled = false;
    bool m_colorSchemeHooked = false;
    bool m_applyingTheme = false;
    QQuickWindow *m_mainWindow = nullptr;
    QQmlEngine *m_engine = nullptr;
    VersionManager *m_versionManager = nullptr;
    DownloadManager *m_downloadManager = nullptr;
    AuthManager *m_authManager = nullptr;
    JavaManager *m_javaManager = nullptr;
    ModManager *m_modManager = nullptr;
    SearchManager *m_searchManager = nullptr;
    InstallManager *m_installManager = nullptr;
    ModpackManager *m_modpackManager = nullptr;
    LaunchManager *m_launchManager = nullptr;
    InstanceManager *m_instanceManager = nullptr;
    SettingsManager *m_settingsManager = nullptr;
    SkinManager *m_skinManager = nullptr;
    LauncherMemoryOptimizer *m_memOptimizer = nullptr;
    // Cached Minecraft-running state (updated by background poller, not on main thread).
    bool m_minecraftRunning = false;

    bool m_updateAvailable = false;
    bool m_checkingUpdate = false;
    bool m_updateCheckFailed = false;
    // Download finished and unpacked; waiting for the install-time choice.
    bool m_updateReady = false;
    QString m_latestVersion;
    QStringList m_changeLog;
    // Pending "what's new" dialog (first launch after an update).
    bool m_showChangelog = false;
    QString m_changelogVersion;
    // Update transfer state (rendered by the download status panel)
    bool m_updateDownloading = false;
    qreal m_updateProgress = 0.0;
    qint64 m_updateReceived = 0;
    qint64 m_updateTotal = 0;
    qint64 m_updateSpeedBytes = 0;
    // Winning release host from the latency race ("github" / "gitee").
    QString m_updateSource = QStringLiteral("github");
    // Active transfer targets so cancel/close can sweep the exact temp file.
    QString m_updatePartPath;
    QString m_updateDestPath;
    // True while the downloaded zip is being unpacked on a worker thread;
    // the GUI stays responsive, only cancel is suppressed during this window.
    bool m_updateExtracting = false;
    QNetworkReply *m_updateReply = nullptr;   // active transfer, owned by nam
    QNetworkAccessManager *m_updateNam = nullptr;
    // Crash analysis state: structured diagnosis of the most recent crash and
    // the wall-clock time of the current/last launch (used to find crash
    // reports created during that session).
    QVariantMap m_lastCrash;
    QString m_lastCrashReportPath;
    qint64 m_launchStartMs = 0;
    // Guards against reporting the same failed run twice (e.g. a native crash
    // emitting both errorOccurred and finished).
    bool m_crashReported = false;
};

#endif
