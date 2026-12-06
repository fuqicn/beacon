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
#include <QGuiApplication>
#include <QCoreApplication>
#include <QApplication>
#include <QWidget>
#include <QFont>
#include <QQmlApplicationEngine>
#include <QQuickWindow>
#include <QQmlContext>
#include <QQmlComponent>
#include <QQuickStyle>
#include <QOperatingSystemVersion>
#include <QDir>
#include <QDateTime>
#include <QSvgRenderer>
#include <QPainter>
#include <QPixmap>
#include <QQuickImageProvider>
#include <QQuickAsyncImageProvider>
#include <QQuickImageResponse>
#include <QQuickTextureFactory>
#include <QSettings>
#include <QIcon>
#include <QStyleHints>
#include <QThreadPool>
#include <QVector>
#include <QFile>
#include <QDesktopServices>
#include <QFileInfo>
#include <QUrl>
#include <QPixmapCache>
#include <QCache>
#include <QTimer>
#include <QAbstractEventDispatcher>
#include <QLocale>
#include <QSemaphore>
#include <QCryptographicHash>
#include <QPointer>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMessageBox>
#include <cstdlib>
#include <ctime>
#include <atomic>
#include <thread>
#include <chrono>
#include <exception>
#include <QElapsedTimer>
#include <mc_log.h>
#include <mc_mod.h>
#include <mc_download_qt.h>

class SplashWidget : public QWidget
{
public:
    explicit SplashWidget(const QPixmap &pixmap)
        : m_pixmap(pixmap)
    {
        // Transparent background so the rounded-rect pixmap's corners are
        // visibly rounded from the very first frame instead of showing a
        // square window until the content is painted.
        setAttribute(Qt::WA_TranslucentBackground, true);
        setFixedSize(pixmap.size() / pixmap.devicePixelRatio());
    }

    void setPixmap(const QPixmap &pixmap)
    {
        m_pixmap = pixmap;
        setFixedSize(pixmap.size() / pixmap.devicePixelRatio());
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.drawPixmap(0, 0, m_pixmap);
    }

private:
    QPixmap m_pixmap;
};

#include "KernelBridge.h"
#include "I18nManager.h"
#include "VersionGroupModel.h"
#include <mc_download.h>
#include <mc_http.h>
#include <mc_mod.h>
#include "ModManager.h"
#include <mc_log.h>

class TintedIconProvider : public QQuickImageProvider
{
public:
    TintedIconProvider()
        : QQuickImageProvider(QQuickImageProvider::Image)
    {
        m_cache.setMaxCost(64);
    }

    QImage requestImage(const QString &id, QSize *size, const QSize &requestedSize) override
    {
        QStringList parts = id.split('/', Qt::SkipEmptyParts);
        QString name = parts.value(0);
        QColor color = Qt::white;
        if (parts.size() >= 4) {
            color = QColor(
                qBound(0, parts[1].toInt(), 255),
                qBound(0, parts[2].toInt(), 255),
                qBound(0, parts[3].toInt(), 255)
            );
        }

        QSize s = requestedSize.isValid() ? requestedSize : QSize(24, 24);

        // Simple icon cache keyed on name+tint+size (size mismatch causes blurry scaling)
        QString cacheKey = name + "/" + QString::number(color.rgba(), 16)
            + "/" + QString::number(s.width()) + "x" + QString::number(s.height());
        if (QImage *cached = m_cache.object(cacheKey)) {
            if (size) *size = cached->size();
            return *cached;
        }

        QSvgRenderer renderer(QStringLiteral(":/icons/%1.svg").arg(name));
        if (!renderer.isValid()) {
            if (size) *size = QSize(1, 1);
            QImage empty(1, 1, QImage::Format_ARGB32_Premultiplied);
            m_cache.insert(cacheKey, new QImage(empty));
            return empty;
        }

        QImage image(s, QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::transparent);

        QPainter painter(&image);
        painter.setRenderHint(QPainter::Antialiasing);
        renderer.render(&painter);
        painter.end();

        for (int y = 0; y < image.height(); ++y) {
            auto *line = reinterpret_cast<QRgb *>(image.scanLine(y));
            for (int x = 0; x < image.width(); ++x) {
                int a = qAlpha(line[x]);
                if (a > 0) {
                    line[x] = qRgba(
                        qBound(0, (color.red() * a + 127) / 255, 255),
                        qBound(0, (color.green() * a + 127) / 255, 255),
                        qBound(0, (color.blue() * a + 127) / 255, 255),
                        a
                    );
                }
            }
        }

        if (size) *size = s;
        m_cache.insert(cacheKey, new QImage(image));
        return image;
    }

private:
    QCache<QString, QImage> m_cache;
};

// Rendering-side liveness. beforeRendering/afterRendering fire on the render
// thread, frameSwapped on the GUI thread; icons are delivered from the image
// pool. If the GUI freezes while these are stale the stall is not in QML/JS at
// all - it is the render thread stuck uploading cover textures or waiting on
// the GPU, with the GUI parked on the render synchronization point.
static std::atomic<qint64> g_lastFrameSwappedMs{0};
static std::atomic<qint64> g_lastBeforeRenderingMs{0};
static std::atomic<qint64> g_lastAfterRenderingMs{0};
static std::atomic<qint64> g_lastIconDeliverMs{0};
static std::atomic<int> g_iconDeliverCount{0};

// Event-loop state. A stall that reports "in (idle)" is NOT inside notify() -
// it sits either in the dispatcher's native wait or in code that runs between
// dispatches (window procedure, a DirectConnection slot, a system call).
// aboutToBlock/awake tell those apart: a fresh aboutToBlock with no awake means
// the loop is parked in its wait; both stale means the thread is stuck in code.
static std::atomic<qint64> g_lastAboutToBlockMs{0};
static std::atomic<qint64> g_lastAwakeMs{0};
static std::atomic<qint64> g_lastNotifyEnterMs{0};
static std::atomic<qint64> g_lastNotifyExitMs{0};

// Snapshot of the GUI thread's stack, taken while the loop is frozen. Every
// timestamp so far says the thread left its last event, announced aboutToBlock,
// and never came back - which no signal or slot can explain. Only the stack can.
//
// Built once at startup so the capture itself never calls anything that takes
// the loader lock: suspending a thread that holds it would deadlock this very
// capture. Frames are gathered by reading the live stack for addresses that
// fall inside a known module rather than unwinding, so no .pdata, no dbghelp
// and no allocation happen while the target is suspended.
struct StackModule { uintptr_t lo; uintptr_t hi; const char *name; };
static StackModule g_stackModules[512];
static char g_stackModuleNames[512][64];
static int g_stackModuleCount = 0;
static std::atomic<bool> g_stackCaptured{false};
// buildStackModuleTable()/moduleFor() live next to captureGuiStack() below,
// after <windows.h> - they are Windows-only and cannot compile up here.

class ModIconResponse : public QQuickImageResponse
{
public:
    ModIconResponse(const QString &url)
        : m_url(url), m_cancelled(false)
    {
    }

    QQuickTextureFactory *textureFactory() const override
    {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }

    void cancel() override
    {
        m_cancelled = true;
    }

    void deliver(const QImage &image)
    {
        if (m_cancelled)
            return;
        m_image = image;
        // Marked so a stall report can say whether covers were landing right
        // before the freeze (texture upload is the prime suspect for a
        // zero-CPU stall that starts when a list paints).
        g_lastIconDeliverMs.store(QDateTime::currentMSecsSinceEpoch(),
                                  std::memory_order_relaxed);
        g_iconDeliverCount.fetch_add(1, std::memory_order_relaxed);
        emit finished();
    }

    QString url() const { return m_url; }
    bool cancelled() const { return m_cancelled; }

private:
    QString m_url;
    QImage m_image;
    bool m_cancelled;
};

class ModIconProvider : public QQuickAsyncImageProvider
{
public:
    ModIconProvider()
    {
        // Byte-accounted cache: cost is KiB per entry, 16 MiB ceiling.
        // Entries are pre-scaled thumbnails, so hundreds of items fit.
        m_memCache.setMaxCost(16 * 1024);
        m_pool.setMaxThreadCount(8);
        m_pool.setExpiryTimeout(30000);
    }

    void setIconsDir(const QString &dir)
    {
        m_iconsDir = dir;
        QDir().mkpath(m_iconsDir);
        // Prune the on-disk cache in the background so startup IO stays off
        // the UI thread.
        m_pool.start([dir]() { pruneIconCache(dir); });
    }

    // Keep the on-disk cover cache bounded. Once total size crosses
    // kHighBytes, delete the oldest files until it falls back under
    // kLowBytes (LRU by file mtime).
    static void pruneIconCache(const QString &dir)
    {
        constexpr qint64 kHighBytes = 200LL * 1024 * 1024;
        constexpr qint64 kLowBytes = 150LL * 1024 * 1024;
        const QFileInfoList files =
            QDir(dir).entryInfoList(QStringList() << QStringLiteral("*.png"),
                                    QDir::Files,
                                    QDir::Time | QDir::Reversed);   // oldest first
        qint64 total = 0;
        for (const QFileInfo &fi : files)
            total += fi.size();
        if (total <= kHighBytes)
            return;
        for (const QFileInfo &fi : files) {
            if (total <= kLowBytes)
                break;
            if (QFile::remove(fi.absoluteFilePath()))
                total -= fi.size();
        }
        mc_info("[Icons] pruned cover cache, now ~%lld MB", (long long)(total >> 20));
    }

    // Downscale to what the UI actually shows. Without this, full-resolution
    // Modrinth covers (~1 MB decoded each) land in both the in-memory cache
    // and the scene graph texture pool. Falls back to a 256px cap when QML
    // sends no sourceSize so stray large requests stay bounded.
    static QImage fitThumbnail(const QImage &img, const QSize &requested)
    {
        if (img.isNull()) return img;
        QSize target = requested;
        if (!target.isValid() || target.isEmpty()) {
            constexpr int kMaxDim = 256;
            if (img.width() <= kMaxDim && img.height() <= kMaxDim) return img;
            target = QSize(kMaxDim, kMaxDim);
        }
        return img.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }

    // CurseForge covers must never be cached (their CDN URLs carry time-
    // limited auth tokens, so a cached copy goes 404, and persisting CF media
    // to disk/our in-memory cache is against CurseForge's ToS). Only Modrinth
    // icons go through the disk + memory cache below.
    static bool isCurseForgeUrl(const QString &url)
    {
        static const QList<QString> cfHosts = {
            QStringLiteral("edge.forgecdn.net"),
            QStringLiteral("media.curseforge.com"),
            QStringLiteral("curseforge.com"),
        };
        QUrl u(url);
        const QString host = u.host().toLower();
        if (cfHosts.contains(host))
            return true;
        // Any subdomain of curseforge.com also counts.
        return host == QStringLiteral("curseforge.com") ||
               host.endsWith(QStringLiteral(".curseforge.com")) ||
               host.endsWith(QStringLiteral(".forgecdn.net"));
    }

