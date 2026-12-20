/*
 * MIT License
 *
 * Copyright (c) 2026 fuqicn
 *
 * SPDX-License-Identifier: MIT
 */
#include "mc_manifest.h"
#include "mc_http.h"
#include "mc_download.h"
#include "mc_path.h"
#include "mc_str.h"
#include "mc_log.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string>

#define MOJANG_MANIFEST_URL "https://piston-meta.mojang.com/mc/game/version_manifest_v2.json"
#define BMCLAPI_MANIFEST_URL "https://bmclapi2.bangbang93.com/mc/game/version_manifest_v2.json"
#define MCBBS_MANIFEST_URL "https://download.mcbbs.net/mc/game/version_manifest_v2.json"

const char *mc_manifest_url_for_mirror(const char *mirror_type) {
    if (!mirror_type || strcmp(mirror_type, "mojang") == 0 || strcmp(mirror_type, "auto") == 0)
        return MOJANG_MANIFEST_URL;
    if (strcmp(mirror_type, "bmclapi") == 0)
        return BMCLAPI_MANIFEST_URL;
    if (strcmp(mirror_type, "mcbbs") == 0)
        return MCBBS_MANIFEST_URL;
    return mirror_type;
}

static int manifest_cache_path(char *out, size_t size, int ensure_dir) {
    char appdir[MC_PATH_MAX];
    if (!mc_path_appdata(appdir, sizeof(appdir))) return 0;
    if (ensure_dir) mc_path_mkdir_p(appdir);
    return mc_path_join(appdir, "version_manifest.json", out, (int)size);
}

static long long parse_mojang_time(const char *s) {
    if (!s || !*s) return 0;
    struct tm tm = {};
    int tz_h = 0, tz_m = 0;
    char tz_sign = '+';
    int n = sscanf(s, "%d-%d-%dT%d:%d:%d%c%d:%d",
                   &tm.tm_year, &tm.tm_mon, &tm.tm_mday,
                   &tm.tm_hour, &tm.tm_min, &tm.tm_sec,
                   &tz_sign, &tz_h, &tz_m);
    if (n < 6) return 0;
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    tm.tm_isdst = 0;
    long long t = (long long)mktime(&tm);
    if (t == -1) return 0;
    if (n >= 7) {
        if (tz_sign == '+') t -= (tz_h * 3600LL + tz_m * 60LL);
        else if (tz_sign == '-') t += (tz_h * 3600LL + tz_m * 60LL);
    }
    return t;
}

// ---- Minimal streaming JSON parser for the version manifest ----
// The manifest is a large, regular JSON document; parsing it with a purpose
// built scanner avoids constructing thousands of QJsonObject/QString values.

namespace {

struct JsonScan {
    const char *p;
    const char *end;

    void ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    }

