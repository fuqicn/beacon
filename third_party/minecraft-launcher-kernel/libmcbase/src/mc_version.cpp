/*
 * MIT License
 *
 * Copyright (c) 2026 fuqicn
 *
 * SPDX-License-Identifier: MIT
 */
#include "mc_version.h"
#include "mc_http.h"
#include "mc_library.h"
#include "mc_str.h"
#include "mc_manifest.h"
#include "mc_download.h"
#include "mc_path.h"
#include "mc_log.h"
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QByteArray>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <sstream>
#include <iostream>

void mc_version_init(McVersion *v) {
    if (!v) return;
    void *base = v;
    memset(base, 0, sizeof(McVersion) - sizeof(QJsonObject));
    new (&v->raw_json) QJsonObject();
}

// Copy a QString into a fixed UTF-8 buffer without allocating a temporary
// QByteArray for the overwhelmingly common ASCII case.
static void copy_qstring_utf8(const QString &s, char *dst, size_t dst_size) {
    if (!dst || dst_size == 0) return;
    const int len = s.size();
    if (len <= 0) {
        dst[0] = '\0';
        return;
    }
    const char *src = nullptr;
    QByteArray utf8;
    const size_t maxc = dst_size - 1;
    const ushort *u = s.utf16();
    bool ascii = true;
    for (int i = 0; i < len; i++) {
        if (u[i] >= 0x80) { ascii = false; break; }
    }
    if (ascii) {
        size_t n = (size_t)len < maxc ? (size_t)len : maxc;
        for (size_t i = 0; i < n; i++)
            dst[i] = (char)u[i];
        dst[n] = '\0';
        return;
    }
    utf8 = s.toUtf8();
    src = utf8.constData();
    size_t n = (size_t)utf8.size() < maxc ? (size_t)utf8.size() : maxc;
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static void copy_json_string(const QJsonValue &val, char *dst, size_t dst_size) {
    if (!dst || dst_size == 0) return;
    if (!val.isString()) {
        dst[0] = '\0';
        return;
    }
    copy_qstring_utf8(val.toString(), dst, dst_size);
}

static void parse_library(McVersion *v, const QJsonObject &lib_json) {
    if (v->library_count >= MC_MAX_LIBRARIES) return;
    McLibrary *lib = &v->libraries[v->library_count];
    memset(lib, 0, sizeof(McLibrary));

    QJsonValue name_val = lib_json.value(QLatin1String("name"));
    copy_json_string(name_val, lib->name, sizeof(lib->name));
    lib->is_required = 1;

    QJsonValue rules = lib_json.value(QLatin1String("rules"));
    if (!rules.isUndefined()) {
        lib->is_required = mc_version_evaluate_rules(rules);
        mc_debug("  parse_library '%s': rules -> is_required=%d", lib->name, lib->is_required);
    }

    QJsonObject downloads = lib_json.value(QLatin1String("downloads")).toObject();
    if (!downloads.isEmpty()) {
        QJsonObject artifact = downloads.value(QLatin1String("artifact")).toObject();
        if (!artifact.isEmpty()) {
            copy_json_string(artifact.value(QLatin1String("url")), lib->url, sizeof(lib->url));
            copy_json_string(artifact.value(QLatin1String("path")), lib->path, sizeof(lib->path));
            copy_json_string(artifact.value(QLatin1String("sha1")), lib->sha1, sizeof(lib->sha1));
            lib->size = (long)artifact.value(QLatin1String("size")).toDouble(0);
        }

        QJsonObject classifiers = downloads.value(QLatin1String("classifiers")).toObject();
        if (!classifiers.isEmpty()) {
            // Pick the native-classifier for THIS platform (natives-windows /
            // natives-linux / natives-osx), preferring the arch-suffixed key.
            char prefix[32];
            snprintf(prefix, sizeof(prefix), "natives-%s", mc_platform_get());
            const char *arch = mc_platform_arch_get();
            const char *suffix = (strcmp(arch, "x86") == 0) ? "-32" : "-64";
            char keyExplicit[64];
            snprintf(keyExplicit, sizeof(keyExplicit), "%s%s", prefix, suffix);

            auto tryClass = [lib, &classifiers](const char *key) -> bool {
                QJsonObject o = classifiers.value(QLatin1String(key)).toObject();
                if (o.isEmpty()) return false;
                lib->is_natives = 1;
                copy_qstring_utf8(QString::fromLatin1(key), lib->natives_key, sizeof(lib->natives_key));
                copy_json_string(o.value(QLatin1String("url")), lib->classifier_url, sizeof(lib->classifier_url));
                copy_json_string(o.value(QLatin1String("sha1")), lib->classifier_sha1, sizeof(lib->classifier_sha1));
                lib->classifier_size = (long)o.value(QLatin1String("size")).toDouble(0);
                return true;
            };

            if (!tryClass(keyExplicit))
                tryClass(prefix);
        }
    } else {
        lib->is_required = 1;
        QJsonValue url_val = lib_json.value(QLatin1String("url"));
        // Construct full URL: base URL + library path (e.g., maven.fabricmc.net/net/.../fabric-loader-0.19.3.jar)
        char libPath[512];
        mc_library_resolve_path(lib->name, libPath, sizeof(libPath));
        QString url = url_val.toString();
        const char *urlStr = nullptr;
        QByteArray urlBytes;
        if (url_val.isString()) {
            urlBytes = url.toUtf8();
            urlStr = urlBytes.constData();
        }
        if (urlStr && *urlStr && libPath[0]) {
            size_t len = strlen(urlStr);
            while (len > 0 && urlStr[len - 1] == '/') len--;
            size_t plen = strlen(libPath);
            if (len + 1 + plen < sizeof(lib->url)) {
                memcpy(lib->url, urlStr, len);
                lib->url[len] = '/';
                memcpy(lib->url + len + 1, libPath, plen);
                lib->url[len + 1 + plen] = '\0';
            }
        }
    }

    QJsonObject natives = lib_json.value(QLatin1String("natives")).toObject();
    if (!natives.isEmpty() && !lib->is_natives) {
        QJsonValue nw_val = natives.value(QLatin1String(mc_platform_get()));
        if (nw_val.isString()) {
            QString nw = nw_val.toString();
            if (!nw.isEmpty()) {
                lib->is_natives = 1;
                copy_qstring_utf8(nw, lib->natives_key, sizeof(lib->natives_key));
            }
        }
    }

    if (!lib->is_natives) {
        const char *last = strrchr(lib->name, ':');
        if (last && strncmp(last + 1, "natives-", 8) == 0) {
            lib->is_natives = 1;
            copy_qstring_utf8(QString::fromLatin1(last + 1), lib->natives_key, sizeof(lib->natives_key));
        }
    }

    QJsonObject extract = lib_json.value(QLatin1String("extract")).toObject();
    if (!extract.isEmpty()) {
        QJsonArray exclude = extract.value(QLatin1String("exclude")).toArray();
        if (!exclude.isEmpty()) {
            for (int i = 0; i < exclude.size() && lib->exclude_count < 8; i++) {
                QJsonValue item = exclude.at(i);
                if (item.isString() && item.toString().size() > 0)
                    copy_json_string(item, lib->extract_exclude[lib->exclude_count++], 64);
            }
        }
    }

    v->library_count++;
}

static int rule_matches_current_os(const QJsonValue &os) {
    if (os.isUndefined()) return 1;
    const char *current_os = mc_platform_get();
    const char *current_arch = mc_platform_arch_get();

    if (os.isString()) {
        char cstr[512];
        copy_qstring_utf8(os.toString(), cstr, sizeof(cstr));
        if (cstr[0] == '@' && cstr[1] == '{') {
            size_t clen = strlen(cstr);
            if (clen >= 3 && cstr[clen - 1] == '}') {
                char cond[256];
                size_t len = clen - 3;
                if (len >= sizeof(cond)) len = sizeof(cond) - 1;
                memcpy(cond, cstr + 2, len);
                cond[len] = '\0';
                char *eq = strchr(cond, '=');
                if (eq) {
                    *eq = '\0';
                    const char *key = cond;
                    const char *val = eq + 1;
                    if (strcmp(key, "name") == 0)
                        return (strcmp(val, current_os) == 0) ? 1 : 0;
                    if (strcmp(key, "arch") == 0) {
                        if (strcmp(val, "x86") == 0) return (strcmp(current_arch, "x86") == 0) ? 1 : 0;
                        if (strcmp(val, "x64") == 0) return (strcmp(current_arch, "x64") == 0) ? 1 : 0;
                    }
                }
            }
        }
        return 1;
    }

    if (os.isObject()) {
        QJsonObject osObj = os.toObject();
        QString name = osObj.value(QLatin1String("name")).toString();
        if (!name.isEmpty()) {
            if (name.compare(QLatin1String(current_os), Qt::CaseInsensitive) != 0) return 0;
        }
        QString arch = osObj.value(QLatin1String("arch")).toString();
        if (!arch.isEmpty()) {
            if (arch == QLatin1String("x86") && strcmp(current_arch, "x86") != 0) return 0;
            if (arch == QLatin1String("x64") && strcmp(current_arch, "x64") != 0) return 0;
        }
        return 1;
    }

    return 1;
}

static int feature_matches(const QJsonObject &features) {
    if (features.isEmpty()) return 1;
    for (auto it = features.constBegin(); it != features.constEnd(); ++it) {
        const QString key = it.key();
        const QJsonValue val = it.value();
        bool active = (val.isBool() && val.toBool()) || (val.isDouble() && val.toDouble() != 0);
        if (!active) continue;
        if (key == QLatin1String("is_demo_user") ||
            key == QLatin1String("has_custom_resolution") ||
            key == QLatin1String("has_quick_plays_support") ||
            key.startsWith(QLatin1String("is_quick_play")))
            return 0;
    }
    return 0;
}

int mc_version_evaluate_rules(const QJsonValue &rules_node) {
    if (rules_node.isUndefined()) return 1;

    if (rules_node.isObject()) {
        QJsonObject rule = rules_node.toObject();
        bool allow = rule.value(QLatin1String("action")).toString() == QLatin1String("allow");
        QJsonValue os = rule.value(QLatin1String("os"));
        QJsonValue features = rule.value(QLatin1String("features"));
        if (!os.isUndefined()) {
            if (rule_matches_current_os(os))
                return allow ? 1 : 0;
            return 0;
        }
        if (!features.isUndefined()) {
            if (feature_matches(features.toObject()))
                return allow ? 1 : 0;
            return 0;
        }
        return allow ? 1 : 0;
    }

    if (!rules_node.isArray()) return 0;
    QJsonArray arr = rules_node.toArray();
    int result = 0;
    const int n = arr.size();
    for (int i = 0; i < n; i++) {
        QJsonValue rule_val = arr.at(i);
        if (!rule_val.isObject()) continue;
        QJsonObject rule = rule_val.toObject();
        bool allow = rule.value(QLatin1String("action")).toString() == QLatin1String("allow");
        QJsonValue os = rule.value(QLatin1String("os"));
        QJsonValue features = rule.value(QLatin1String("features"));
        if (!os.isUndefined()) {
            if (rule_matches_current_os(os))
                result = allow ? 1 : 0;
        } else if (!features.isUndefined()) {
            if (feature_matches(features.toObject()))
                result = allow ? 1 : 0;
        } else {
            result = allow ? 1 : 0;
        }
    }
    return result;
}

int mc_version_parse(McVersion *v, const char *json_data) {
    if (!v || !json_data) return 0;
    QJsonParseError err;
    QByteArray input(json_data);
    QJsonDocument doc = QJsonDocument::fromJson(input, &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return 0;
    QJsonObject j = doc.object();
    v->raw_json = j;

    copy_json_string(j.value(QLatin1String("id")), v->id, sizeof(v->id));
    copy_json_string(j.value(QLatin1String("type")), v->type, sizeof(v->type));
    copy_json_string(j.value(QLatin1String("mainClass")), v->main_class, sizeof(v->main_class));
    copy_json_string(j.value(QLatin1String("minecraftArguments")), v->minecraft_arguments, sizeof(v->minecraft_arguments));
    copy_json_string(j.value(QLatin1String("inheritsFrom")), v->inherits_from, sizeof(v->inherits_from));
    copy_json_string(j.value(QLatin1String("jar")), v->jar, sizeof(v->jar));
    copy_json_string(j.value(QLatin1String("assets")), v->assets, sizeof(v->assets));

    QJsonObject ai = j.value(QLatin1String("assetIndex")).toObject();
    if (!ai.isEmpty()) {
        copy_json_string(ai.value(QLatin1String("id")), v->asset_index.id, sizeof(v->asset_index.id));
        copy_json_string(ai.value(QLatin1String("url")), v->asset_index.url, sizeof(v->asset_index.url));
        copy_json_string(ai.value(QLatin1String("sha1")), v->asset_index.sha1, sizeof(v->asset_index.sha1));
        v->asset_index.size = (long)ai.value(QLatin1String("size")).toDouble(0);
        v->asset_index.total_size = (long)ai.value(QLatin1String("totalSize")).toDouble(0);
    }

    QJsonObject jv = j.value(QLatin1String("javaVersion")).toObject();
    if (!jv.isEmpty()) {
        v->java_major_version = (int)jv.value(QLatin1String("majorVersion")).toDouble(0);
        copy_json_string(jv.value(QLatin1String("component")), v->java_component, sizeof(v->java_component));
    }

    QJsonObject dl = j.value(QLatin1String("downloads")).toObject();
    if (!dl.isEmpty()) {
        QJsonObject client = dl.value(QLatin1String("client")).toObject();
        if (!client.isEmpty()) {
            copy_json_string(client.value(QLatin1String("url")), v->client_url, sizeof(v->client_url));
            copy_json_string(client.value(QLatin1String("sha1")), v->client_sha1, sizeof(v->client_sha1));
            v->client_size = (long)client.value(QLatin1String("size")).toDouble(0);
        }
        QJsonObject server = dl.value(QLatin1String("server")).toObject();
        if (!server.isEmpty()) {
            copy_json_string(server.value(QLatin1String("url")), v->server_url, sizeof(v->server_url));
            copy_json_string(server.value(QLatin1String("sha1")), v->server_sha1, sizeof(v->server_sha1));
            v->server_size = (long)server.value(QLatin1String("size")).toDouble(0);
        }
    }

    QJsonObject logcfg = j.value(QLatin1String("logging")).toObject();
    if (!logcfg.isEmpty()) {
        QJsonObject lclient = logcfg.value(QLatin1String("client")).toObject();
        if (!lclient.isEmpty()) {
            QJsonObject file = lclient.value(QLatin1String("file")).toObject();
            if (!file.isEmpty()) {
                copy_json_string(file.value(QLatin1String("url")), v->logging_client_url, sizeof(v->logging_client_url));
                copy_json_string(file.value(QLatin1String("sha1")), v->logging_client_sha1, sizeof(v->logging_client_sha1));
            }
        }
    }

    QJsonValue libs_val = j.value(QLatin1String("libraries"));
    if (libs_val.isArray()) {
        QJsonArray libs = libs_val.toArray();
        const int n = libs.size();
        for (int i = 0; i < n; i++) {
            QJsonValue lib_val = libs.at(i);
            if (lib_val.isObject())
                parse_library(v, lib_val.toObject());
        }
    }

    v->is_loaded = 1;
    return 1;
}

int mc_version_parse_file(McVersion *v, const char *path) {
    if (!v || !path) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0) { fclose(f); return 0; }
    char *data = (char *)malloc((size_t)len + 1);
    if (!data) { fclose(f); return 0; }
    fread(data, 1, (size_t)len, f);
    data[len] = '\0';
    fclose(f);
    int ok = mc_version_parse(v, data);
    free(data);
    return ok;
}

int mc_version_fetch(McVersion *v, const char *url) {
    if (!v || !url) return 0;
    strncpy(v->source_url, url, sizeof(v->source_url) - 1);
    HttpClient client;
    mc_http_init(&client);
    mc_http_set_timeout(&client, 30000);
    mc_info("Fetching version JSON: %s", url);
    McHttpResponse *resp = mc_http_get(&client, url);
    if (!resp || !resp->success || !resp->data) {
        mc_error("Failed to fetch version JSON from %s", url);
        if (resp) mc_http_response_free(resp);
        return 0;
    }
    int ok = mc_version_parse(v, resp->data);
    mc_http_response_free(resp);
    return ok;
}

int mc_version_fetch_by_id(McVersion *v, const char *version_id) {
    return mc_version_fetch_by_id_mirror(v, version_id, NULL);
}

int mc_version_fetch_by_id_mirror(McVersion *v, const char *version_id, const char *mirror_type) {
    if (!v || !version_id) return 0;
    McManifest *manifest = (McManifest *)malloc(sizeof(McManifest));
    if (!manifest) return 0;
    memset(manifest, 0, sizeof(McManifest));
    if (!mc_manifest_fetch_mirror(manifest, 0, mirror_type)) { free(manifest); return 0; }
    McVersionEntry entry;
    if (!mc_manifest_find(manifest, version_id, &entry)) {
        free(manifest);
        mc_error("Version '%s' not found in manifest", version_id);
        return 0;
    }
    free(manifest);
    if (mirror_type && strcmp(mirror_type, "mojang") != 0) {
        char translated[512];
        if (mc_download_translate_mojang_url(entry.url, translated, sizeof(translated), mirror_type)) {
            strncpy(entry.url, translated, sizeof(entry.url) - 1);
        }
    }
    return mc_version_fetch(v, entry.url);
}

void mc_version_free(McVersion *v) {
    if (!v) return;
    v->raw_json = QJsonObject();
    v->is_loaded = 0;
}

static char g_platform[16] = "";
static char g_arch[16] = "";

const char *mc_platform_get(void) {
    if (!g_platform[0]) {
#ifdef _WIN32
        strcpy(g_platform, "windows");
#elif defined(__APPLE__)
        strcpy(g_platform, "osx");
#else
        strcpy(g_platform, "linux");
#endif
    }
    return g_platform;
}

void mc_platform_set(const char *platform) {
    if (platform)
        strncpy(g_platform, platform, sizeof(g_platform) - 1);
}

const char *mc_platform_arch_get(void) {
    if (!g_arch[0]) {
#ifdef _WIN64
        strcpy(g_arch, "x64");
#elif defined(_WIN32)
        strcpy(g_arch, "x86");
#elif defined(__x86_64__) || defined(__amd64__)
        strcpy(g_arch, "x64");
#elif defined(__aarch64__) || defined(__arm64__)
        strcpy(g_arch, "arm64");
#elif defined(__arm__)
        strcpy(g_arch, "arm32");
#else
        strcpy(g_arch, "x64");
#endif
    }
    return g_arch;
}

void mc_platform_arch_set(const char *arch) {
    if (arch)
        strncpy(g_arch, arch, sizeof(g_arch) - 1);
}

// Map our platform+arch to an Eclipse Adoptium release name:
//   linux-x64     -> linux_x64
//   linux-arm64   -> linux_aarch64
//   osx-x64       -> mac_x64
//   osx-arm64     -> mac_aarch64
//   windows-x64   -> windows_x64
//   windows-arm64 -> windows_aarch64
void mc_platform_adoptium_name(char *out, size_t out_size) {
    const char *plat = mc_platform_get();
    const char *arch = mc_platform_arch_get();
    if (strcmp(arch, "arm64") == 0) {
        if (strcmp(plat, "linux") == 0)
            snprintf(out, out_size, "linux_aarch64");
        else if (strcmp(plat, "osx") == 0)
            snprintf(out, out_size, "mac_aarch64");
        else if (strcmp(plat, "windows") == 0)
            snprintf(out, out_size, "windows_aarch64");
        else
            snprintf(out, out_size, "%s_aarch64", plat);
    } else {
        if (strcmp(plat, "osx") == 0)
            snprintf(out, out_size, "mac_x64");
        else
            snprintf(out, out_size, "%s_x64", plat);
    }
}

// Return Adoptium-style arch string for the current architecture.
const char *mc_arch_adoptium(const char *arch) {
    if (!arch || !*arch) arch = mc_platform_arch_get();
    if (strcmp(arch, "arm64") == 0) return "aarch64";
    if (strcmp(arch, "x86") == 0)   return "x86_32";
    return "x64";
}