    QQuickImageResponse *requestImageResponse(const QString &id, const QSize &requestedSize) override
    {
        QByteArray decoded = QByteArray::fromBase64(id.toUtf8());
        QString url = QString::fromUtf8(decoded);
        if (url.isEmpty())
            return new ModIconResponse(url);

        const bool cfCover = isCurseForgeUrl(url);

        if (!cfCover) {
            if (QImage *cached = m_memCache.object(url)) {
                ModIconResponse *r = new ModIconResponse(url);
                QTimer::singleShot(0, r, [r, cached]() { r->deliver(*cached); });
                return r;
            }

            // Disk-cache hit must NOT be decoded here: requestImageResponse
            // runs on the GUI thread, and the cache stores full-resolution
            // covers, so decoding + scaling one per list row froze the UI for
            // hundreds of ms whenever a mod/modpack list came on screen.
            const QString cachePath = cachePathFor(url);
            if (QFile::exists(cachePath)) {
                ModIconResponse *r = new ModIconResponse(url);
                loadCached(r, url, cachePath, requestedSize);
                return r;
            }
        }

        ModIconResponse *r = new ModIconResponse(url);
        startDownload(r, url, cfCover ? QString() : cachePathFor(url), requestedSize);
        return r;
    }

private:
    void startDownload(ModIconResponse *resp, const QString &url,
                       const QString &cachePath, const QSize &requested)
    {
        QPointer<ModIconResponse> guard(resp);
        const bool noCache = cachePath.isEmpty();
        m_pool.start([guard, url, cachePath, requested, noCache, this]() {
            QImage image = fetch(url);
            // Scale HERE, on the worker thread. Qt::SmoothTransformation on a
            // full-resolution cover costs tens of ms each; running it in the
            // queued reply below put ~20 of them back-to-back on the GUI thread
            // and logged as a 4.2s stall at 100% CPU whenever a mod list came
            // in. Persisting the thumbnail instead of the original also keeps
            // the on-disk cache small and cheap to decode later.
            QImage scaled = image.isNull() ? QImage() : fitThumbnail(image, requested);
            if (!noCache)
                saveCache(scaled, cachePath);
            if (guard.isNull()) return;
            QMetaObject::invokeMethod(guard.data(), [guard, url, scaled, this]() {
                if (guard.isNull()) return;
                if (!scaled.isNull() && scaled.sizeInBytes() > 0)
                    m_memCache.insert(url, new QImage(scaled),
                                      qMax(1, scaled.sizeInBytes() / 1024));
                guard->deliver(scaled);
            }, Qt::QueuedConnection);
        });
    }

    // Decode a cached cover off the GUI thread. The image response is already
    // asynchronous, so nothing here has to happen on the UI thread.
    void loadCached(ModIconResponse *resp, const QString &url,
                    const QString &cachePath, const QSize &requested)
    {
        QPointer<ModIconResponse> guard(resp);
        m_pool.start([guard, url, cachePath, requested, this]() {
            QImage img(cachePath);
            QImage scaled = img.isNull() ? QImage() : fitThumbnail(img, requested);
            if (guard.isNull()) return;
            QMetaObject::invokeMethod(guard.data(), [guard, url, cachePath, scaled, requested, this]() {
                if (guard.isNull()) return;
                if (scaled.isNull()) {
                    // Corrupt/partial cache entry: drop it and refetch.
                    QFile::remove(cachePath);
                    startDownload(guard.data(), url, cachePath, requested);
                    return;
                }
                if (scaled.sizeInBytes() > 0)
                    m_memCache.insert(url, new QImage(scaled),
                                      qMax(1, scaled.sizeInBytes() / 1024));
                guard->deliver(scaled);
            }, Qt::QueuedConnection);
        });
    }

    QString cachePathFor(const QString &url) const
    {
        QString cacheKey = QString::fromLatin1(
            QCryptographicHash::hash(url.toUtf8(), QCryptographicHash::Md5).toHex());
        return m_iconsDir + QLatin1String("/") + cacheKey + QLatin1String(".png");
    }

    static QImage tryFetch(const char *target)
    {
        HttpClient client;
        mc_http_init(&client);
        mc_http_set_timeout(&client, 8000);
        McHttpResponse *resp = mc_http_get(&client, target);
        QImage image;
        if (resp && resp->success && resp->data && resp->data_len > 0)
            image = QImage::fromData(reinterpret_cast<const uchar *>(resp->data), int(resp->data_len));
        mc_http_response_free(resp);
        return image;
    }

    static void saveCache(const QImage &image, const QString &cachePath)
    {
        if (image.isNull()) return;
        QFile out(cachePath);
        if (out.open(QIODevice::WriteOnly)) {
            image.save(&out, "PNG");
            out.close();
        }
    }

    static QImage fetch(const QString &url)
    {
        QByteArray urlBytes = url.toUtf8();
        char mirrored[1024];
        const char *direct = urlBytes.constData();
        const char *target = direct;
        if (mc_mod_translate_download_url(urlBytes.constData(), mirrored, sizeof(mirrored)) > 0)
            target = mirrored;

        QImage image = tryFetch(target);
        if (image.isNull() && target != direct)
            image = tryFetch(direct);
        return image;
    }

    QCache<QString, QImage> m_memCache;
    QString m_iconsDir;
    QThreadPool m_pool;
};

#ifdef Q_OS_WIN
#include <windows.h>
#include <tlhelp32.h>
#include <signal.h>
#include <dbghelp.h>
#include <psapi.h>


static wchar_t g_crashLogPath[MAX_PATH];

static LONG WINAPI crashHandler(EXCEPTION_POINTERS *exInfo) {
    HANDLE hFile = CreateFileW(g_crashLogPath, GENERIC_WRITE, 0, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return EXCEPTION_CONTINUE_SEARCH;
    DWORD written;
    char buf[4096];

    DWORD code = exInfo->ExceptionRecord->ExceptionCode;
    PVOID addr = exInfo->ExceptionRecord->ExceptionAddress;
    DWORD tid = GetCurrentThreadId();
    DWORD pid = GetCurrentProcessId();

#if defined(_M_ARM64)
    void *ip = (void *)exInfo->ContextRecord->Pc;
#elif defined(_WIN64)
    void *ip = (void *)exInfo->ContextRecord->Rip;
#else
    void *ip = (void *)exInfo->ContextRecord->Eip;
#endif

    int len = snprintf(buf, sizeof(buf),
        "=== CRASH at %s ===\n"
        "pid=%lu tid=%lu\n"
        "Exception code: 0x%08lX%s\n"
        "Exception address: %p\n"
        "IP: %p\n",
        QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss").toUtf8().constData(),
        (unsigned long)pid, (unsigned long)tid,
        (unsigned long)code,
        code == 0xC00000FD ? " (STACK OVERFLOW)" : "",
        addr,
        ip);
    WriteFile(hFile, buf, len, &written, NULL);

    void *frames[64];
    int nf = CaptureStackBackTrace(0, 64, frames, nullptr);

    // Symbolize via dbghelp loaded on demand (never hard-linked) so the crash
    // path itself cannot pull in extra dependencies. Symbol names are
    // best-effort; the module base + RVA below is always accurate.
    typedef BOOL(WINAPI *SymInitFn)(HANDLE, LPCSTR, BOOL);
    typedef BOOL(WINAPI *SymFromAddrFn)(HANDLE, DWORD64, PDWORD64, PSYMBOL_INFO);
    typedef BOOL(WINAPI *SymCleanupFn)(HANDLE);
    SymInitFn pSymInit = nullptr;
    SymFromAddrFn pSymFromAddr = nullptr;
    SymCleanupFn pSymCleanup = nullptr;
    HMODULE hDbg = LoadLibraryW(L"dbghelp.dll");
    if (hDbg) {
        pSymInit = (SymInitFn)GetProcAddress(hDbg, "SymInitialize");
        pSymFromAddr = (SymFromAddrFn)GetProcAddress(hDbg, "SymFromAddr");
        pSymCleanup = (SymCleanupFn)GetProcAddress(hDbg, "SymCleanup");
        if (pSymInit && !pSymInit(GetCurrentProcess(), nullptr, TRUE))
            pSymFromAddr = nullptr;
    }

    if (nf > 0) {
        len = snprintf(buf, sizeof(buf), "BT depth=%d\n", nf);
        WriteFile(hFile, buf, len, &written, NULL);
        for (int i = 0; i < nf; i++) {
            uintptr_t fp = (uintptr_t)frames[i];
            HMODULE hMod = nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               (LPCWSTR)fp, &hMod);
            uintptr_t base = (uintptr_t)hMod;
            wchar_t modName[MAX_PATH] = L"???";
            if (hMod)
                GetModuleBaseNameW(GetCurrentProcess(), hMod, modName, MAX_PATH);

            const char *symName = nullptr;
            char symRaw[sizeof(SYMBOL_INFO) + 512];
            PSYMBOL_INFO psi = (PSYMBOL_INFO)symRaw;
            if (pSymFromAddr) {
                memset(symRaw, 0, sizeof(symRaw));
                psi->SizeOfStruct = sizeof(SYMBOL_INFO);
                psi->MaxNameLen = 512;
                DWORD64 disp = 0;
                if (pSymFromAddr(GetCurrentProcess(), (DWORD64)fp, &disp, psi))
                    symName = psi->Name;
            }
            len = snprintf(buf, sizeof(buf), "BT%03d 0x%p  %-16ls +0x%08llX%s%s%s\n",
                           i, frames[i], modName,
                           (unsigned long long)(base ? (fp - base) : fp),
                           symName ? "  " : "", symName ? symName : "",
                           symName ? "()" : "");
            WriteFile(hFile, buf, len, &written, NULL);
        }
    }
    if (hDbg) {
        if (pSymCleanup) pSymCleanup(GetCurrentProcess());
        FreeLibrary(hDbg);
    }
    CloseHandle(hFile);
    return EXCEPTION_CONTINUE_SEARCH;
}

static void signalHandler(int sig) {
    const char *name = "Unknown";
    if (sig == SIGSEGV) name = "SIGSEGV (Segmentation Fault)";
    else if (sig == SIGABRT) name = "SIGABRT";
    else if (sig == SIGFPE) name = "SIGFPE";
    else if (sig == SIGILL) name = "SIGILL";

    char buf[256];
    int len = snprintf(buf, sizeof(buf), "\n=== SIGNAL %d: %s ===\n", sig, name);
    HANDLE hFile = CreateFileW(g_crashLogPath, GENERIC_WRITE, 0, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        DWORD written;
        WriteFile(hFile, buf, len, &written, NULL);
        CloseHandle(hFile);
    }
    _exit(1);
}