    static void put_utf8(char *dst, size_t cap, size_t &len, unsigned int cp) {
        char tmp[4];
        size_t n = 0;
        if (cp <= 0x7f) {
            tmp[n++] = (char)cp;
        } else if (cp <= 0x7ff) {
            tmp[n++] = (char)(0xc0 | (cp >> 6));
            tmp[n++] = (char)(0x80 | (cp & 0x3f));
        } else if (cp <= 0xffff) {
            tmp[n++] = (char)(0xe0 | (cp >> 12));
            tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3f));
            tmp[n++] = (char)(0x80 | (cp & 0x3f));
        } else {
            tmp[n++] = (char)(0xf0 | (cp >> 18));
            tmp[n++] = (char)(0x80 | ((cp >> 12) & 0x3f));
            tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3f));
            tmp[n++] = (char)(0x80 | (cp & 0x3f));
        }
        for (size_t i = 0; i < n && dst != nullptr; i++)
            if (len + 1 < cap) dst[len++] = tmp[i];
    }

    static int hex4(const char *s, unsigned int &v) {
        v = 0;
        for (int i = 0; i < 4; i++) {
            char c = s[i];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned)(c - 'A' + 10);
            else return 0;
        }
        return 1;
    }

    // Parse a JSON string. If dst != nullptr, the decoded value is written to
    // it (truncated to cap-1 bytes, always NUL terminated). `complete` is set
    // false when the value did not fit into dst.
    bool string(char *dst, size_t cap, bool *complete = nullptr) {
        if (p >= end || *p != '"') return false;
        if (dst && cap) dst[0] = '\0';
        size_t len = 0;
        bool full = true;
        p++;
        while (p < end) {
            unsigned char c = (unsigned char)*p++;
            if (c == '"') {
                if (dst && cap) dst[len] = '\0';
                if (complete) *complete = full;
                return true;
            }
            if (c == '\\') {
                if (p >= end) return false;
                char e = *p++;
                char out = 0;
                switch (e) {
                    case '"': out = '"'; break;
                    case '\\': out = '\\'; break;
                    case '/': out = '/'; break;
                    case 'b': out = '\b'; break;
                    case 'f': out = '\f'; break;
                    case 'n': out = '\n'; break;
                    case 'r': out = '\r'; break;
                    case 't': out = '\t'; break;
                    case 'u': {
                        if (end - p < 4) return false;
                        unsigned int cp = 0;
                        if (!hex4(p, cp)) return false;
                        p += 4;
                        if (cp >= 0xd800 && cp <= 0xdbff && end - p >= 6 &&
                            p[0] == '\\' && p[1] == 'u') {
                            unsigned int lo = 0;
                            if (hex4(p + 2, lo) && lo >= 0xdc00 && lo <= 0xdfff) {
                                p += 6;
                                cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                            }
                        }
                        if (dst) {
                            size_t before = len;
                            put_utf8(dst, cap, len, cp);
                            if (cap && len == cap - 1 && before == len) full = false;
                        }
                        continue;
                    }
                    default: return false;
                }
                if (dst) {
                    if (len + 1 < cap) dst[len++] = out;
                    else full = false;
                }
            } else if (c < 0x20) {
                return false;
            } else {
                if (dst) {
                    if (len + 1 < cap) dst[len++] = (char)c;
                    else full = false;
                }
            }
        }
        return false;
    }

    bool number() {
        if (p >= end) return false;
        if (*p == '-') p++;
        if (p >= end) return false;
        if (*p == '0') {
            p++;
        } else if (*p >= '1' && *p <= '9') {
            while (p < end && *p >= '0' && *p <= '9') p++;
        } else {
            return false;
        }
        if (p < end && *p == '.') {
            p++;
            if (p >= end || *p < '0' || *p > '9') return false;
            while (p < end && *p >= '0' && *p <= '9') p++;
        }
        if (p < end && (*p == 'e' || *p == 'E')) {
            p++;
            if (p < end && (*p == '+' || *p == '-')) p++;
            if (p >= end || *p < '0' || *p > '9') return false;
            while (p < end && *p >= '0' && *p <= '9') p++;
        }
        return true;
    }

    bool skip_value(int depth = 0) {
        if (depth > 512) return false;
        ws();
        if (p >= end) return false;
        char c = *p;
        if (c == '"') return string(nullptr, 0);
        if (c == '{') {
            p++;
            ws();
            if (p < end && *p == '}') { p++; return true; }
            for (;;) {
                ws();
                if (!string(nullptr, 0)) return false;
                ws();
                if (p >= end || *p != ':') return false;
                p++;
                if (!skip_value(depth + 1)) return false;
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == '}') { p++; return true; }
                return false;
            }
        }
        if (c == '[') {
            p++;
            ws();
            if (p < end && *p == ']') { p++; return true; }
            for (;;) {
                if (!skip_value(depth + 1)) return false;
                ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == ']') { p++; return true; }
                return false;
            }
        }
        if (c == 't') {
            if (end - p >= 4 && memcmp(p, "true", 4) == 0) { p += 4; return true; }
            return false;
        }
        if (c == 'f') {
            if (end - p >= 5 && memcmp(p, "false", 5) == 0) { p += 5; return true; }
            return false;
        }
        if (c == 'n') {
            if (end - p >= 4 && memcmp(p, "null", 4) == 0) { p += 4; return true; }
            return false;
        }
        return number();
    }
};

}

