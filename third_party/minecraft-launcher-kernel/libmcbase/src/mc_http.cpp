/*
 * MIT License
 *
 * Copyright (c) 2026 fuqicn
 *
 * SPDX-License-Identifier: MIT
 */
extern "C" {
#include "mc_http.h"
}

#include <QtCore/QCoreApplication>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkRequest>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkProxyFactory>
#include <QtCore/QEventLoop>
#include <QtCore/QTimer>
#include <QtCore/QThread>
#include <QtCore/QUrl>
#include <QtCore/QByteArray>
#include "mc_download_qt.h"

#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <future>
#include <mutex>
#include <queue>
#include <string>
#include <thread>
#include <utility>
#include <vector>

static char g_qt_argv0[256] = "opencode-launcher";
static char *g_qt_argv[] = { g_qt_argv0, nullptr };
static int g_qt_argc = 1;

// Global user-agent override: set via mc_http_set_global_user_agent().
// Default is "" (no UA declared). The kernel also ships a built-in browser UA
// as a last-resort fallback; a non-empty global value overrides it, and an
// empty global value suppresses it.
static char g_global_ua[256] = "";
static char g_global_ua_active_flag = 0;

static std::mutex g_qt_init_mtx;

static void ensure_qt(void) {
    std::lock_guard<std::mutex> lk(g_qt_init_mtx);
    if (!QCoreApplication::instance()) {
        static QCoreApplication *app = new QCoreApplication(g_qt_argc, g_qt_argv);
        (void)app;
    }
    static bool proxy_init = false;
    if (!proxy_init) {
        // Respect OS / environment proxy configuration by default (matching curl).
        QNetworkProxyFactory::setUseSystemConfiguration(true);
        proxy_init = true;
    }
}

namespace {

// Persistent worker pool owning long-lived QNetworkAccessManager instances.
// Running Qt HTTP requests on persistent threads keeps TCP/TLS connections warm
// and avoids Qt's slow QNetworkAccessManager/QHttpThreadDelegate teardown when
// short-lived caller threads (std::thread) exit.
class HttpWorkerPool {
public:
    explicit HttpWorkerPool(size_t n) {
        ensure_qt();
        m_workers.reserve(n);
        for (size_t i = 0; i < n; ++i) {
            m_workers.emplace_back([this]() { worker_loop(); });
            m_workers.back().detach();
        }
    }

    std::future<McHttpResponse *> submit(std::function<McHttpResponse *(QNetworkAccessManager *)> fn) {
        auto task = std::make_shared<std::packaged_task<McHttpResponse *(QNetworkAccessManager *)>>(std::move(fn));
        auto fut = task->get_future();
        {
            std::lock_guard<std::mutex> lk(m_mtx);
            m_tasks.emplace([task](QNetworkAccessManager *nam) { (*task)(nam); });
        }
        m_cv.notify_one();
        return fut;
    }

private:
    void worker_loop() {
        auto *nam = new QNetworkAccessManager();
        for (;;) {
            std::function<void(QNetworkAccessManager *)> task;
            {
                std::unique_lock<std::mutex> lk(m_mtx);
                m_cv.wait(lk, [this]() { return !m_tasks.empty(); });
                task = std::move(m_tasks.front());
                m_tasks.pop();
            }
            task(nam);
        }
    }

    std::mutex m_mtx;
    std::condition_variable m_cv;
    std::queue<std::function<void(QNetworkAccessManager *)>> m_tasks;
    std::vector<std::thread> m_workers;
};

static HttpWorkerPool *http_pool() {
    static HttpWorkerPool *pool = new HttpWorkerPool(16);
    return pool;
}

} // namespace

extern "C" void mc_http_set_global_user_agent(const char *user_agent) {
    if (user_agent) {
        strncpy(g_global_ua, user_agent, sizeof(g_global_ua) - 1);
        g_global_ua[sizeof(g_global_ua) - 1] = '\0';
        g_global_ua_active_flag = 1;
    } else {
        g_global_ua[0] = '\0';
        g_global_ua_active_flag = 0;
    }
}

// Resolve the user agent to apply: the global override when set (may be ""
// to suppress the header), else the per-client value.
static const char *resolve_ua(const HttpClient *client) {
    if (g_global_ua_active_flag) return g_global_ua;
    return client ? client->user_agent : "";
}

extern "C" void mc_http_init(HttpClient *client) {
    if (!client) return;
    memset(client, 0, sizeof(HttpClient));
    client->timeout_ms = 30000;
    strcpy(client->user_agent, "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36");
}