static void installCrashHandlers()
{
    QString crashLog = QCoreApplication::applicationDirPath() + "/crash.log";
    crashLog.toWCharArray(g_crashLogPath);
    g_crashLogPath[crashLog.size()] = L'\0';
    SetUnhandledExceptionFilter(crashHandler);
    signal(SIGSEGV, signalHandler);
    signal(SIGABRT, signalHandler);
    signal(SIGFPE, signalHandler);
    signal(SIGILL, signalHandler);
    // Backstop for hard terminates (uncaught exceptions, noexcept violations)
    // that never reach the SEH filter / signal handlers. This is what the
    // "crashed right after a download finished" reports produced: an empty
    // crash.log means the death bypassed both handlers.
    std::set_terminate([]() {
        HANDLE hFile = CreateFileW(g_crashLogPath, GENERIC_WRITE, 0, NULL,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
        if (hFile != INVALID_HANDLE_VALUE) {
            DWORD written;
            const char *buf = "=== std::terminate ===\n";
            WriteFile(hFile, buf, (DWORD)strlen(buf), &written, NULL);
            CloseHandle(hFile);
        }
        abort();
    });
    HANDLE hFile = CreateFileW(g_crashLogPath, GENERIC_WRITE, 0, NULL,
                               CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile != INVALID_HANDLE_VALUE) {
        const char *marker = "Launcher started, watching for crashes...\n";
        DWORD written;
        WriteFile(hFile, marker, (DWORD)strlen(marker), &written, NULL);
        CloseHandle(hFile);
    }
}
#endif

// Headless download repro (--test-dl): replicates ModpackWorker by running the
// download on a worker QThread and reporting progress via a queued signal.
class DlWorker : public QObject {
    Q_OBJECT
public:
    DlWorker(QString url, QString mirror, QString path, QString sha1, long size)
        : m_url(std::move(url)), m_mirror(std::move(mirror)), m_path(std::move(path)),
          m_sha1(std::move(sha1)), m_size(size) {}
public slots:
    void run() {
        QByteArray urlBa = m_url.toUtf8();
        QByteArray mirrorBa = m_mirror.toUtf8();
        const char *urls[2];
        int urlCount = 1;
        urls[0] = urlBa.constData();
        if (!mirrorBa.isEmpty()) {
            urls[0] = mirrorBa.constData();
            urls[1] = urlBa.constData();
            urlCount = 2;
        }
        QByteArray sha1Ba;
        const char *sha1c = nullptr;
        if (!m_sha1.isEmpty()) { sha1Ba = m_sha1.toUtf8(); sha1c = sha1Ba.constData(); }
        struct Ctx { qreal last = -1; DlWorker *self = nullptr; };
        Ctx ctx;
        ctx.self = this;
        auto cb = [](const char *, long long received, long long total, void *userdata) {
            auto *c = static_cast<Ctx *>(userdata);
            long long base = total > 0 ? total : (received > 0 ? received * 2 : 0);
            if (base <= 0) return;
            qreal p = qBound<qreal>(0.0, (qreal)received / (qreal)base, 1.0);
            if (c->last < 0 || p - c->last > 0.005) {
                c->last = p;
                if (c->self) c->self->notifyProgress(p);
            }
        };
        QByteArray pathBa = m_path.toUtf8();
        mc_info("[TESTDL] sources=%d path=%s", urlCount, pathBa.constData());
        int ok = mc_qt_download_multi_progress(urls, urlCount, pathBa.constData(),
                                               sha1c, m_size, 120000, cb, &ctx);
        mc_info("[TESTDL] result=%d", ok);
        emit finished(ok != 0);
    }
    void notifyProgress(qreal p) { emit progress(p); }
signals:
    void progress(qreal p);
    void finished(bool ok);
private:
    QString m_url, m_mirror, m_path, m_sha1;
    long m_size;
};

// ─── UI stall instrumentation ─────────────────────────────────────────────
// A blocked GUI event loop leaves no trace on its own: the watchdog only knows
// *that* the loop stalled, never what it was doing. Two cheap probes close that
// gap so the next "the UI froze" report answers itself from launcher.log:
//
//  * InstrumentedApplication::notify() times every event dispatched on the GUI
//    thread and logs the receiver/event type of anything over kSlowEventMs.
//    That names the exact call that blocked, e.g. "[SlowEvent] 9247ms
//    receiver=QQuickWindow type=2" tells us whether the stall was rendering,
//    input handling or a QML/JS callback.
//  * The watchdog samples process CPU time across the stall, separating "the
//    GUI thread is computing" (CPU ~= wall time) from "it is stuck on a lock,
//    socket or disk" (CPU ~= 0).
static constexpr qint64 kSlowEventMs = 150;

// Live view of the event the GUI thread is dispatching right now, plus a tick
// stamped by a GUI-side timer. The stall watchdog runs on its own thread, so
// when the event loop freezes it can still read these and report what the GUI
// thread was in the middle of - a GUI-side QTimer cannot, because it stops
// firing precisely when the loop blocks, which is when the evidence matters.
static std::atomic<const char *> g_guiEventClass{nullptr};
static std::atomic<int> g_guiEventType{-1};
static std::atomic<qint64> g_guiEventStartMs{0};
static std::atomic<qint64> g_guiTickMs{0};
static std::atomic<bool> g_stallWatcherRun{true};
// Opened once on the GUI thread so the watchdog thread can sample that
// thread's CPU time with GetThreadTimes. void* keeps this declaration usable
// on non-Windows builds.
static void *g_guiThreadHandle = nullptr;

// CPU time in ms. clock() is not reliable for this on Windows, and the whole
// point of the sample is to tell "the GUI thread is computing" (its own CPU
// climbs) from "it is stuck waiting" (only other threads burn CPU).
static qint64 processCpuMs()
{
#ifdef Q_OS_WIN
    FILETIME c, e, k, u;
    if (!GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u)) return -1;
    ULARGE_INTEGER kr, ur;
    kr.LowPart = k.dwLowDateTime; kr.HighPart = k.dwHighDateTime;
    ur.LowPart = u.dwLowDateTime; ur.HighPart = u.dwHighDateTime;
    return qint64((kr.QuadPart + ur.QuadPart) / 10000);
#else
    return qint64(double(clock()) / CLOCKS_PER_SEC * 1000.0);
#endif
}

static qint64 threadCpuMs(void *handle)
{
#ifdef Q_OS_WIN
    HANDLE h = static_cast<HANDLE>(handle);
    if (!h) return -1;
    FILETIME c, e, k, u;
    if (!GetThreadTimes(h, &c, &e, &k, &u)) return -1;
    ULARGE_INTEGER kr, ur;
    kr.LowPart = k.dwLowDateTime; kr.HighPart = k.dwHighDateTime;
    ur.LowPart = u.dwLowDateTime; ur.HighPart = u.dwHighDateTime;
    return qint64((kr.QuadPart + ur.QuadPart) / 10000);
#else
    (void)handle;
    return -1;
#endif
}

#ifdef Q_OS_WIN
// Module ranges, resolved once at startup: the capture below runs with another
// thread suspended and must not call anything that can take the loader lock.
static void buildStackModuleTable()
{
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32,
                                           GetCurrentProcessId());
    if (snap == INVALID_HANDLE_VALUE) return;
    MODULEENTRY32W me;
    me.dwSize = sizeof(me);
    if (Module32FirstW(snap, &me)) {
        do {
            if (g_stackModuleCount >= 512) break;
            StackModule &m = g_stackModules[g_stackModuleCount];
            m.lo = reinterpret_cast<uintptr_t>(me.modBaseAddr);
            m.hi = m.lo + me.modBaseSize;
            char *dst = g_stackModuleNames[g_stackModuleCount];
            int i = 0;
            for (; me.szModule[i] && i < 63; i++)
                dst[i] = char(me.szModule[i]);   // module names are ASCII
            dst[i] = '\0';
            m.name = dst;
            g_stackModuleCount++;
        } while (Module32NextW(snap, &me));
    }
    CloseHandle(snap);
    mc_info("[Diag] stack module table: %d modules", g_stackModuleCount);
}

static const char *moduleFor(uintptr_t addr, uintptr_t *offsetOut)
{
    for (int i = 0; i < g_stackModuleCount; i++) {
        if (addr >= g_stackModules[i].lo && addr < g_stackModules[i].hi) {
            *offsetOut = addr - g_stackModules[i].lo;
            return g_stackModules[i].name;
        }
    }
    *offsetOut = addr;
    return nullptr;   // not a code address in any module
}
#endif

// Capture the GUI thread's call stack while it is frozen. Once per stall: the
// target is suspended for the duration, so keep it short and never allocate
// while it is down.
static void captureGuiStack(char *buf, int bufSize)
{
    buf[0] = '\0';
#ifdef Q_OS_WIN
    if (g_stackCaptured.exchange(true))
        return;                       // one attempt per stall, success or not
    HANDLE h = static_cast<HANDLE>(g_guiThreadHandle);
    if (!h) {
        snprintf(buf, bufSize, "(no gui thread handle)");
        return;                       // keep the flag set: retrying won't help
    }

    static uintptr_t frames[48];      // preallocated: no malloc while suspended
    int n = 0;

    if (SuspendThread(h) == (DWORD)-1) {
        snprintf(buf, bufSize, "(suspend failed %lu)", (unsigned long)GetLastError());
        return;
    }

    CONTEXT ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.ContextFlags = CONTEXT_FULL;
    const BOOL gotCtx = GetThreadContext(h, &ctx);
    if (gotCtx) {
#if defined(_M_ARM64)
        const uintptr_t pc = static_cast<uintptr_t>(ctx.Pc);
        const uintptr_t sp = static_cast<uintptr_t>(ctx.Sp);
#elif defined(_WIN64)
        const uintptr_t pc = static_cast<uintptr_t>(ctx.Rip);
        const uintptr_t sp = static_cast<uintptr_t>(ctx.Rsp);
#else
        const uintptr_t pc = static_cast<uintptr_t>(ctx.Eip);
        const uintptr_t sp = static_cast<uintptr_t>(ctx.Esp);
#endif
        frames[n++] = pc;
        // Sweep the live stack for code addresses belonging to a loaded module.
        // Proper x64 unwinding needs .pdata plus loader-lock-sensitive calls,
        // neither of which is safe while holding another thread suspended.
        for (uintptr_t a = sp & ~uintptr_t(7); a < sp + 8192 && n < 48; a += 8) {
            uintptr_t v = 0;
            SIZE_T got = 0;
            if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(a),
                                   &v, sizeof(v), &got) || got != sizeof(v))
                continue;
            uintptr_t off = 0;
            if (moduleFor(v, &off))
                frames[n++] = v;
        }
    }
    const DWORD resumeErr = gotCtx ? 0 : GetLastError();
    ResumeThread(h);                  // target runs again before we format

    if (!gotCtx) {
        snprintf(buf, bufSize, "(GetThreadContext failed %lu)", (unsigned long)resumeErr);
        return;
    }
    int len = 0;
    for (int i = 0; i < n && len < bufSize - 96; i++) {
        uintptr_t off = 0;
        const char *mod = moduleFor(frames[i], &off);
        if (!mod) mod = "?";
        const int wrote = snprintf(buf + len, bufSize - len, "%s+0x%lx ", mod,
                                   (unsigned long)off);
        if (wrote <= 0) break;
        len += wrote;
    }
    if (n == 0)
        snprintf(buf, bufSize, "(no frames resolved)");

    // Then the other threads: the GUI stack only proves the GUI is waiting on
    // something, not what that something is doing. One suspend per thread, kept
    // short, same no-allocation rule as above.
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (snap == INVALID_HANDLE_VALUE)
        return;
    const DWORD selfTid = GetCurrentThreadId();
    const DWORD guiTid =
        g_guiThreadHandle ? GetThreadId(static_cast<HANDLE>(g_guiThreadHandle)) : 0;
    THREADENTRY32 te;
    te.dwSize = sizeof(te);
    int printed = 0;
    int off = strlen(buf);
    if (Thread32First(snap, &te)) {
        do {
            if (te.th32OwnerProcessID != GetCurrentProcessId()) continue;
            if (te.th32ThreadID == selfTid || te.th32ThreadID == guiTid) continue;
            if (printed >= 10 || off > bufSize - 160) break;
            HANDLE th = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT |
                                       THREAD_QUERY_INFORMATION,
                                   FALSE, te.th32ThreadID);
            if (!th) continue;
            if (SuspendThread(th) == (DWORD)-1) { CloseHandle(th); continue; }
            CONTEXT tctx;
            memset(&tctx, 0, sizeof(tctx));
            tctx.ContextFlags = CONTEXT_FULL;
            const BOOL okCtx = GetThreadContext(th, &tctx);
            if (okCtx) {
#if defined(_M_ARM64)
                const uintptr_t tpc = static_cast<uintptr_t>(tctx.Pc);
                const uintptr_t tsp = static_cast<uintptr_t>(tctx.Sp);
#elif defined(_WIN64)
                const uintptr_t tpc = static_cast<uintptr_t>(tctx.Rip);
                const uintptr_t tsp = static_cast<uintptr_t>(tctx.Rsp);
#else
                const uintptr_t tpc = static_cast<uintptr_t>(tctx.Eip);
                const uintptr_t tsp = static_cast<uintptr_t>(tctx.Esp);
#endif
                uintptr_t addrs[6];
                int an = 0;
                addrs[an++] = tpc;
                for (uintptr_t a = tsp & ~uintptr_t(7); a < tsp + 4096 && an < 6; a += 8) {
                    uintptr_t v = 0;
                    SIZE_T got = 0;
                    if (!ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const void *>(a),
                                           &v, sizeof(v), &got) || got != sizeof(v))
                        continue;
                    uintptr_t o = 0;
                    if (moduleFor(v, &o)) addrs[an++] = v;
                }
                int w = snprintf(buf + off, bufSize - off, "%s tid=%lu:", printed ? " | " : "",
                                 (unsigned long)te.th32ThreadID);
                if (w > 0) off += w;
                for (int i = 0; i < an && off < bufSize - 64; i++) {
                    uintptr_t o = 0;
                    const char *m = moduleFor(addrs[i], &o);
                    if (!m) m = "?";
                    w = snprintf(buf + off, bufSize - off, " %s+0x%lx", m, (unsigned long)o);
                    if (w <= 0) break;
                    off += w;
                }
                printed++;
            }
            ResumeThread(th);
            CloseHandle(th);
        } while (Thread32Next(snap, &te));
    }
    CloseHandle(snap);
#else
    snprintf(buf, bufSize, "(n/a)");