static int parse_manifest(const char *data, McManifest *m) {
    if (!data || !m) return 0;
    JsonScan r{data, data + strlen(data)};
    r.ws();
    if (r.p >= r.end || *r.p != '{') return 0;

    char latest_rel[64] = "";
    char latest_snap[64] = "";
    char obj_rel[64] = "";
    char obj_snap[64] = "";
    int seen_versions = 0;
    int versions_nonempty = 0;

    r.p++;
    r.ws();
    if (r.p < r.end && *r.p == '}') {
        return 0;
    }
    for (;;) {
        r.ws();
        char key[64];
        bool key_full = true;
        if (!r.string(key, sizeof(key), &key_full)) return 0;
        r.ws();
        if (r.p >= r.end || *r.p != ':') return 0;
        r.p++;
        r.ws();
        if (!key_full) {
            if (!r.skip_value()) return 0;
        } else if (strcmp(key, "latest") == 0) {
            if (r.p < r.end && *r.p == '{') {
                r.p++;
                r.ws();
                if (r.p < r.end && *r.p == '}') {
                    r.p++;
                } else {
                    for (;;) {
                        r.ws();
                        char lk[32];
                        bool lk_full = true;
                        if (!r.string(lk, sizeof(lk), &lk_full)) return 0;
                        r.ws();
                        if (r.p >= r.end || *r.p != ':') return 0;
                        r.p++;
                        r.ws();
                        if (lk_full && strcmp(lk, "release") == 0) {
                            if (r.p < r.end && *r.p == '"') {
                                if (!r.string(obj_rel, sizeof(obj_rel))) return 0;
                            } else {
                                obj_rel[0] = '\0';
                                if (!r.skip_value()) return 0;
                            }
                        } else if (lk_full && strcmp(lk, "snapshot") == 0) {
                            if (r.p < r.end && *r.p == '"') {
                                if (!r.string(obj_snap, sizeof(obj_snap))) return 0;
                            } else {
                                obj_snap[0] = '\0';
                                if (!r.skip_value()) return 0;
                            }
                        } else {
                            if (!r.skip_value()) return 0;
                        }
                        r.ws();
                        if (r.p < r.end && *r.p == ',') { r.p++; continue; }
                        if (r.p < r.end && *r.p == '}') { r.p++; break; }
                        return 0;
                    }
                }
            } else {
                if (!r.skip_value()) return 0;
            }
        } else if (strcmp(key, "latest.release") == 0) {
            if (r.p < r.end && *r.p == '"') {
                if (!r.string(latest_rel, sizeof(latest_rel))) return 0;
            } else {
                latest_rel[0] = '\0';
                if (!r.skip_value()) return 0;
            }
        } else if (strcmp(key, "latest.snapshot") == 0) {
            if (r.p < r.end && *r.p == '"') {
                if (!r.string(latest_snap, sizeof(latest_snap))) return 0;
            } else {
                latest_snap[0] = '\0';
                if (!r.skip_value()) return 0;
            }
        } else if (strcmp(key, "versions") == 0) {
            seen_versions = 1;
            if (r.p < r.end && *r.p == '[') {
                r.p++;
                m->count = 0;
                r.ws();
                if (r.p < r.end && *r.p == ']') {
                    r.p++;
                } else {
                    for (;;) {
                        versions_nonempty = 1;
                        r.ws();
                        if (r.p < r.end && *r.p == '{') {
                            r.p++;
                            r.ws();
                            McVersionEntry *e = nullptr;
                            int has_member = 0;
                            if (r.p < r.end && *r.p == '}') {
                                r.p++;
                            } else {
                                if (m->count < MC_MANIFEST_MAX_VERSIONS) {
                                    e = &m->entries[m->count];
                                    memset(e, 0, sizeof(*e));
                                }
                                for (;;) {
                                    has_member = 1;
                                    r.ws();
                                    char vk[32];
                                    bool vk_full = true;
                                    if (!r.string(vk, sizeof(vk), &vk_full)) return 0;
                                    r.ws();
                                    if (r.p >= r.end || *r.p != ':') return 0;
                                    r.p++;
                                    r.ws();
                                    if (e && vk_full && strcmp(vk, "id") == 0) {
                                        if (r.p < r.end && *r.p == '"') { if (!r.string(e->id, sizeof(e->id))) return 0; }
                                        else { e->id[0] = '\0'; if (!r.skip_value()) return 0; }
                                    } else if (e && vk_full && strcmp(vk, "type") == 0) {
                                        if (r.p < r.end && *r.p == '"') { if (!r.string(e->type, sizeof(e->type))) return 0; }
                                        else { e->type[0] = '\0'; if (!r.skip_value()) return 0; }
                                    } else if (e && vk_full && strcmp(vk, "url") == 0) {
                                        if (r.p < r.end && *r.p == '"') { if (!r.string(e->url, sizeof(e->url))) return 0; }
                                        else { e->url[0] = '\0'; if (!r.skip_value()) return 0; }
                                    } else if (e && vk_full && strcmp(vk, "sha1") == 0) {
                                        if (r.p < r.end && *r.p == '"') { if (!r.string(e->sha1, sizeof(e->sha1))) return 0; }
                                        else { e->sha1[0] = '\0'; if (!r.skip_value()) return 0; }
                                    } else if (e && vk_full && (strcmp(vk, "releaseTime") == 0 || strcmp(vk, "time") == 0)) {
                                        char tbuf[64] = "";
                                        if (r.p < r.end && *r.p == '"') { if (!r.string(tbuf, sizeof(tbuf))) return 0; }
                                        else { if (!r.skip_value()) return 0; }
                                        long long t = parse_mojang_time(tbuf);
                                        if (vk[0] == 'r') e->release_time = t;
                                        else e->modified_time = t;
                                    } else {
                                        if (!r.skip_value()) return 0;
                                    }
                                    r.ws();
                                    if (r.p < r.end && *r.p == ',') { r.p++; continue; }
                                    if (r.p < r.end && *r.p == '}') { r.p++; break; }
                                    return 0;
                                }
                                if (e && has_member) m->count++;
                            }
                        } else {
                            if (!r.skip_value()) return 0;
                        }
                        r.ws();
                        if (r.p < r.end && *r.p == ',') { r.p++; continue; }
                        if (r.p < r.end && *r.p == ']') { r.p++; break; }
                        return 0;
                    }
                }
            } else {
                if (!r.skip_value()) return 0;
            }
        } else {
            if (!r.skip_value()) return 0;
        }
        r.ws();
        if (r.p < r.end && *r.p == ',') { r.p++; continue; }
        if (r.p < r.end && *r.p == '}') { r.p++; break; }
        return 0;
    }
    r.ws();
    if (r.p != r.end) return 0;

    if (!seen_versions || !versions_nonempty) return 0;
    if (latest_rel[0]) strncpy(m->latest_release, latest_rel, sizeof(m->latest_release) - 1);
    if (latest_snap[0]) strncpy(m->latest_snapshot, latest_snap, sizeof(m->latest_snapshot) - 1);
    if (obj_rel[0]) strncpy(m->latest_release, obj_rel, sizeof(m->latest_release) - 1);
    if (obj_snap[0]) strncpy(m->latest_snapshot, obj_snap, sizeof(m->latest_snapshot) - 1);
    m->latest_release[sizeof(m->latest_release) - 1] = '\0';
    m->latest_snapshot[sizeof(m->latest_snapshot) - 1] = '\0';
    m->fetch_time = (long)time(nullptr);
    return 1;
}