extern "C" void mc_http_set_proxy(HttpClient *client, const char *host, int port) {
    if (!client || !host) return;
    strncpy(client->proxy_host, host, sizeof(client->proxy_host) - 1);
    client->proxy_host[sizeof(client->proxy_host) - 1] = '\0';
    client->proxy_port = port;
    client->use_proxy = 1;
}

extern "C" void mc_http_set_timeout(HttpClient *client, int timeout_ms) {
    if (client) client->timeout_ms = timeout_ms > 0 ? timeout_ms : 30000;
}

extern "C" void mc_http_set_user_agent(HttpClient *client, const char *user_agent) {
    if (!client || !user_agent) return;
    strncpy(client->user_agent, user_agent, sizeof(client->user_agent) - 1);
    client->user_agent[sizeof(client->user_agent) - 1] = '\0';
}

extern "C" const char *mc_http_default_user_agent(void) {
    if (g_global_ua_active_flag) return g_global_ua;
    return "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0.0.0 Safari/537.36";
}

static McHttpResponse *execute_qt_request(
    QNetworkAccessManager *nam,
    const std::string &url,
    const std::string &method,
    const std::string &content_type,
    const std::string &body,
    const std::vector<std::pair<std::string, std::string>> &headers,
    const std::string &ua,
    bool use_proxy,
    const std::string &proxy_host,
    int proxy_port,
    int timeout_ms)
{
    McHttpResponse *resp = (McHttpResponse *)calloc(1, sizeof(McHttpResponse));
    if (!resp) return NULL;

    QUrl qurl(QString::fromUtf8(url.c_str(), (int)url.size()));
    if (!qurl.isValid()) {
        snprintf(resp->error, sizeof(resp->error), "Invalid URL: %s", url.c_str());
        return resp;
    }

    QNetworkRequest req(qurl);
    req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    if (!ua.empty())
        req.setRawHeader("User-Agent", QByteArray(ua.data(), (int)ua.size()));
    req.setRawHeader("Accept", "*/*");
    req.setTransferTimeout(timeout_ms);

    if (use_proxy && !proxy_host.empty()) {
        QNetworkProxy proxy(QNetworkProxy::HttpProxy,
            QString::fromUtf8(proxy_host.c_str(), (int)proxy_host.size()),
            (quint16)proxy_port);
        nam->setProxy(proxy);
    } else {
        nam->setProxy(QNetworkProxy::DefaultProxy);
    }

    for (const auto &kv : headers) {
        req.setRawHeader(QByteArray(kv.first.data(), (int)kv.first.size()),
                         QByteArray(kv.second.data(), (int)kv.second.size()));
    }

    QNetworkReply *reply = nullptr;
    if (method == "GET") {
        reply = nam->get(req);
    } else if (method == "HEAD") {
        reply = nam->head(req);
    } else if (method == "POST") {
        QByteArray postBody(body.data(), (int)body.size());
        if (!content_type.empty())
            req.setHeader(QNetworkRequest::ContentTypeHeader,
                          QString::fromUtf8(content_type.c_str(), (int)content_type.size()));
        reply = nam->post(req, postBody);
    } else {
        snprintf(resp->error, sizeof(resp->error), "Unsupported method: %s", method.c_str());
        return resp;
    }

    QEventLoop loop;
    QTimer timer;
    QTimer cancel_timer;
    bool cancelled = false;
    bool timed_out = false;
    cancel_timer.setInterval(100);
    QMetaObject::Connection cc = QObject::connect(&cancel_timer, &QTimer::timeout, [&loop, &cancelled]() {
        if (mc_qt_download_cancel()) {
            cancelled = true;
            loop.quit();
        }
    });
    cancel_timer.start();
    timer.setSingleShot(true);
    QMetaObject::Connection fc = QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
    QMetaObject::Connection tc = QObject::connect(&timer, &QTimer::timeout, [&loop, &timed_out]() {
        timed_out = true;
        loop.quit();
    });
    timer.start(timeout_ms);
    loop.exec();

    cancel_timer.stop();
    timer.stop();
    QObject::disconnect(cc);
    QObject::disconnect(fc);
    QObject::disconnect(tc);

    if (cancelled || mc_qt_download_cancel()) {
        if (reply->isOpen()) reply->abort();
        snprintf(resp->error, sizeof(resp->error), "Request cancelled");
        delete reply;
        return resp;
    }

    if (timed_out) {
        if (reply->isOpen()) reply->abort();
        snprintf(resp->error, sizeof(resp->error), "Request timed out after %d ms", timeout_ms);
        delete reply;
        return resp;
    }

    // ALWAYS read the response body, even on HTTP errors (4xx/5xx).
    // The server may include JSON error details in the body.
    QByteArray data;
    if (reply->isOpen()) {
        data = reply->readAll();
    }
    resp->data_len = (size_t)data.size();
    resp->data = (char *)malloc(resp->data_len + 1);
    if (resp->data) {
        if (resp->data_len > 0)
            memcpy(resp->data, data.constData(), resp->data_len);
        resp->data[resp->data_len] = '\0';
    } else {
        resp->data_len = 0;
    }

    resp->status_code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();

    if (reply->error() == QNetworkReply::NoError) {
        resp->success = 1;
    } else if (!resp->error[0]) {
        snprintf(resp->error, sizeof(resp->error), "%s",
            reply->errorString().toUtf8().constData());
    }

    // If status_code is valid (HTTP response received), treat as success
    // so callers can inspect the body even on 4xx/5xx.
    if (resp->status_code != 0)
        resp->success = 1;

    delete reply;
    return resp;
}