#endif
}

class InstrumentedApplication : public QApplication
{
public:
    using QApplication::QApplication;

    bool notify(QObject *receiver, QEvent *event) override
    {
        // Pointer + int only: no allocation, safe on the per-event hot path.
        const char *cls = receiver ? receiver->metaObject()->className() : "(null)";
        const int type = int(event->type());
        // Read the object name BEFORE dispatch. It tells two QThread receivers
        // apart (modMirrorWarmup vs manifestFetch vs the download pools), and a
        // DeferredDelete removes the receiver during dispatch, so asking
        // afterwards would be a use-after-free.
        const QByteArray objName =
            receiver ? receiver->objectName().toLatin1() : QByteArray();

        // Only the GUI thread's dispatch is interesting here: worker event
        // loops route through this same override, and publishing those would
        // point the watchdog at a thread that is not the one that stalled.
        const bool onGui =
            receiver && QThread::currentThread() == QCoreApplication::instance()->thread();
        const char *prevCls = nullptr;
        int prevType = -1;
        qint64 prevStart = 0;
        if (onGui) {
            g_lastNotifyEnterMs.store(QDateTime::currentMSecsSinceEpoch(),
                                      std::memory_order_relaxed);
            // Save/restore: this can nest, and clearing on the way out would
            // make the outer event look idle to the watchdog.
            prevCls = g_guiEventClass.exchange(cls, std::memory_order_relaxed);
            prevType = g_guiEventType.exchange(type, std::memory_order_relaxed);
            prevStart = g_guiEventStartMs.exchange(QDateTime::currentMSecsSinceEpoch(),
                                                   std::memory_order_relaxed);
        }

        QElapsedTimer timer;
        timer.start();
        const bool ok = QApplication::notify(receiver, event);
        const qint64 ms = timer.elapsed();

        if (onGui) {
            g_guiEventClass.store(prevCls, std::memory_order_relaxed);
            g_guiEventType.store(prevType, std::memory_order_relaxed);
            g_guiEventStartMs.store(prevStart, std::memory_order_relaxed);
            g_lastNotifyExitMs.store(QDateTime::currentMSecsSinceEpoch(),
                                     std::memory_order_relaxed);
        }

        if (ms >= kSlowEventMs)
            mc_info("[SlowEvent] %lldms thread=%p receiver=%s%s%s type=%d", (long long)ms,
                    QThread::currentThreadId(), cls,
                    objName.isEmpty() ? "" : " name=", objName.constData(), type);
        return ok;
    }
};

// Resolve the persistent launcher data directory.
// In AppImage mode BEACON_LAUNCHER_DIR is set by the GTK launcher (beacon_gtk.c)
// to the directory containing the .AppImage file; data lives in <that>/beacon/.
// Outside AppImage:
//   Windows: if the exe is inside a "beacon" subdir, store data in the sibling
//             "game" directory (parent/game/) so user data survives launcher updates.
//   Linux:   use the XDG user data directory (~/.local/share/beacon-launcher).
static QString resolveLauncherDir()
{
    const char *env = getenv("BEACON_LAUNCHER_DIR");
    if (env && env[0]) {
        QString dir = QString::fromUtf8(env) + "/beacon";
        QDir().mkpath(dir);
        mc_info("[Dir] env BEACON_LAUNCHER_DIR=%s -> %s", env, qPrintable(dir));
        return dir;
    }
#ifdef Q_OS_WIN
    // On Windows, persistent data goes to parent/game/ so it survives launcher
    // updates (beacon/ gets replaced, game/ is preserved).
    QString gameDir = QDir(QCoreApplication::applicationDirPath()).path()
                      + QLatin1String("/../game");
    // A standard user cannot create files under Program Files (or any other
    // read-only location). Probe for write access and fall back to the
    // per-user application data directory when the install dir is read-only.
    if (QDir().mkpath(gameDir)) {
        const QString probePath = gameDir + QLatin1String("/.write_probe");
        QFile probe(probePath);
        if (probe.open(QIODevice::WriteOnly)) {
            probe.close();
            probe.remove();
            return QDir(gameDir).canonicalPath();
        }
        mc_info("[Dir] %s is not writable, falling back to per-user data dir",
                qPrintable(gameDir));
    } else {
        mc_info("[Dir] cannot create %s, falling back to per-user data dir",
                qPrintable(gameDir));
    }
    QString userDir = qEnvironmentVariable("LOCALAPPDATA");
    userDir = userDir.isEmpty()
                  ? QDir::homePath() + QLatin1String("/AppData/Local/Beacon")
                  : userDir + QLatin1String("/Beacon");
    QDir().mkpath(userDir);
    return userDir;
#elif defined(Q_OS_LINUX)
    QString xdg = QDir::homePath() + QLatin1String("/.local/share/beacon-launcher");
    QDir().mkpath(xdg);
    return xdg;
#elif defined(Q_OS_MAC)
    // macOS: use XDG-compatible Application Support dir per Apple HIG.
    QString xdg = QDir::homePath() + QLatin1String(
        "/Library/Application Support/beacon-launcher");
    QDir().mkpath(xdg);
    return xdg;
#else
    return QCoreApplication::applicationDirPath();
#endif
}