int mc_manifest_fetch(McManifest *m, int force_refresh) {
    return mc_manifest_fetch_mirror(m, force_refresh, nullptr);
}

int mc_manifest_fetch_mirror(McManifest *m, int force_refresh, const char *mirror_type) {
    if (!m) return 0;
    if (!force_refresh && mc_manifest_load_cache(m) && m->count > 0) {
        mc_info("Loaded manifest from cache (%d versions)", m->count);
        return 1;
    }

    const char *resolved = mirror_type;
    char resolved_buf[64];
    if (!mirror_type || !mirror_type[0] || strcmp(mirror_type, "auto") == 0) {
        const char *eff = mc_download_effective_mirror();
        strncpy(resolved_buf, eff, sizeof(resolved_buf) - 1);
        resolved_buf[sizeof(resolved_buf) - 1] = '\0';
        resolved = resolved_buf;
    }

    const char *primary_url = mc_manifest_url_for_mirror(resolved);
    const char *mirrors[] = {
        MOJANG_MANIFEST_URL,
        BMCLAPI_MANIFEST_URL,
        MCBBS_MANIFEST_URL
    };
    int nm = 3;

    HttpClient client;
    mc_http_init(&client);
    mc_http_set_timeout(&client, 30000);

    int ok = 0;
    mc_info("Fetching manifest: %s", primary_url);
    McHttpResponse *resp = mc_http_get(&client, primary_url);
    if (resp && resp->success && resp->data) {
        ok = parse_manifest(resp->data, m);
        if (ok) mc_info("Fetched manifest: %d versions", m->count);
        else mc_warn("Failed to parse manifest");
    }
    if (resp) mc_http_response_free(resp);

    if (!ok) {
        for (int i = 0; i < nm; i++) {
            if (strcmp(mirrors[i], primary_url) == 0) continue;
            mc_info("Trying mirror: %s", mirrors[i]);
            resp = mc_http_get(&client, mirrors[i]);
            if (resp && resp->success && resp->data) {
                ok = parse_manifest(resp->data, m);
                if (ok) { mc_info("Fetched manifest: %d versions", m->count); break; }
            }
            if (resp) mc_http_response_free(resp);
        }
    }

    if (ok) {
        mc_manifest_save_cache(m);
        return 1;
    }
    mc_error("Failed to fetch version manifest from all sources");
    return 0;
}