static McHttpResponse *do_request(HttpClient *client, const char *url,
    const char *method, const char *content_type, const unsigned char *body, size_t body_len,
    const char **extra_headers, int header_count)
{
    if (!url || !method) {
        McHttpResponse *resp = (McHttpResponse *)calloc(1, sizeof(McHttpResponse));
        if (resp) snprintf(resp->error, sizeof(resp->error), "Invalid request");
        return resp;
    }

    std::string url_s(url);
    std::string method_s(method);
    std::string ct_s = content_type ? std::string(content_type) : std::string();
    std::string body_s = (body && body_len > 0) ? std::string((const char *)body, body_len) : std::string();
    const char *ua_raw = resolve_ua(client);
    std::string ua_s = (ua_raw && ua_raw[0]) ? std::string(ua_raw) : std::string();
    bool use_proxy = client && client->use_proxy && client->proxy_host[0];
    std::string proxy_host = use_proxy ? std::string(client->proxy_host) : std::string();
    int proxy_port = use_proxy ? client->proxy_port : 0;
    int timeout_ms = (client && client->timeout_ms > 0) ? client->timeout_ms : 30000;

    std::vector<std::pair<std::string, std::string>> headers;
    for (int i = 0; i < header_count && extra_headers && extra_headers[i]; i++) {
        const char *h = extra_headers[i];
        const char *colon = strchr(h, ':');
        if (!colon) continue;
        QByteArray name = QByteArray(h, (int)(colon - h)).trimmed();
        QByteArray value = QByteArray(colon + 1).trimmed();
        headers.emplace_back(std::string(name.constData(), (size_t)name.size()),
                             std::string(value.constData(), (size_t)value.size()));
    }

    auto fut = http_pool()->submit(
        [url_s = std::move(url_s),
         method_s = std::move(method_s),
         ct_s = std::move(ct_s),
         body_s = std::move(body_s),
         headers = std::move(headers),
         ua_s = std::move(ua_s),
         use_proxy,
         proxy_host = std::move(proxy_host),
         proxy_port,
         timeout_ms](QNetworkAccessManager *nam) {
            return execute_qt_request(nam, url_s, method_s, ct_s, body_s,
                                      headers, ua_s, use_proxy, proxy_host,
                                      proxy_port, timeout_ms);
        });
    return fut.get();
}

extern "C" McHttpResponse *mc_http_get(HttpClient *client, const char *url) {
    return do_request(client, url, "GET", NULL, NULL, 0, NULL, 0);
}

extern "C" McHttpResponse *mc_http_get_with_headers(HttpClient *client, const char *url,
    const char **headers, int header_count)
{
    return do_request(client, url, "GET", NULL, NULL, 0, headers, header_count);
}

extern "C" McHttpResponse *mc_http_post(HttpClient *client, const char *url,
    const char *content_type, const unsigned char *body, size_t body_len)
{
    return do_request(client, url, "POST", content_type, body, body_len, NULL, 0);
}

extern "C" McHttpResponse *mc_http_post_json(HttpClient *client, const char *url, const char *json_body) {
    return do_request(client, url, "POST", "application/json",
        (const unsigned char *)json_body, json_body ? strlen(json_body) : 0, NULL, 0);
}

extern "C" McHttpResponse *mc_http_head(HttpClient *client, const char *url) {
    return do_request(client, url, "HEAD", NULL, NULL, 0, NULL, 0);
}

extern "C" void mc_http_response_free(McHttpResponse *resp) {
    if (!resp) return;
    free(resp->data);
    free(resp);
}

extern "C" void mc_http_sleep(int ms) {
    if (ms > 0) QThread::msleep((unsigned long)ms);
}