int main(int argc, char *argv[])
{
#ifdef Q_OS_WIN
    bool debugMode = false;
    int downloadJavaVersion = 0;
    QString downloadVersionId;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--debug") == 0) { debugMode = true; }
        if (strcmp(argv[i], "--download-java") == 0 && i + 1 < argc) {
            downloadJavaVersion = atoi(argv[i + 1]);
            i++;
        }
        if (strcmp(argv[i], "--download-version") == 0 && i + 1 < argc) {
            downloadVersionId = QString::fromUtf8(argv[i + 1]);
            i++;
        }
    }
    if (downloadJavaVersion > 0) {
        QCoreApplication app(argc, argv);
        app.setApplicationName("Beacon");
        app.setApplicationVersion("1.0.4");
        (void)QLocale::system(); // init system locale before worker threads start

        // Log to file for capture
        mc_log_set_file((QCoreApplication::applicationDirPath() + "/java-test.log").toUtf8().constData());

        QString mcDir = resolveLauncherDir() + "/.minecraft";
        KernelBridge::initialize("zh", mcDir);
        mc_log_set_level(MC_LOG_DEBUG); // override after KernelBridge::initialize resets it
        auto *dl = KernelBridge::instance()->downloadManager();

        QString javaDir = QDir(QCoreApplication::applicationDirPath())
            .filePath(QStringLiteral(".java-test-%1").arg(downloadJavaVersion));

        QObject::connect(dl, &DownloadManager::allCompleted, [&](bool ok) {
            mc_info("[TEST] Java %d download %s", downloadJavaVersion, ok ? "SUCCEEDED" : "FAILED");
            QCoreApplication::quit();
        });
        QObject::connect(dl, &DownloadManager::errorOccurred, [&](const QString &msg) {
            mc_info("[TEST] Error: %s", msg.toUtf8().constData());
        });
        QObject::connect(dl, &DownloadManager::progressChanged, [&](qreal p, const QString &task) {
            if (!task.isEmpty())
                mc_info("[TEST] %.0f%% - %s", p * 100.0, task.toUtf8().constData());
        });

        mc_info("[TEST] Starting Java %d download to %s", downloadJavaVersion, javaDir.toUtf8().constData());
        QTimer::singleShot(100, [dl, downloadJavaVersion, javaDir]() {
            dl->downloadJava(downloadJavaVersion, javaDir);
        });

        app.exec();

        // Close log file and dump to stdout for parent capture
        mc_log_set_file(nullptr);
        QFile dumpFile(QCoreApplication::applicationDirPath() + "/java-test.log");
        if (dumpFile.open(QIODevice::ReadOnly)) {
            QByteArray data = dumpFile.readAll();
            printf("%s", data.constData());
            fflush(stdout);
            dumpFile.close();
        }

        QDir(javaDir).removeRecursively();
        KernelBridge::shutdown();
        return 0;
    }
    if (!downloadVersionId.isEmpty()) {
        QCoreApplication app(argc, argv);
        app.setApplicationName("Beacon");
        app.setApplicationVersion("1.0.4");
        (void)QLocale::system(); // init system locale before worker threads start

        // Log to file for capture
        mc_log_set_file((QCoreApplication::applicationDirPath() + "/version-test.log").toUtf8().constData());

        QString mcDir = resolveLauncherDir() + "/.minecraft";
        KernelBridge::initialize("zh", mcDir);
        mc_log_set_level(MC_LOG_DEBUG); // override after KernelBridge::initialize resets it
        auto *dl = KernelBridge::instance()->downloadManager();

        QObject::connect(dl, &DownloadManager::allCompleted, [&](bool ok) {
            mc_info("[TEST] Version %s download %s",
                    downloadVersionId.toUtf8().constData(), ok ? "SUCCEEDED" : "FAILED");
            QCoreApplication::quit();
        });
        QObject::connect(dl, &DownloadManager::errorOccurred, [&](const QString &msg) {
            mc_info("[TEST] Error: %s", msg.toUtf8().constData());
        });
        QObject::connect(dl, &DownloadManager::progressChanged, [&](qreal p, const QString &task) {
            if (!task.isEmpty())
                mc_info("[TEST] %.0f%% - %s", p * 100.0, task.toUtf8().constData());
        });

        mc_info("[TEST] Starting version %s download to %s",
                downloadVersionId.toUtf8().constData(), mcDir.toUtf8().constData());
        QTimer::singleShot(100, [dl, downloadVersionId, mcDir]() {
            dl->startDownload(downloadVersionId, mcDir);
        });

        app.exec();

        // Close log file and dump to stdout for parent capture
        mc_log_set_file(nullptr);
        QFile dumpFile(QCoreApplication::applicationDirPath() + "/version-test.log");
        if (dumpFile.open(QIODevice::ReadOnly)) {
            QByteArray data = dumpFile.readAll();
            printf("%s", data.constData());
            fflush(stdout);
            dumpFile.close();
        }

        KernelBridge::shutdown();
        return 0;
    }
    bool testMod = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--test-mod") == 0) { testMod = true; }
    }
    if (testMod) {
        QCoreApplication app(argc, argv);
        app.setApplicationName("Beacon");
        app.setApplicationVersion("1.0.4");
        (void)QLocale::system(); // init system locale before worker threads start

        mc_log_set_file((QCoreApplication::applicationDirPath() + "/mod-test.log").toUtf8().constData());

        QString mcDir = resolveLauncherDir() + "/.minecraft";
        KernelBridge::initialize("zh", mcDir);
        mc_log_set_level(MC_LOG_DEBUG);
        auto *mm = KernelBridge::instance()->modManager();

        QString rootDir = QCoreApplication::applicationDirPath() + "/.modtest";

        auto quit = [&]() {
            QTimer::singleShot(0, &app, &QCoreApplication::quit);
        };

        QObject::connect(mm, &ModManager::errorOccurred, [&](const QString &msg) {
            mc_info("[MODTEST] Error: %s", msg.toUtf8().constData());
        });

        QObject::connect(mm, &ModManager::searchCompleted, [&](const QVariantList &results) {
            mc_info("[MODTEST] Search returned %d results", results.size());
            for (const QVariant &r : results) {
                QVariantMap m = r.toMap();
mc_info("[MODTEST]   - %s (%s) downloads=%s",
        m.value("name").toString().toUtf8().constData(),
        m.value("id").toString().toUtf8().constData(),
        m.value("downloadCount").toString().toUtf8().constData());
            }
            if (!results.isEmpty()) {
                mm->getProject(results.first().toMap().value("id").toString());
            } else {
                quit();
            }
        });

        QObject::connect(mm, &ModManager::projectLoaded, [&](const QVariantMap &project) {
            mc_info("[MODTEST] Project loaded: %s (%s)",
                    project.value("name").toString().toUtf8().constData(),
                    project.value("id").toString().toUtf8().constData());
            mm->getVersions(project.value("id").toString());
        });

        QObject::connect(mm, &ModManager::versionsLoaded, [&](const QVariantList &versions) {
            mc_info("[MODTEST] Versions returned %d", versions.size());
            int installed = 0;
            for (const QVariant &v : versions) {
                if (installed >= 3) break;
                QVariantMap vm = v.toMap();
                if (vm.value("fileName").toString().endsWith(".jar")) {
                    mc_info("[MODTEST] Enqueue %s", vm.value("fileName").toString().toUtf8().constData());
                    mm->installMod(vm, rootDir);
                    installed++;
                }
            }
            if (installed == 0) { quit(); return; }
            mc_info("[MODTEST] Enqueued %d mods", installed);
        });

        QObject::connect(mm, &ModManager::tasksChanged, [&]() {
            static QString lastLog;
            const auto tasks = mm->tasks();
            QString line;
            for (const QVariant &t : tasks) {
                QVariantMap m = t.toMap();
                line += QString("%1:%2(%3%%) ")
                        .arg(m.value("fileName").toString())
                        .arg(m.value("status").toString())
                        .arg(qRound(m.value("progress").toDouble() * 100));
            }
            if (line != lastLog) {
                mc_info("[MODTEST] tasks: %s", line.toUtf8().constData());
                lastLog = line;
            }
        });

        int completed = 0;
        QObject::connect(mm, &ModManager::installCompleted, [&](bool ok, const QString &path) {
            completed++;
            mc_info("[MODTEST] Install #%d %s -> %s", completed, ok ? "SUCCEEDED" : "FAILED",
                    path.toUtf8().constData());
            if (completed < 3) return;
            auto mods = mm->listInstalledMods(rootDir);
            mc_info("[MODTEST] Installed mods in dir: %d", mods.size());
            for (const QVariant &m : mods) {
                QVariantMap vm = m.toMap();
                mc_info("[MODTEST]   - %s (%s bytes)",
                        vm.value("fileName").toString().toUtf8().constData(),
                        vm.value("size").toString().toUtf8().constData());
            }
            for (const QVariant &m : mods) {
                QString fn = m.toMap().value("fileName").toString();
                bool removed = mm->removeMod(rootDir, fn);
                mc_info("[MODTEST] removeMod(%s) = %s", fn.toUtf8().constData(), removed ? "true" : "false");
            }
            mods = mm->listInstalledMods(rootDir);
            mc_info("[MODTEST] After removal, mods left: %d", mods.size());
            QDir(rootDir).removeRecursively();
            quit();
        });

        mc_info("[MODTEST] Starting search for 'sodium'");
        QTimer::singleShot(100, [mm]() {
            mm->search(QStringLiteral("sodium"), QStringLiteral("relevance"), 3);
        });

        app.exec();

        mc_log_set_file(nullptr);
        QFile dumpFile(QCoreApplication::applicationDirPath() + "/mod-test.log");
        if (dumpFile.open(QIODevice::ReadOnly)) {
            QByteArray data = dumpFile.readAll();
            printf("%s", data.constData());
            fflush(stdout);
            dumpFile.close();
        }

KernelBridge::shutdown();
        return 0;
    }
    // ── Headless download test: --test-dl <url> <out> [--dl-sha1 <hex>] [--dl-size <bytes>] [--dl-mirror <url>]
    QString testDlUrl, testDlPath, testDlSha1, testDlMirror;
    long testDlSize = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--test-dl") == 0 && i + 2 < argc) {
            testDlUrl = QString::fromUtf8(argv[i + 1]);
            testDlPath = QString::fromUtf8(argv[i + 2]);
            i += 2;
        } else if (strcmp(argv[i], "--dl-sha1") == 0 && i + 1 < argc) {
            testDlSha1 = QString::fromUtf8(argv[i + 1]);
            i++;
        } else if (strcmp(argv[i], "--dl-size") == 0 && i + 1 < argc) {
            testDlSize = atol(argv[i + 1]);
            i++;
        } else if (strcmp(argv[i], "--dl-mirror") == 0 && i + 1 < argc) {
            testDlMirror = QString::fromUtf8(argv[i + 1]);
            i++;
        }
    }
    if (!testDlUrl.isEmpty()) {
        QCoreApplication app(argc, argv);
        app.setApplicationName("Beacon");
        app.setApplicationVersion("1.0.4");
        (void)QLocale::system();

        mc_log_set_file((QCoreApplication::applicationDirPath() + "/dl-test.log").toUtf8().constData());

        QString mcDir = resolveLauncherDir() + "/.minecraft";
        KernelBridge::initialize("zh", mcDir);
        mc_log_set_level(MC_LOG_DEBUG);

        QByteArray mirrorBa;
        {
            QByteArray urlBa = testDlUrl.toUtf8();
            char translated[2048] = "";
            if (!testDlMirror.isEmpty()) {
                mirrorBa = testDlMirror.toUtf8();
            } else if (mc_mod_translate_download_url(urlBa.constData(), translated, sizeof(translated))) {
                mirrorBa = QByteArray(translated);
            }
        }

        auto *worker = new DlWorker(testDlUrl, QString::fromUtf8(mirrorBa), testDlPath, testDlSha1, testDlSize);
        auto *thread = new QThread;
        worker->moveToThread(thread);
        QObject::connect(thread, &QThread::started, worker, &DlWorker::run, Qt::DirectConnection);
        QObject::connect(worker, &DlWorker::progress, [](qreal p) {
            mc_info("[TESTDL] %d%%", qRound(p * 100));
        });
        bool finishedFlag = false;
        QObject::connect(worker, &DlWorker::finished, [&]() {
            finishedFlag = true;
            QCoreApplication::quit();
        });
        thread->start();
        app.exec();
        thread->quit();
        thread->wait(8000);
        delete worker;
        delete thread;
        mc_info("[TESTDL] final finishedFlag=%d", (int)finishedFlag);
        mc_log_set_file(nullptr);
        QFile dumpFile(QCoreApplication::applicationDirPath() + "/dl-test.log");
        if (dumpFile.open(QIODevice::ReadOnly)) {
            QByteArray data = dumpFile.readAll();
            printf("%s", data.constData());
            fflush(stdout);
            dumpFile.close();
        }
        KernelBridge::shutdown();
        return 0;
    }
    // ── Headless install repro: --test-install <url> <out> <rootdir> [--dl-sha1 <hex>] [--dl-size <bytes>]
    // Replicates ModpackManager::doInstallProject (mrpack downloadFile -> installPack)
    // on the real ModpackWorker thread so a crash in that transition can be
    // reproduced under a debugger without driving the GUI. When the local file
    // at <out> already matches --dl-sha1 the download is skipped instantly and
    // the install step is reached within a second.
    QString testInstallUrl, testInstallOut, testInstallRoot, testInstallSha1;
    long testInstallSize = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--test-install") == 0 && i + 3 < argc) {
            testInstallUrl = QString::fromUtf8(argv[i + 1]);
            testInstallOut = QString::fromUtf8(argv[i + 2]);
            testInstallRoot = QString::fromUtf8(argv[i + 3]);
            i += 3;
        } else if (strcmp(argv[i], "--dl-sha1") == 0 && i + 1 < argc) {
            testInstallSha1 = QString::fromUtf8(argv[i + 1]);
            i++;
        } else if (strcmp(argv[i], "--dl-size") == 0 && i + 1 < argc) {
            testInstallSize = atol(argv[i + 1]);
            i++;
        }
    }
    if (!testInstallUrl.isEmpty()) {
        QCoreApplication app(argc, argv);
        app.setApplicationName("Beacon");
        app.setApplicationVersion("1.0.4");
        (void)QLocale::system();

        mc_log_set_file((QCoreApplication::applicationDirPath() + "/install-test.log").toUtf8().constData());
#ifdef Q_OS_WIN
        installCrashHandlers();
#endif
        QString mcDir = resolveLauncherDir() + "/.minecraft";
        KernelBridge::initialize("zh", mcDir);
        mc_log_set_level(MC_LOG_DEBUG);
        mc_info("[TESTINST] url=%s out=%s root=%s", testInstallUrl.toUtf8().constData(),
                testInstallOut.toUtf8().constData(), testInstallRoot.toUtf8().constData());

        bool done = false;
        ModpackManager *pm = KernelBridge::instance()->modpackManager();
        QObject::connect(pm, &ModpackManager::installCompleted, [&done](const QString &id) {
            mc_info("[TESTINST] installCompleted: %s", id.toUtf8().constData());
            done = true;
            QCoreApplication::quit();
        });
        QObject::connect(pm, &ModpackManager::errorOccurred, [&done](const QString &msg) {
            mc_error("[TESTINST] errorOccurred: %s", msg.toUtf8().constData());
            done = true;
            QCoreApplication::quit();
        });
        // A clean install reaches the long Minecraft-base download phase; stop
        // before that so a successful repro run exits fast instead of burning
        // minutes. A crash (if any) happens long before this fires.
        QTimer::singleShot(30000, []() {
            mc_info("[TESTINST] 30s timeout, quitting (no crash in the download->install window)");
            QCoreApplication::quit();
        });

        QVariantMap file;
        file["fileName"] = QFileInfo(testInstallOut).fileName();
        file["downloadUrl"] = testInstallUrl;
        file["sha1"] = testInstallSha1;
        file["size"] = (qlonglong)testInstallSize;
        file["iconUrl"] = "";
        pm->installFromProject(file, testInstallRoot);

        app.exec();
        mc_info("[TESTINST] final done=%d", (int)done);
        mc_log_set_file(nullptr);
        QFile dumpFile(QCoreApplication::applicationDirPath() + "/install-test.log");
        if (dumpFile.open(QIODevice::ReadOnly)) {
            QByteArray data = dumpFile.readAll();
            printf("%s", data.constData());
            fflush(stdout);
            dumpFile.close();
        }
        KernelBridge::shutdown();
        return 0;
    }
    // ── Headless batch test: --test-batch <url> <outdir> <count> [--batch] [--tb-size <bytes>]
    // Exercises the two install download paths: mc_qt_download_batch_ex (ModpackManager,
    // QThread::create worker pool) and mc_qt_download_batch (InstallManager engine).
    QString testBatchUrl, testBatchOutDir;
    int testBatchCount = 0;
    bool testBatchUseEngine = false;
    long testBatchSize = 0;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--test-batch") == 0 && i + 3 < argc) {
            testBatchUrl = QString::fromUtf8(argv[i + 1]);
            testBatchOutDir = QString::fromUtf8(argv[i + 2]);
            testBatchCount = atoi(argv[i + 3]);
            i += 3;
        } else if (strcmp(argv[i], "--batch") == 0) {
            testBatchUseEngine = true;
        } else if (strcmp(argv[i], "--tb-size") == 0 && i + 1 < argc) {
            testBatchSize = atol(argv[i + 1]);
            i++;
        }
    }
    if (!testBatchUrl.isEmpty() && testBatchCount > 0) {
        QCoreApplication app(argc, argv);
        app.setApplicationName("Beacon");
        app.setApplicationVersion("1.0.4");
        (void)QLocale::system();

        mc_log_set_file((QCoreApplication::applicationDirPath() + "/dl-test.log").toUtf8().constData());

        QString mcDir = resolveLauncherDir() + "/.minecraft";
        KernelBridge::initialize("zh", mcDir);
        mc_log_set_level(MC_LOG_DEBUG);

        QDir outDir(testBatchOutDir);
        if (!outDir.exists()) outDir.mkpath(".");

        QVector<long> sizes;
        QVector<QByteArray> pathBas;
        int n = qMin(testBatchCount, 256);
        for (int i = 0; i < n; i++) {
            QString p = QString("%1/%2.bin").arg(testBatchOutDir).arg(i + 1, 5, 10, QLatin1Char('0'));
            pathBas.append(p.toUtf8());
            sizes.append(testBatchSize);
        }
        QVector<const char *> paths;
        for (auto &b : pathBas) paths.append(b.constData());

        auto *bw = new QObject;
        auto *thread = new QThread;
        bw->moveToThread(thread);
        int resultFlag = -1;
        QObject::connect(thread, &QThread::started, bw, [=, &resultFlag, &paths]() {
            QByteArray urlBa = testBatchUrl.toUtf8();
            const char *srcs[1] = { urlBa.constData() };
            int results[256];
            int ok = 0;
            if (testBatchUseEngine) {
                QVector<const char *> urls, sha1s;
                for (int i = 0; i < n; i++) { urls.append(srcs[0]); sha1s.append(nullptr); }
                ok = mc_qt_download_batch(urls.data(), paths.data(), sha1s.data(),
                                          sizes.constData(), n, 120000, results,
                                          nullptr, nullptr);
                mc_info("[TESTB] engine ok=%d/%d", ok, n);
            } else {
                QVector<const char *> itemUrls;
                for (int i = 0; i < n; i++) itemUrls.append(srcs[0]);
                QVector<McQtBatchItem> items;
                for (int i = 0; i < n; i++) {
                    McQtBatchItem it;
                    it.urls = itemUrls.constData() + i;
                    it.url_count = 1;
                    it.path = paths[i];
                    it.sha1 = nullptr;
                    it.size = sizes[i];
                    items.append(it);
                }
                ok = mc_qt_download_batch_ex(items.constData(), n, 120000, results);
                mc_info("[TESTB] batch_ex ok=%d/%d", ok, n);
            }
            for (int i = 0; i < n; i++) mc_info("[TESTB] file %d -> %d", i + 1, results[i]);
            resultFlag = ok;
            QCoreApplication::quit();
        }, Qt::DirectConnection);
        thread->start();
        app.exec();
        thread->quit();
        thread->wait(8000);
        delete bw;
        delete thread;
        mc_info("[TESTB] final resultFlag=%d", resultFlag);
        mc_log_set_file(nullptr);
        QFile dumpFile(QCoreApplication::applicationDirPath() + "/dl-test.log");
        if (dumpFile.open(QIODevice::ReadOnly)) {
            QByteArray data = dumpFile.readAll();
            printf("%s", data.constData());
            fflush(stdout);
            dumpFile.close();
        }
        KernelBridge::shutdown();
return 0;
    }
    if (debugMode) {
        if (AttachConsole(ATTACH_PARENT_PROCESS) || AllocConsole()) {
            freopen("CONOUT$", "w", stdout);
            freopen("CONOUT$", "w", stderr);
            setvbuf(stdout, NULL, _IONBF, 0);
            setvbuf(stderr, NULL, _IONBF, 0);
        }
    }
