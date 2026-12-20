/*
 * MIT License
 *
 * Copyright (c) 2026 fuqicn
 *
 * SPDX-License-Identifier: MIT
 */
#include "mc_i18n.h"
#include "mc_path.h"
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <string>
#include <vector>
#include <utility>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

static char g_lang[16] = "";
static int g_loaded = 0;
static std::vector<std::string> g_keys;
static std::vector<std::string> g_vals;
static std::vector<int> g_slots; // open-addressed hash table of indices (-1 empty)
static size_t g_mask = 0;

static unsigned int hash_key(const char *s, size_t len) {
    // FNV-1a 32-bit
    unsigned int h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h ^= (unsigned char)s[i];
        h *= 16777619u;
    }
    return h ? h : 1;
}

static const char *detect_system_lang(void) {
    static char buf[16] = {0};
    if (buf[0]) return buf;
    std::string lang;
#ifdef _WIN32
    wchar_t wlang[LOCALE_NAME_MAX_LENGTH];
    int n = GetUserDefaultLocaleName(wlang, LOCALE_NAME_MAX_LENGTH);
    if (n > 0) {
        char tmp[LOCALE_NAME_MAX_LENGTH * 4];
        int len = WideCharToMultiByte(CP_UTF8, 0, wlang, n - 1, tmp, sizeof(tmp), nullptr, nullptr);
        if (len > 0) {
            for (int i = 0; i < len && tmp[i] != '-' && tmp[i] != '_'; i++)
                lang.push_back((char)tolower((unsigned char)tmp[i]));
        }
    }
#else
    const char *env = getenv("LC_ALL");
    if (!env || !*env) env = getenv("LC_MESSAGES");
    if (!env || !*env) env = getenv("LANG");
    if (env && *env) {
        for (const char *p = env; *p && *p != '.' && *p != '@' && *p != '-' && *p != '_'; p++)
            lang.push_back((char)tolower((unsigned char)*p));
    }
#endif
    if (lang.empty() || lang == "c" || lang == "posix") lang = "en";
    strncpy(buf, lang.c_str(), sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';
    return buf;
}

// ---- minimal JSON parser for the flat translation tables ----

namespace {

struct JsonReader {
    const char *p;
    const char *end;

    void skip_ws() {
        while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    }

    static void append_utf8(std::string &out, unsigned int cp) {
        if (cp <= 0x7f) {
            out.push_back((char)cp);
        } else if (cp <= 0x7ff) {
            out.push_back((char)(0xc0 | (cp >> 6)));
            out.push_back((char)(0x80 | (cp & 0x3f)));
        } else if (cp <= 0xffff) {
            out.push_back((char)(0xe0 | (cp >> 12)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3f)));
            out.push_back((char)(0x80 | (cp & 0x3f)));
        } else {
            out.push_back((char)(0xf0 | (cp >> 18)));
            out.push_back((char)(0x80 | ((cp >> 12) & 0x3f)));
            out.push_back((char)(0x80 | ((cp >> 6) & 0x3f)));
            out.push_back((char)(0x80 | (cp & 0x3f)));
        }
    }

    static int hex4(const char *s, unsigned int &v) {
        v = 0;
        for (int i = 0; i < 4; i++) {
            char c = s[i];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= (unsigned int)(c - '0');
            else if (c >= 'a' && c <= 'f') v |= (unsigned int)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F') v |= (unsigned int)(c - 'A' + 10);
            else return 0;
        }
        return 1;
    }

    bool parse_string(std::string &out) {
        if (p >= end || *p != '"') return false;
        p++;
        out.clear();
        while (p < end) {
            unsigned char c = (unsigned char)*p++;
            if (c == '"') return true;
            if (c == '\\') {
                if (p >= end) return false;
                char e = *p++;
                switch (e) {
                    case '"': out.push_back('"'); break;
                    case '\\': out.push_back('\\'); break;
                    case '/': out.push_back('/'); break;
                    case 'b': out.push_back('\b'); break;
                    case 'f': out.push_back('\f'); break;
                    case 'n': out.push_back('\n'); break;
                    case 'r': out.push_back('\r'); break;
                    case 't': out.push_back('\t'); break;
                    case 'u': {
                        if (end - p < 4) return false;
                        unsigned int cp = 0;
                        if (!hex4(p, cp)) return false;
                        p += 4;
                        if (cp >= 0xd800 && cp <= 0xdbff && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                            unsigned int lo = 0;
                            if (hex4(p + 2, lo) && lo >= 0xdc00 && lo <= 0xdfff) {
                                p += 6;
                                cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                            }
                        }
                        append_utf8(out, cp);
                        break;
                    }
                    default: return false;
                }
            } else {
                out.push_back((char)c);
            }
        }
        return false;
    }

    bool skip_value() {
        skip_ws();
        if (p >= end) return false;
        if (*p == '"') {
            std::string tmp;
            return parse_string(tmp);
        }
        if (*p == '{') {
            p++;
            skip_ws();
            if (p < end && *p == '}') { p++; return true; }
            for (;;) {
                skip_ws();
                std::string k;
                if (!parse_string(k)) return false;
                skip_ws();
                if (p >= end || *p != ':') return false;
                p++;
                if (!skip_value()) return false;
                skip_ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == '}') { p++; return true; }
                return false;
            }
        }
        if (*p == '[') {
            p++;
            skip_ws();
            if (p < end && *p == ']') { p++; return true; }
            for (;;) {
                if (!skip_value()) return false;
                skip_ws();
                if (p < end && *p == ',') { p++; continue; }
                if (p < end && *p == ']') { p++; return true; }
                return false;
            }
        }
        // number / true / false / null
        while (p < end && *p != ',' && *p != '}' && *p != ']' &&
               *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r') p++;
        return true;
    }
};

static bool parse_lang_data(const char *data, size_t len, std::vector<std::string> &keys,
                            std::vector<std::string> &vals) {
    JsonReader r{data, data + len};
    r.skip_ws();
    if (r.p >= r.end || *r.p != '{') return false;
    r.p++;
    r.skip_ws();
    if (r.p < r.end && *r.p == '}') return true;
    for (;;) {
        r.skip_ws();
        std::string key;
        if (!r.parse_string(key)) return false;
        r.skip_ws();
        if (r.p >= r.end || *r.p != ':') return false;
        r.p++;
        r.skip_ws();
        if (r.p < r.end && *r.p == '"') {
            std::string val;
            if (!r.parse_string(val)) return false;
            keys.push_back(std::move(key));
            vals.push_back(std::move(val));
        } else {
            if (!r.skip_value()) return false;
        }
        r.skip_ws();
        if (r.p < r.end && *r.p == ',') { r.p++; continue; }
        if (r.p < r.end && *r.p == '}') { r.p++; return true; }
        return false;
    }
}

} // namespace