int mc_manifest_load_cache(McManifest *m) {
    if (!m) return 0;
    char path[MC_PATH_MAX];
    if (!manifest_cache_path(path, sizeof(path), 0)) return 0;
    if (!mc_path_exists(path)) {
        // Older builds accidentally looked one directory above the app data
        // folder; accept that cache if the proper one is not present.
        char appdir[MC_PATH_MAX];
        if (mc_path_appdata(appdir, sizeof(appdir))) {
            char parent[MC_PATH_MAX];
            if (mc_path_dirname(appdir, parent, sizeof(parent)) && parent[0] &&
                strcmp(parent, appdir) != 0) {
                char legacy[MC_PATH_MAX];
                if (mc_path_join(parent, "version_manifest.json", legacy, sizeof(legacy)) &&
                    mc_path_exists(legacy))
                    strncpy(path, legacy, sizeof(path) - 1);
            }
        }
    }
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (len <= 0) { fclose(f); return 0; }
    char *data = (char *)malloc((size_t)len + 1);
    if (!data) { fclose(f); return 0; }
    size_t got = fread(data, 1, (size_t)len, f);
    data[got] = '\0';
    fclose(f);
    int ok = (got > 0) ? parse_manifest(data, m) : 0;
    free(data);
    return ok;
}

static void json_escape_append(std::string &out, const char *s) {
    if (!s) { out += "null"; return; }
    out.push_back('"');
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        unsigned char c = *p;
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            case '\r': out += "\\r"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            default:
                if (c < 0x20) {
                    char buf[8];
                    snprintf(buf, sizeof(buf), "\\u%04x", c);
                    out += buf;
                } else {
                    out.push_back((char)c);
                }
                break;
        }
    }
    out.push_back('"');
}