#endif

#if defined(Q_OS_LINUX)
    // GNOME (Wayland) renders no client-side title bar for this Qt build, so
    // the main window shows up undecorated. Fall back to the xcb (XWayland)
    // platform where the WM provides server-side decorations and reliable
    // close handling. Respect an explicit override from the environment.
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "xcb");
#endif

    InstrumentedApplication app(argc, argv);
    app.setApplicationName("Beacon");

    // Required for any translucent QQuickWindow: without the alpha buffer,
    // color:"transparent" (used for the Windows 11 Mica backdrop) does not
    // compose properly and resizing the window leaves a stale, non-repainted
    // region (a fixed-size gray/white block that no longer matches the window).
    QQuickWindow::setDefaultAlphaBuffer(true);
    app.setApplicationVersion("1.0.4");
    app.setOrganizationName("Beacon");
    (void)QLocale::system(); // init system locale before worker threads start

#ifdef Q_OS_LINUX
    // The installed .desktop file only covers the menu entry; the *running*
    // window's taskbar/dock icon comes from the application windowIcon
    // (_NET_WM_ICON under XWayland) plus a desktop file name for Wayland
    // app_id matching. Without these the dock shows a generic placeholder.
    QGuiApplication::setDesktopFileName(QStringLiteral("io.github.fuqicn.beacon"));
#endif
#if defined(Q_OS_WIN) || defined(Q_OS_LINUX)
    // macOS uses the bundle's app.icns (handled by MACOSX_BUNDLE_ICON_FILE).
    // Setting a different runtime icon would also force SVG plugin loading
    // which can break when deployed without QtSvg.
    app.setWindowIcon(QIcon(QStringLiteral(":/icons/beacon.svg")));
#endif

    qint64 tProc = QDateTime::currentMSecsSinceEpoch();

    // Log to file next to the executable for GUI-mode diagnosis
    mc_log_set_file((resolveLauncherDir() + "/launcher.log").toUtf8().constData());

    mc_info("[Startup] t0=0ms (after QApplication ctor)");

    // Single-instance guard: multiple launchers sharing one data dir corrupt
    // each other's chunked downloads (.chunk.N) and .mrpack_dl / versions/
    // folders, causing install failures and crashes.
#ifdef Q_OS_WIN
    // Windows: a kernel mutex is released automatically by the OS when the
    // owning process dies (even a crash), is atomic against simultaneous
    // launches, and has no stale-file/timeout takeover semantics.
    const QString mutexName = "Local\\Beacon-"
        + QString::fromLatin1(QCryptographicHash::hash(
            QCoreApplication::applicationDirPath().toUtf8(),
            QCryptographicHash::Md5).toHex());
    HANDLE hInstanceMutex = CreateMutexW(nullptr, TRUE,
                                         (const wchar_t *)mutexName.utf16());
    DWORD gle = GetLastError();
    mc_info("[Startup] single-instance guard: h=%p gle=%u name=%s",
            (void *)hInstanceMutex, (unsigned)gle, qPrintable(mutexName));
    if (!hInstanceMutex || gle == ERROR_ALREADY_EXISTS) {
        if (hInstanceMutex) CloseHandle(hInstanceMutex);
        mc_info("[Startup] another Beacon instance is already running; exiting");
        QMessageBox::warning(nullptr, "Beacon", QStringLiteral("Beacon 已在运行，请勿重复打开。"));
        return 0;
    }
    // Keep hInstanceMutex open for the whole process; the OS releases it on exit.
#else
    QLocalServer ipcServer;
    const QString ipcName = "Beacon-"
        + QString::fromLatin1(QCryptographicHash::hash(
            QCoreApplication::applicationDirPath().toUtf8(),
            QCryptographicHash::Md5).toHex());
    // On Unix a force-terminated instance (e.g. the std::_Exit path below)
    // leaves the socket file behind; QLocalServer::listen() would then fail
    // even though no Beacon is running. Probe for a live server first, and
    // only clear the stale socket when nobody answers.
    {
        QLocalSocket probe;
        probe.connectToServer(ipcName, QIODevice::ReadOnly);
        if (probe.waitForConnected(300)) {
            probe.abort();
            mc_info("[Startup] another Beacon instance is already running; exiting");
            QMessageBox::warning(nullptr, "Beacon", QStringLiteral("Beacon 已在运行，请勿重复打开。"));
            return 0;
        }
        probe.abort();
        QLocalServer::removeServer(ipcName); // discard stale socket, ignore result
    }
    if (!ipcServer.listen(ipcName)) {
        mc_info("[Startup] another Beacon instance is already running; exiting");
        QMessageBox::warning(nullptr, "Beacon", QStringLiteral("Beacon 已在运行，请勿重复打开。"));
        return 0;
    }
#endif

    // Lightweight QWidget splash shown immediately after QApplication
    // construction, before font/threadpool/mirror/ini/kernel/QML init,
    // so a window appears within a few ms of process start.
    QPixmap splashPixmap(420, 280);
    splashPixmap.fill(Qt::transparent);
    SplashWidget splash(splashPixmap);
    splash.setWindowFlags(Qt::SplashScreen | Qt::FramelessWindowHint);

    {
        // Render at the screen's device pixel ratio so the pixmap is not
        // upscaled (which would blur / alias the text on HiDPI displays).
        const qreal dpr = splash.devicePixelRatioF();
        QPixmap painted(QSize(qRound(420 * dpr), qRound(280 * dpr)));
        painted.setDevicePixelRatio(dpr);
        painted.fill(Qt::transparent);
        QPainter p(&painted);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::TextAntialiasing);
        const QPalette pal = app.palette();
        p.setBrush(pal.color(QPalette::Window));
        p.setPen(QPen(pal.color(QPalette::Mid), 1));
        p.drawRoundedRect(QRectF(0.5, 0.5, 419, 279), 12, 12);

        // QPainter on a pixmap with devicePixelRatio works in logical
        // coordinates (420x280) and maps to physical pixels automatically,
        // so font sizes and the layout must use logical units only.
        p.setPen(pal.color(QPalette::Highlight));
        QFont title = app.font();
        title.setPixelSize(36);
        title.setBold(true);
        p.setFont(title);
        const QFontMetricsF tm = p.fontMetrics();
        const qreal titleH = tm.height();

        // Center the title vertically.
        const qreal top = (280 - titleH) / 2.0;

        p.setPen(pal.color(QPalette::Highlight));
        p.setFont(title);
        p.drawText(QRectF(0, top, 420, titleH),
                   Qt::AlignCenter, QStringLiteral("Beacon"));
        p.end();
        splash.setPixmap(painted);
    }
    mc_info("[Startup] splash content painted in %lldms",
            QDateTime::currentMSecsSinceEpoch() - tProc);

    // Paint first, then show: with the content already in place the very first
    // frame is already the rounded-rect card (no square flash).
    splash.show();
    app.processEvents();
    mc_info("[Startup] splash window shown in %lldms",
            QDateTime::currentMSecsSinceEpoch() - tProc);

    // TEMP DEBUG: capture all Qt messages (incl. QML console.log / Image errors)
    static FILE *qtDbgFile = nullptr;
    static QString qtDebugPath = resolveLauncherDir() + "/qtdebug.log";
    qInstallMessageHandler([](QtMsgType type, const QMessageLogContext &ctx, const QString &msg) {
        if (!qtDbgFile)
            qtDbgFile = fopen(qtDebugPath.toUtf8().constData(), "a");
        if (qtDbgFile) {
            fprintf(qtDbgFile, "[%d] %s (%s:%d)\n", (int)type, qPrintable(msg),
                    ctx.file ? ctx.file : "?", ctx.line);
            fflush(qtDbgFile);
        }
    });

    mc_info("[Startup] splash shown in %lldms", QDateTime::currentMSecsSinceEpoch() - tProc);

    QPixmapCache::setCacheLimit(2048); // 2MB image cache limit

    QThreadPool::globalInstance()->setMaxThreadCount(8);

    {
        QFont f = app.font();
        f.setFamilies({"Microsoft YaHei", "PingFang SC", "Noto Sans CJK SC"});
        app.setFont(f);
    }

#ifdef Q_OS_WIN
    installCrashHandlers();
#endif

    QString uiStyle;
    {
        // ui/style lives in the persistent data dir (game/), which is where
        // SettingsManager writes it. Fall back to the legacy copy next to the
        // executable for installs predating the data-dir split.
        QSettings styleSettings(resolveLauncherDir() + "/settings.ini",
                                QSettings::IniFormat);
        uiStyle = styleSettings.value("ui/style").toString();
        if (uiStyle.isEmpty()) {
            QSettings legacy(QCoreApplication::applicationDirPath()
                                 + "/settings.ini",
                             QSettings::IniFormat);
            uiStyle = legacy.value("ui/style", "auto").toString();
        }
    }

    // Resolved active style, exposed to QML so corners can follow it
    // (FluentWinUI3 / macOS / Imagine are rounded, Windows / Fusion are square).
    QString uiStyleName;
#if defined(Q_OS_WIN)
    if (uiStyle == "fluentwinui3") {
        QQuickStyle::setStyle("FluentWinUI3");
        uiStyleName = "fluentwinui3";
    } else if (uiStyle == "windows") {
        QQuickStyle::setStyle("Windows");
        uiStyleName = "windows";
    } else if (QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11) {
        QQuickStyle::setStyle("FluentWinUI3");
        uiStyleName = "fluentwinui3";
    } else {
        QQuickStyle::setStyle("Windows");
        uiStyleName = "windows";
    }
#elif defined(Q_OS_MACOS)
    if (uiStyle == "fluentwinui3") {
        QQuickStyle::setStyle("FluentWinUI3");
        uiStyleName = "fluentwinui3";
    } else {
        QQuickStyle::setStyle("macOS");
        uiStyleName = "macos";
    }
