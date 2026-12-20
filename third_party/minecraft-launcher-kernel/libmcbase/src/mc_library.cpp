/*
 * MIT License
 *
 * Copyright (c) 2026 fuqicn
 *
 * SPDX-License-Identifier: MIT
 */
#include "mc_library.h"
#include "mc_str.h"
#include "mc_version.h"
#include <cstring>
#include <cstdio>

namespace {

struct MavenParts {
    const char *group;
    size_t group_len;
    const char *artifact;
    size_t artifact_len;
    const char *version;
    size_t version_len;
    const char *classifier;
    size_t classifier_len;
    int count;
};

static MavenParts parse_maven(const char *name) {
    MavenParts mp = {};
    if (!name) return mp;
    const char *c1 = strchr(name, ':');
    if (!c1) { mp.count = 1; return mp; }
    const char *c2 = strchr(c1 + 1, ':');
    if (!c2) { mp.count = 2; return mp; }
    const char *c3 = strchr(c2 + 1, ':');
    const char *c4 = c3 ? strchr(c3 + 1, ':') : nullptr;
    mp.group = name;
    mp.group_len = (size_t)(c1 - name);
    mp.artifact = c1 + 1;
    mp.artifact_len = (size_t)(c2 - (c1 + 1));
    mp.version = c2 + 1;
    mp.version_len = (size_t)((c3 ? c3 : name + strlen(name)) - (c2 + 1));
    if (c3) {
        mp.classifier = c3 + 1;
        mp.classifier_len = (size_t)((c4 ? c4 : name + strlen(name)) - (c3 + 1));
        mp.count = c4 ? 4 : 4; // exact count beyond 4 is not used
    } else {
        mp.count = 3;
    }
    return mp;
}

static void append_bounded(char *out, size_t out_size, size_t &pos, const char *s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        if (pos + 1 < out_size) out[pos] = s[i];
        pos++;
    }
}

static void append_bounded_ch(char *out, size_t out_size, size_t &pos, char c) {
    if (pos + 1 < out_size) out[pos] = c;
    pos++;
}

static void finish_bounded(char *out, size_t out_size, size_t pos) {
    if (out_size == 0) return;
    out[pos < out_size - 1 ? pos : out_size - 1] = '\0';
}

static void maven_to_path(const char *name, char *out, size_t out_size, int with_classifier, const char *classifier) {
    if (!out || out_size == 0) return;
    if (!name) { out[0] = '\0'; return; }
    MavenParts mp = parse_maven(name);
    if (mp.count < 3) {
        out[0] = '\0';
        return;
    }
    size_t pos = 0;
    for (size_t i = 0; i < mp.group_len; i++) {
        char c = mp.group[i];
        append_bounded_ch(out, out_size, pos, c == '.' ? '/' : c);
    }
    append_bounded_ch(out, out_size, pos, '/');
    append_bounded(out, out_size, pos, mp.artifact, mp.artifact_len);
    append_bounded_ch(out, out_size, pos, '/');
    append_bounded(out, out_size, pos, mp.version, mp.version_len);
    append_bounded_ch(out, out_size, pos, '/');
    append_bounded(out, out_size, pos, mp.artifact, mp.artifact_len);
    append_bounded_ch(out, out_size, pos, '-');
    append_bounded(out, out_size, pos, mp.version, mp.version_len);
    if (with_classifier && classifier && *classifier) {
        append_bounded_ch(out, out_size, pos, '-');
        append_bounded(out, out_size, pos, classifier, strlen(classifier));
    }
    append_bounded(out, out_size, pos, ".jar", 4);
    finish_bounded(out, out_size, pos);
}

} // namespace

int mc_library_resolve_path(const char *name, char *out, size_t out_size) {
    if (!out || out_size == 0) return 0;
    MavenParts mp = parse_maven(name);
    if (mp.count >= 4) {
        char classifier[256];
        size_t clen = mp.classifier_len < sizeof(classifier) - 1 ? mp.classifier_len : sizeof(classifier) - 1;
        if (mp.classifier) memcpy(classifier, mp.classifier, clen);
        classifier[clen] = '\0';
        maven_to_path(name, out, out_size, 1, classifier);
    } else {
        maven_to_path(name, out, out_size, 0, nullptr);
    }
    return out[0] != '\0' ? 1 : 0;
}

int mc_library_resolve_url(const char *name, const char *mirror_base, char *out, size_t out_size) {
    if (!out || out_size == 0) return 1;
    char path[512];
    path[0] = '\0';
    maven_to_path(name, path, sizeof(path), 0, nullptr);
    if (!mirror_base || !*mirror_base) {
        if (name && strncmp(name, "net.minecraftforge:", 19) == 0)
            mirror_base = "https://maven.minecraftforge.net";
        else
            mirror_base = "https://libraries.minecraft.net";
    }
    size_t base_len = strlen(mirror_base);
    size_t path_len = strlen(path);
    size_t pos = 0;
    append_bounded(out, out_size, pos, mirror_base, base_len);
    append_bounded_ch(out, out_size, pos, '/');
    append_bounded(out, out_size, pos, path, path_len);
    finish_bounded(out, out_size, pos);
    return 1;
}

int mc_library_natives_path(const char *name, const char *natives_key, char *out, size_t out_size) {
    if (!out || out_size == 0) return 0;
    // For new-style entries where classifier is embedded in the name (4+ parts)
    if (!natives_key || !*natives_key) {
        MavenParts mp = parse_maven(name);
        if (mp.count >= 4) {
            char classifier[256];
            size_t clen = mp.classifier_len < sizeof(classifier) - 1 ? mp.classifier_len : sizeof(classifier) - 1;
            if (mp.classifier) memcpy(classifier, mp.classifier, clen);
            classifier[clen] = '\0';
            maven_to_path(name, out, out_size, 1, classifier);
            return out[0] != '\0';
        }
    }
    char platBuf[32];
    snprintf(platBuf, sizeof(platBuf), "natives-%s", mc_platform_get());
    const char *raw_key = natives_key ? natives_key : platBuf;
    char key[1024];
    const char *arch = mc_platform_arch_get();
    const char *archLiteral = (strcmp(arch, "x86") == 0) ? "32" : "64";
    const char *mark = strstr(raw_key, "${arch}");
    size_t klen = 0;
    if (mark) {
        size_t pre = (size_t)(mark - raw_key);
        if (pre > sizeof(key) - 1) pre = sizeof(key) - 1;
        memcpy(key, raw_key, pre);
        klen = pre;
        if (klen < sizeof(key) - 1) key[klen++] = archLiteral[0];
        if (klen < sizeof(key) - 1) key[klen++] = archLiteral[1];
        const char *rest = mark + 7;
        size_t rlen = strlen(rest);
        if (klen + rlen > sizeof(key) - 1) rlen = sizeof(key) - 1 - klen;
        memcpy(key + klen, rest, rlen);
        klen += rlen;
        key[klen] = '\0';
    } else {
        size_t rlen = strlen(raw_key);
        if (rlen > sizeof(key) - 1) rlen = sizeof(key) - 1;
        memcpy(key, raw_key, rlen);
        key[rlen] = '\0';
    }
    maven_to_path(name, out, out_size, 1, key);
    return out[0] != '\0';
}