static bool load_file(const char *path, std::vector<std::string> &keys, std::vector<std::string> &vals) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return false; }
    std::string data;
    data.resize((size_t)sz);
    size_t got = fread(&data[0], 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) return false;
    return parse_lang_data(data.data(), data.size(), keys, vals);
}

static const char *lang_file_path(const char *lang, char *path, size_t path_size) {
    char exe_dir[MC_PATH_MAX];
    if (mc_path_exe_dir(exe_dir, sizeof(exe_dir)) && exe_dir[0]) {
        snprintf(path, path_size, "%s/lang/%s.json", exe_dir, lang);
        FILE *f = fopen(path, "rb");
        if (f) { fclose(f); return path; }
    }
    snprintf(path, path_size, "lang/%s.json", lang);
    return path;
}

static void build_table() {
    g_slots.clear();
    g_mask = 0;
    if (g_keys.empty()) return;
    size_t cap = 16;
    while (cap < g_keys.size() * 2 + 1) cap <<= 1;
    g_slots.assign(cap, -1);
    g_mask = cap - 1;
    for (size_t i = 0; i < g_keys.size(); i++) {
        unsigned int h = hash_key(g_keys[i].data(), g_keys[i].size());
        size_t slot = h & g_mask;
        while (g_slots[slot] != -1) slot = (slot + 1) & g_mask;
        g_slots[slot] = (int)i;
    }
}

static void ensure_loaded() {
    if (g_loaded) return;
    g_loaded = 1;
    g_keys.clear();
    g_vals.clear();
    const char *lang = g_lang[0] ? g_lang : detect_system_lang();
    char path[1024];
    lang_file_path(lang, path, sizeof(path));
    if (!load_file(path, g_keys, g_vals)) {
        g_keys.clear();
        g_vals.clear();
        lang_file_path("en", path, sizeof(path));
        load_file(path, g_keys, g_vals);
    }
    build_table();
}

void mc_i18n_set(const char *lang) {
    g_keys.clear();
    g_vals.clear();
    g_slots.clear();
    g_mask = 0;
    g_loaded = 0;
    if (lang) {
        strncpy(g_lang, lang, sizeof(g_lang) - 1);
        g_lang[sizeof(g_lang) - 1] = '\0';
    } else {
        g_lang[0] = '\0';
    }
}

const char *mc_i18n(const char *key) {
    if (!key) return "";
    if (!g_loaded) ensure_loaded();
    if (!g_slots.empty()) {
        size_t len = strlen(key);
        unsigned int h = hash_key(key, len);
        size_t slot = h & g_mask;
        for (;;) {
            int idx = g_slots[slot];
            if (idx < 0) break;
            if (g_keys[(size_t)idx].size() == len &&
                memcmp(g_keys[(size_t)idx].data(), key, len) == 0) {
                return g_vals[(size_t)idx].c_str();
            }
            slot = (slot + 1) & g_mask;
        }
    }
    return key;
}