#elif defined(Q_OS_LINUX)
    if (uiStyle == "fluentwinui3") {
        QQuickStyle::setStyle("FluentWinUI3");
        uiStyleName = "fluentwinui3";
    } else if (uiStyle == "windows") {
        QQuickStyle::setStyle("Windows");
        uiStyleName = "windows";
    } else if (uiStyle == "fusion") {
        QQuickStyle::setStyle("Fusion");
        uiStyleName = "fusion";
    } else if (uiStyle == "imagine") {
        QQuickStyle::setStyle("Imagine");
        uiStyleName = "imagine";
    } else {
        // Let Qt auto-detect the platform theme (Breeze on KDE, generic
        // elsewhere); square corners by default.
        uiStyleName = "auto";
    }
#endif

    // Load mirror configuration from mirrors.json in the launcher data dir.
    // Packaged installs ship the config next to the app instead, since the
    // per-user data dir starts out empty: /usr/share/beacon/ on Linux,
    // Contents/Resources/ inside the .app on macOS.
    QString mirrorPath = resolveLauncherDir() + "/mirrors.json";
#ifdef Q_OS_LINUX
    if (!QFile::exists(mirrorPath))
        mirrorPath = QStringLiteral("/usr/share/beacon/mirrors.json");
#endif
#ifdef Q_OS_MACOS
    if (!QFile::exists(mirrorPath))
        mirrorPath = QCoreApplication::applicationDirPath()
                     + QStringLiteral("/../Resources/mirrors.json");
#endif
    if (QFile::exists(mirrorPath))
        mc_mirror_load_config(mirrorPath.toUtf8().constData());

    KernelBridge::setLauncherDir(resolveLauncherDir());
    KernelBridge::initialize("zh", resolveLauncherDir() + "/.minecraft");

    // Pre-launch update check (Linux: install pending package; macOS: swap .app;
    // Windows/macOS GUI: triggered from QML once the UI is ready).
#ifdef Q_OS_LINUX
    {
        // The updater extracts the release zip into .update_pkg/, keeping the
        // distro package's real extension (dpkg/rpm/pacman dispatch depends on
        // it). Scan for the payload instead of expecting a fixed filename.
        const QString pkgDir = resolveLauncherDir() + "/.update_pkg";
        QString pkgPath;
        {
            const QDir d(pkgDir);
            const QStringList names = d.entryList(QDir::Files | QDir::NoDotAndDotDot);
            for (const QString &name : names) {
                if (name.endsWith(".deb") || name.endsWith(".rpm")
                    || name.endsWith(".pkg.tar.zst")) {
                    pkgPath = d.filePath(name);
                    break;
                }
            }
        }
        if (!pkgPath.isEmpty()) {
            QString curVer = KernelBridge::instance()->readVersion();
            QString pkgVer;
            // Try dpkg-deb to extract version
            QProcess dpkgProc;
            dpkgProc.start("dpkg-deb", QStringList() << "--info" << pkgPath);
            if (dpkgProc.waitForFinished(3000)) {
                QByteArray info = dpkgProc.readAllStandardOutput();
                QRegularExpression re("Version:\\s*(.+)\\n");
                QRegularExpressionMatch m = re.match(info);
                if (m.hasMatch()) pkgVer = m.captured(1).trimmed();
            }
            // Fallback to rpm
            if (pkgVer.isEmpty()) {
                QProcess rpmProc;
                rpmProc.start("rpm", QStringList() << "--query" << "--package" << pkgPath
                              << "--queryformat" << "%{VERSION}");
                if (rpmProc.waitForFinished(3000))
                    pkgVer = rpmProc.readAllStandardOutput().trimmed();
            }
            // Fallback to arch: extract .PKGINFO from tar
            if (pkgVer.isEmpty() && pkgPath.endsWith(".pkg.tar.zst")) {
                QProcess tarProc;
                tarProc.start("tar", QStringList() << "-xOf" << pkgPath
                              << "--wildcards" << "*.PKGINFO");
                if (tarProc.waitForFinished(3000)) {
                    QByteArray info = tarProc.readAllStandardOutput();
                    QRegularExpression re("^pkgver\\s*=\\s*(.+)",
                                          QRegularExpression::MultilineOption);
                    QRegularExpressionMatch m = re.match(info);
                    if (m.hasMatch()) pkgVer = m.captured(1).trimmed();
                }
            }
            // Only install a package whose version we could read and which
            // differs from the running build. An unreadable package is corrupt
            // (or from an unsupported format), so drop it instead of prompting
            // for a password on every launch.
            if (!pkgVer.isEmpty() && pkgVer != curVer) {
                mc_info("[Update] new package %s found, installing via pkexec", pkgVer.toUtf8().constData());
                // Detect distro family and use the appropriate package manager.
                // pkexec provides a password prompt via polkit on all modern desktops.
                QString cmd;
                QStringList args;
                if (pkgPath.endsWith(".deb")) {
                    cmd = "pkexec";
                    args << "dpkg" << "-i" << pkgPath;
                } else if (pkgPath.endsWith(".rpm")) {
                    // Try dnf first (Fedora/RHEL), fall back to zypper (openSUSE).
                    if (QFile::exists("/usr/bin/dnf")) {
                        cmd = "pkexec"; args << "dnf" << "install" << "-y" << pkgPath;
                    } else if (QFile::exists("/usr/bin/zypper")) {
                        cmd = "pkexec"; args << "zypper" << "install" << "-y" << "--force" << pkgPath;
                    } else {
                        cmd = "pkexec"; args << "rpm" << "-Uvh" << pkgPath;
                    }
                } else if (pkgPath.endsWith(".pkg.tar.zst")) {
                    cmd = "pkexec";
                    args << "pacman" << "-U" << "--noconfirm" << pkgPath;
                }
                if (!cmd.isEmpty()) {
                    QProcess::startDetached(cmd, args);
                    mc_info("[Update] scheduled %s install, exiting current process", qPrintable(cmd));
                    // Delay briefly so the user sees the confirmation dialog before exit.
                    QThread::msleep(500);
                    std::_Exit(0);
                }
            }
            if (!pkgPath.isEmpty()) {
                QDir(pkgDir).removeRecursively();
                mc_info("[Update] removed stale package");
            }
        }
    }
#elif defined(Q_OS_MAC)
    {
        const QString appPath = resolveLauncherDir() + "/.update_app";
        if (QFileInfo(appPath).isDir()) {
            QString curVer = KernelBridge::instance()->readVersion();
            // Extract bundle version from Info.plist.
            const QString plistPath = appPath + "/Contents/Info.plist";
            QString newVer;
            if (QFileInfo::exists(plistPath)) {
                QProcess plutil;
                plutil.start("plutil", QStringList() << "-extract"
                             << "CFBundleShortVersionString" << "-o" << "-" << plistPath);
                plutil.waitForFinished(2000);
                newVer = QString::fromUtf8(plutil.readAllStandardOutput()).trimmed();
            }
            if (!newVer.isEmpty() && newVer != curVer) {
                mc_info("[Update] new app found (%s), spawning sidecar to replace", qPrintable(newVer));
                // Spawn a detached process that waits for the current app to exit,
                // then swaps the bundle and relaunches. This avoids file-lock issues
                // since the running app holds the old .app directory open.
                // applicationDirPath() is <bundle>/Contents/MacOS, so the bundle
                // itself is two levels up.
                QString bundlePath = QFileInfo(
                    QCoreApplication::applicationDirPath()
                    + QStringLiteral("/../..")).canonicalFilePath();
                if (bundlePath.isEmpty())
                    bundlePath = QDir::cleanPath(
                        QCoreApplication::applicationDirPath() + QStringLiteral("/../.."));
                const QString script = QStringLiteral(
                    "while kill -0 %1 2>/dev/null; do sleep 0.2; done; "
                    "rm -rf '%2' && mv '%3' '%2' && open '%2'"
                ).arg(QCoreApplication::applicationPid())
                 .arg(bundlePath)
                 .arg(appPath);
                QProcess::startDetached("/bin/sh", QStringList() << "-c" << script);
                mc_info("[Update] sidecar spawned, exiting current process");
                QThread::msleep(500);
                std::_Exit(0);
            }
            // Stale app bundle — clean it up.
            if (QFileInfo::exists(appPath)) {
                QDir(appPath).removeRecursively();
                mc_info("[Update] removed stale .update_app");
            }
        }
    }
#else
    // Windows: the update check is triggered from QML once the UI is ready,
    // gated by the user's auto-update setting.
#endif

    // A crash during installPack can leave the mrpack download / extraction
    // temp dirs behind; sweep them at startup so the next install starts from a
    // clean slate instead of reusing stale pieces.
    const QString mcDir = resolveLauncherDir() + "/.minecraft";
    const QStringList staleTemps = {
        mcDir + "/versions/.mrpack_dl",
        mcDir + "/versions/.mrpack_tmp"
    };
    for (const QString &stale : staleTemps)
        QDir(stale).removeRecursively();

    QQmlApplicationEngine engine;
    engine.addImportPath("qrc:/qml");
    engine.addImportPath(QCoreApplication::applicationDirPath() + "/qml");
#ifdef Q_OS_MACOS
    // A deployed .app keeps the Qt QML modules in Contents/Resources/qml
    // (macdeployqt -qmldir output). Qt's qt.conf usually maps them already,
    // but pointing at the bundle explicitly keeps the app working even when
    // the generated qt.conf is missing.
    const QString bundleQml = QCoreApplication::applicationDirPath()
                              + QStringLiteral("/../Resources/qml");
    if (QFileInfo::exists(bundleQml + QStringLiteral("/QtQuick/qmldir")))
        engine.addImportPath(bundleQml);
#endif
    // Qt 6.5+ embeds the Qt QML modules' qmldir/type-info under
    // qrc:/qt-project.org/imports, which shadows the installed Qt's qml dir in
    // the import path order. That embedded copy carries no native plugins
    // (QtQuick, QtQuick.Controls, ...). addImportPath() prepends, so adding the
    // installed Qt qml directory last puts the disk modules (with their plugin
    // DLLs) first; on a deployed install this is skipped via the existence check.
#ifdef QT6_QML_INSTALL_DIR
    const QString qtInstallQml = QStringLiteral(QT6_QML_INSTALL_DIR);
    if (QFileInfo::exists(qtInstallQml + "/QtQuick/qmldir"))
        engine.addImportPath(qtInstallQml);
#endif

    engine.rootContext()->setContextProperty("kernel", KernelBridge::instance());
    KernelBridge::instance()->setEngine(&engine);

    bool isWin11 = false;
#if defined(Q_OS_WIN)
    isWin11 = QOperatingSystemVersion::current() >= QOperatingSystemVersion::Windows11;