int mc_manifest_save_cache(const McManifest *m) {
    if (!m || m->count == 0) return 0;
    char path[MC_PATH_MAX];
    if (!manifest_cache_path(path, sizeof(path), 1)) return 0;

    std::string out;
    out.reserve(256 + (size_t)m->count * 192);
    out += "{\n    \"latest\": {\n        \"release\": ";
    json_escape_append(out, m->latest_release);
    out += ",\n        \"snapshot\": ";
    json_escape_append(out, m->latest_snapshot);
    out += "\n    },\n    \"versions\": [\n";
    for (int i = 0; i < m->count; i++) {
        const McVersionEntry &e = m->entries[i];
        if (i) out += ",\n";
        out += "        {\n            \"id\": ";
        json_escape_append(out, e.id);
        out += ",\n            \"type\": ";
        json_escape_append(out, e.type);
        out += ",\n            \"url\": ";
        json_escape_append(out, e.url);
        out += ",\n            \"sha1\": ";
        json_escape_append(out, e.sha1);
        out += ",\n            \"releaseTime\": ";
        time_t rt = (time_t)e.release_time;
        struct tm rtm_buf;
#ifdef _WIN32
        struct tm *rtm = localtime_s(&rtm_buf, &rt) == 0 ? &rtm_buf : nullptr;
#else
        struct tm *rtm = localtime_r(&rt, &rtm_buf);
#endif
        if (rtm) {
            char tbuf[32];
            strftime(tbuf, sizeof(tbuf), "\"%Y-%m-%dT%H:%M:%S+00:00\"", rtm);
            out += tbuf;
        } else {
            out += "null";
        }
        out += ",\n            \"time\": ";
        time_t mt = (time_t)e.modified_time;
        struct tm mtm_buf;
#ifdef _WIN32
        struct tm *mtm = localtime_s(&mtm_buf, &mt) == 0 ? &mtm_buf : nullptr;
#else
        struct tm *mtm = localtime_r(&mt, &mtm_buf);
#endif
        if (mtm) {
            char tbuf[32];
            strftime(tbuf, sizeof(tbuf), "\"%Y-%m-%dT%H:%M:%S+00:00\"", mtm);
            out += tbuf;
        } else {
            out += "null";
        }
        out += "\n        }";
    }
    out += "\n    ]\n}\n";

    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    size_t written = fwrite(out.data(), 1, out.size(), f);
    fclose(f);
    return written == out.size();
}

static inline int ascii_ieq(const char *a, const char *b) {
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a++;
        unsigned char cb = (unsigned char)*b++;
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return 0;
    }
    return *a == *b;
}

int mc_manifest_find(const McManifest *m, const char *id, McVersionEntry *out) {
    if (!m || !id || !out) return 0;
    for (int i = 0; i < m->count; i++) {
        if (ascii_ieq(m->entries[i].id, id)) {
            *out = m->entries[i];
            return 1;
        }
    }
    return 0;
}

int mc_manifest_search(const McManifest *m, const char *query, McVersionEntry *results, int max_results) {
    if (!m || !query || !results || max_results <= 0) return 0;
    int found = 0;
    for (int i = 0; i < m->count && found < max_results; i++) {
        if (mc_strwildcard(m->entries[i].id, query) ||
            mc_strcontains(m->entries[i].id, query)) {
            results[found++] = m->entries[i];
        }
    }
    return found;
}