#endif
    engine.rootContext()->setContextProperty("isWin11", isWin11);
    engine.rootContext()->setContextProperty("uiStyleName", uiStyleName);

    engine.addImageProvider("tinted", new TintedIconProvider);

    ModIconProvider *modIconProvider = new ModIconProvider;
    modIconProvider->setIconsDir(resolveLauncherDir() + "/cache/icons");
    engine.addImageProvider("modicon", modIconProvider);

    QQmlComponent themeComponent(&engine, QUrl("qrc:///qml/theme/AppTheme.qml"));
    QObject *theme = themeComponent.create();
    if (themeComponent.isError())
        qWarning("Theme error: %s", qPrintable(themeComponent.errorString()));
    if (theme) {
        engine.rootContext()->setContextProperty("Theme", theme);

        // Apply saved color scheme before the window is created so the very
        // first frame is already correct. theme/mode is the current key;
        // theme/colorScheme is the legacy one.
        QString settingsPath = resolveLauncherDir() + "/settings.ini";
        mc_info("[Startup] Reading theme from: %s", qPrintable(settingsPath));
        QSettings savedSettings(settingsPath, QSettings::IniFormat);
        QString scheme = savedSettings.value("theme/mode",
                           savedSettings.value("theme/colorScheme", "light").toString())
                         .toString();
        mc_info("[Startup] ini theme/mode: %s", qPrintable(scheme));
        if (scheme != "dark" && scheme != "light" && scheme != "system") {
            mc_info("[Startup] Invalid theme mode, defaulting to system");
            scheme = "system";
        }

        // Sync theme settings from QSettings to AppTheme QML object.
        // These were previously set in AppTheme.qml Component.onCompleted,
        // but that caused qmlcachegen crashes on Linux (Qt 6.8) because
        // the cache generator cannot resolve the 'kernel' context property.
        auto *sm = KernelBridge::instance()->settingsManager();
        // Propagate the saved theme mode to AppTheme so Theme.themeMode and
        // Theme.darkMode are correct on the first frame (e.g. ini=dark starts dark).
        mc_info("[Startup] Setting themeMode directly on AppTheme to: %s", qPrintable(scheme));
        theme->setProperty("themeMode", scheme);
        mc_info("[Startup] AppTheme themeMode after setting: %s", qPrintable(theme->property("themeMode").toString()));
        
        // Also call applyThemeMode to ensure the palette is set correctly
        mc_info("[Startup] Calling applyThemeMode on KernelBridge with: %s", qPrintable(scheme));
        KernelBridge::instance()->applyThemeMode(scheme);
        QMetaObject::invokeMethod(theme, "setAlwaysScrollbars",
                                  Q_ARG(QVariant, sm->value("system/scrollbars", false).toBool()));
        QMetaObject::invokeMethod(theme, "setTransparencyEnabled",
                                  Q_ARG(QVariant, sm->value("system/transparency", true).toBool()));
        QMetaObject::invokeMethod(theme, "setAnimationsEnabled",
                                  Q_ARG(QVariant, sm->value("system/animations", true).toBool()));
    }

    I18nManager *i18n = new I18nManager(resolveLauncherDir());
    engine.rootContext()->setContextProperty("I18n", i18n);
    qWarning("I18N currentLang=%s", qPrintable(i18n->currentLangKey()));

    qmlRegisterType<VersionGroupModel>("Beacon", 1, 0, "VersionGroupModel");

    qint64 tStart = QDateTime::currentMSecsSinceEpoch();
    mc_info("[Startup] kernel/theme/i18n init done in %lldms",
QDateTime::currentMSecsSinceEpoch() - tStart);

    mc_info("[Startup] loading main.qml...");
    engine.load(QUrl("qrc:///qml/main.qml"));

    if (engine.rootObjects().isEmpty()) {
        splash.close();
        return -1;
    }

    mc_info("[Startup] main.qml loaded in %lldms", QDateTime::currentMSecsSinceEpoch() - tStart);

    auto *mainWindow = qobject_cast<QQuickWindow *>(engine.rootObjects().value(0));
    if (!mainWindow)
        splash.close();

    if (mainWindow) {
        auto *kb = KernelBridge::instance();
        kb->setMainWindow(mainWindow);
        // Applies the dark-mode title bar (Mica backdrop is disabled in
        // WindowEffects; the translucent Mica path leaves a persistent gray
        // block on some Windows 11 builds).
        kb->applyWindowTransparency(
            kb->settingsManager()->value("system/transparency", true).toBool());
        // Center window on screen
        QScreen *screen = QGuiApplication::primaryScreen();
        if (screen) {
            QRect geo = screen->geometry();
            int x = (geo.width() - mainWindow->width()) / 2;
            int y = (geo.height() - mainWindow->height()) / 2;
            if (x < geo.x()) x = geo.x();
            if (y < geo.y()) y = geo.y();
            mainWindow->setPosition(x, y);
        }
        QObject::connect(mainWindow, &QQuickWindow::frameSwapped, mainWindow,
            [tStart, &splash]() {
                mc_info("[Startup] first frame rendered in %lldms",
                        QDateTime::currentMSecsSinceEpoch() - tStart);
                splash.close();
            },
            Qt::SingleShotConnection);

        // Render-thread liveness for the stall watchdog. DirectConnection so
        // the stamps are written ON the render thread: a queued connection
        // would need the GUI loop to run, and the GUI loop is exactly what
        // stalls.
        auto stamp = [](std::atomic<qint64> &slot) {
            slot.store(QDateTime::currentMSecsSinceEpoch(), std::memory_order_relaxed);
        };
        QObject::connect(mainWindow, &QQuickWindow::frameSwapped, mainWindow,
                         [stamp]() { stamp(g_lastFrameSwappedMs); },
                         Qt::DirectConnection);
        QObject::connect(mainWindow, &QQuickWindow::beforeRendering, mainWindow,
                         [stamp]() { stamp(g_lastBeforeRenderingMs); },
                         Qt::DirectConnection);
        QObject::connect(mainWindow, &QQuickWindow::afterRendering, mainWindow,
                         [stamp]() { stamp(g_lastAfterRenderingMs); },
                         Qt::DirectConnection);
    }

    // Stall watchdog.
    //
    // A GUI-side QTimer cannot report its own stall: it stops firing the moment
    // the loop blocks, which is exactly when the evidence is needed. So the GUI
    // only stamps a tick and a dedicated thread watches it. While the GUI is
    // frozen that thread keeps running and can log:
    //   - how long the loop has been unresponsive,
    //   - how much CPU the process burned in that window,
    //   - how much the GUI THREAD itself burned - the real question, since
    //     "process CPU ~= wall" previously looked like the GUI was computing
    //     when it was just other threads saturating the machine,
    //   - and the event notify() recorded it as being in the middle of.
#ifdef Q_OS_WIN
    // All three rights are required: SUSPEND_RESUME for SuspendThread,
    // GET_CONTEXT for GetThreadContext, QUERY_INFORMATION for GetThreadTimes.
    // Omitting the first two is what made every capture fail with
    // ERROR_ACCESS_DENIED (5).
    g_guiThreadHandle = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT |
                                       THREAD_QUERY_INFORMATION,
                                   FALSE, GetCurrentThreadId());
    buildStackModuleTable();
#endif
    mc_info("[Diag] gui thread id=%p", QThread::currentThreadId());

    // Event-loop liveness for the "in (idle)" case: tells a dispatcher parked
    // in its native wait from a thread stuck in code between dispatches.
    if (auto *disp = QAbstractEventDispatcher::instance(QThread::currentThread())) {
        auto stampLoop = [](std::atomic<qint64> &slot) {
            slot.store(QDateTime::currentMSecsSinceEpoch(), std::memory_order_relaxed);
        };
        QObject::connect(disp, &QAbstractEventDispatcher::aboutToBlock, disp,
                         [stampLoop]() { stampLoop(g_lastAboutToBlockMs); });
        QObject::connect(disp, &QAbstractEventDispatcher::awake, disp,
                         [stampLoop]() { stampLoop(g_lastAwakeMs); });
    }

    QTimer stallWatchdog;
    stallWatchdog.setInterval(150);
    // Seed the tick immediately: an uninitialised 0 makes the first report
    // claim a stall of now-minus-epoch.
    g_guiTickMs.store(QDateTime::currentMSecsSinceEpoch(), std::memory_order_relaxed);
    QObject::connect(&stallWatchdog, &QTimer::timeout, &stallWatchdog, []() {
        g_guiTickMs.store(QDateTime::currentMSecsSinceEpoch(), std::memory_order_relaxed);
    });
    stallWatchdog.start();

    std::thread stallWatcher([]() {
        qint64 lastTick = g_guiTickMs.load(std::memory_order_relaxed);
        qint64 lastProc = processCpuMs();
        qint64 lastGui = threadCpuMs(g_guiThreadHandle);
        qint64 lastReport = 0;
        const char *lastCls = nullptr;
        int lastType = -1;
        while (g_stallWatcherRun.load(std::memory_order_relaxed)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(150));
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            const qint64 tick = g_guiTickMs.load(std::memory_order_relaxed);
            if (tick != lastTick) {
                lastTick = tick;
                lastProc = processCpuMs();
                lastGui = threadCpuMs(g_guiThreadHandle);
                lastCls = nullptr;
                g_stackCaptured.store(false, std::memory_order_relaxed);
                continue;
            }
            const qint64 frozen = now - lastTick;
            if (frozen < 300) continue;
            if (frozen >= 1000 && !g_stackCaptured.load(std::memory_order_relaxed)) {
                char stack[3000];
                captureGuiStack(stack, int(sizeof(stack)));
                mc_info("[Stack] gui thread frozen, stack: %s", stack);
            }

            const qint64 proc = processCpuMs();
            const qint64 gui = threadCpuMs(g_guiThreadHandle);
            const char *cls = g_guiEventClass.load(std::memory_order_relaxed);
            const int type = g_guiEventType.load(std::memory_order_relaxed);
            const qint64 started = g_guiEventStartMs.load(std::memory_order_relaxed);
            // Report when the receiver changes, then at most once a second while
            // the same one persists - otherwise a frozen loop floods the log.
            if (cls != lastCls || type != lastType || now - lastReport >= 1000) {
                const qint64 swapAge =
                    (qint64)g_lastFrameSwappedMs.load(std::memory_order_relaxed);
                const qint64 renderAge =
                    (qint64)g_lastBeforeRenderingMs.load(std::memory_order_relaxed);
                const qint64 iconAge =
                    (qint64)g_lastIconDeliverMs.load(std::memory_order_relaxed);
                const qint64 blockAge =
                    (qint64)g_lastAboutToBlockMs.load(std::memory_order_relaxed);
                const qint64 awakeAge =
                    (qint64)g_lastAwakeMs.load(std::memory_order_relaxed);
                const qint64 exitAge =
                    (qint64)g_lastNotifyExitMs.load(std::memory_order_relaxed);
                mc_info("[Stall] GUI frozen %lldms (proc cpu +%lldms, gui thread cpu +%lldms) "
                        "in %s type=%d for %lldms | render beforeRender %lldms ago, "
                        "frameSwapped %lldms ago | icons %d last %lldms ago | "
                        "loop aboutToBlock %lldms ago, awake %lldms ago, notifyExit %lldms ago",
                        (long long)frozen, (long long)(proc - lastProc),
                        (long long)(gui - lastGui), cls ? cls : "(idle)", type,
                        (long long)(started ? now - started : -1),
                        (long long)(renderAge ? now - renderAge : -1),
                        (long long)(swapAge ? now - swapAge : -1),
                        g_iconDeliverCount.load(std::memory_order_relaxed),
                        (long long)(iconAge ? now - iconAge : -1),
                        (long long)(blockAge ? now - blockAge : -1),
                        (long long)(awakeAge ? now - awakeAge : -1),
                        (long long)(exitAge ? now - exitAge : -1));
                lastReport = now;
                lastCls = cls;
                lastType = type;
            }
            lastProc = proc;
            lastGui = gui;
        }
    });
    stallWatcher.detach();

    int ret = app.exec();
    g_stallWatcherRun.store(false, std::memory_order_relaxed);
    KernelBridge::shutdown();
    // The QML engine / QApplication teardown that runs after exec() can
    // deadlock with the (detached) download-pool threads' Qt-network cleanup
    // and never return, leaving the process in the background after the window
    // is closed. Everything is already torn down above (all managers cancelled,
    // worker threads stopped, download pool cleaned up, log flushed), so
    // terminating here is safe and guarantees a prompt exit.
    #ifdef Q_OS_WIN
    mc_info("[Bridge] Exit (pid=%lu)", (unsigned long)GetCurrentProcessId());
    // ExitProcess would run DLL detach handlers (Qt6 DllMain) which can hang on
    // the leftover download/network threads; TerminateProcess skips all of that
    // and guarantees immediate termination.
    TerminateProcess(GetCurrentProcess(), (UINT)ret);
    return 0;   // unreachable; keeps the compiler happy that qMain always returns
#else
    mc_info("[Bridge] Exit (pid=%lld)", (long long)QCoreApplication::applicationPid());
    // Same rationale as TerminateProcess above: running the QML engine /
    // QApplication destructors can deadlock with the leftover download/network
    // threads and leave the process hanging after the window closes. Everything
    // is already torn down, so force-exit without running destructors.
    std::_Exit(ret);
    return 0;   // unreachable
#endif
}

#include "main.moc"
