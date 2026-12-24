/*
 * MIT License
 *
 * Copyright (c) 2026 fuqicn
 *
 * SPDX-License-Identifier: MIT
 */
#include "mc_zip.h"
#include "mc_path.h"
#include "mc_log.h"
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <QtZlib/zlib.h>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wchar.h>

// Modrinth packs routinely contain non-ASCII (UTF-8) entry names; the narrow
// fopen() maps them through the ANSI codepage and fails to create such files.
// Open the output via the UTF-16 path instead.
static FILE *open_utf8(const char *path, const char *mode) {
    bool ascii = true;
    for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
        if (*p >= 0x80) { ascii = false; break; }
    }
    if (ascii) return fopen(path, mode);
    wchar_t wmode[8] = {0};

    for (int i = 0; i < 7; i++) {
        wmode[i] = (wchar_t)(unsigned char)mode[i];
        if (!mode[i]) break;
    }
    wmode[7] = 0;
    int len = MultiByteToWideChar(CP_UTF8, 0, path, -1, NULL, 0);
    if (len <= 0) return NULL;
    wchar_t stack_path[1024];
    wchar_t *wpath = (len <= 1024) ? stack_path : (wchar_t *)malloc((size_t)len * sizeof(wchar_t));
    if (!wpath) return NULL;
    MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, len);
    FILE *f = _wfopen(wpath, wmode);
    if (wpath != stack_path) free(wpath);
    return f;
}
#else
static FILE *open_utf8(const char *path, const char *mode) {
    return fopen(path, mode);
}
#endif

#define ZIP_LOCAL_SIG      0x04034b50
#define ZIP_CENTRAL_SIG    0x02014b50
#define ZIP_EOCD_SIG       0x06054b50
#define ZIP_COMPRESS_STORED   0
#define ZIP_COMPRESS_DEFLATED 8

#pragma pack(push, 1)
struct LocalFileHeader {
    uint32_t sig;
    uint16_t version;
    uint16_t flags;
    uint16_t method;
    uint16_t mod_time;
    uint16_t mod_date;
    uint32_t crc32;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint16_t name_len;
    uint16_t extra_len;
};

struct CentralDirEntry {
    uint32_t sig;
    uint16_t version_made;
    uint16_t version_needed;
    uint16_t flags;
    uint16_t method;
    uint16_t mod_time;
    uint16_t mod_date;
    uint32_t crc32;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint16_t name_len;
    uint16_t extra_len;
    uint16_t comment_len;
    uint16_t disk_start;
    uint16_t internal_attr;
    uint32_t external_attr;
    uint32_t local_offset;
};

struct EOCD {
    uint32_t sig;
    uint16_t disk_num;
    uint16_t disk_start;
    uint16_t entries_disk;
    uint16_t entries_total;
    uint32_t cd_size;
    uint32_t cd_offset;
    uint16_t comment_len;
};
#pragma pack(pop)

static int read_eocd(FILE *f, EOCD *eocd) {
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    if (size < 22) return 0;
    long tail_len = 22 + 65535;
    if (tail_len > size) tail_len = size;
    long tail_start = size - tail_len;
    unsigned char *tail = (unsigned char *)malloc((size_t)tail_len);
    if (tail) {
        fseek(f, tail_start, SEEK_SET);
        size_t got = fread(tail, 1, (size_t)tail_len, f);
        for (long pos = (long)got - 22; pos >= 0; pos--) {
            uint32_t sig;
            memcpy(&sig, tail + pos, 4);
            if (sig == ZIP_EOCD_SIG) {
                memcpy(eocd, tail + pos, sizeof(EOCD));
                free(tail);
                return 1;
            }
        }
        free(tail);
        return 0;
    }
    // Fallback if allocation failed: scan in a small buffer.
    long start = (size - 22 > 65535) ? (size - 22 - 65535) : 0;
    for (long pos = size - 22; pos >= start; pos--) {
        fseek(f, pos, SEEK_SET);
        uint32_t sig;
        if (fread(&sig, 4, 1, f) != 1) break;
        if (sig == ZIP_EOCD_SIG) {
            fseek(f, pos, SEEK_SET);
            if (fread(eocd, sizeof(EOCD), 1, f) == 1)
                return 1;
        }
    }
    return 0;
}

int mc_zip_extract(const char *archive_path, const char *output_dir) {
    FILE *f = open_utf8(archive_path, "rb");
    if (!f) { mc_error("Cannot open archive: %s", archive_path); return 0; }

    EOCD eocd;
    if (!read_eocd(f, &eocd)) {
        mc_error("Invalid ZIP archive (no EOCD): %s", archive_path);
        fclose(f); return 0;
    }

    size_t buf_size = 65536;
    unsigned char *buf = (unsigned char *)malloc(buf_size);
    unsigned char *in_buf = nullptr;
    unsigned char *out_buf = nullptr;
    if (!buf) { fclose(f); return 0; }

    // Read the central directory in one go. The old code issued two seeks per
    // entry; for large archives this dominated extraction time.
    unsigned char *cd_data = nullptr;
    fseek(f, 0, SEEK_END);
    long file_size = ftell(f);
    if (eocd.cd_size > 0 && eocd.cd_size < (uint32_t)512 * 1024 * 1024 &&
        (long long)eocd.cd_offset + (long long)eocd.cd_size <= file_size) {
        cd_data = (unsigned char *)malloc(eocd.cd_size);
        if (cd_data) {
            fseek(f, (long)eocd.cd_offset, SEEK_SET);
            if (fread(cd_data, 1, eocd.cd_size, f) != eocd.cd_size) {
                free(cd_data);
                cd_data = nullptr;
            }
        }
    }

    int total = 0, ok = 0;
    uint32_t cd_pos = eocd.cd_offset;
    size_t cd_mem_off = 0;

    for (uint16_t i = 0; i < eocd.entries_total; i++) {
        CentralDirEntry cd;
        char name[1024];
        if (cd_data) {
            if (cd_mem_off + sizeof(CentralDirEntry) > eocd.cd_size) break;
            memcpy(&cd, cd_data + cd_mem_off, sizeof(CentralDirEntry));
            if (cd.sig != ZIP_CENTRAL_SIG) break;
            int nlen = cd.name_len < 1023 ? cd.name_len : 1023;
            if (cd_mem_off + sizeof(CentralDirEntry) + cd.name_len + cd.extra_len + cd.comment_len > eocd.cd_size) {
                if (cd_mem_off + sizeof(CentralDirEntry) + cd.name_len > eocd.cd_size) break;
            }
            if (cd_mem_off + sizeof(CentralDirEntry) + (size_t)cd.name_len > eocd.cd_size) break;
            memcpy(name, cd_data + cd_mem_off + sizeof(CentralDirEntry), (size_t)nlen);
            name[nlen] = '\0';
            cd_mem_off += sizeof(CentralDirEntry) + cd.name_len + cd.extra_len + cd.comment_len;
            cd_pos = (uint32_t)cd_mem_off; // not used in this branch
        } else {
            fseek(f, cd_pos, SEEK_SET);
            if (fread(&cd, sizeof(CentralDirEntry), 1, f) != 1) break;
            if (cd.sig != ZIP_CENTRAL_SIG) break;
            int nlen = cd.name_len < 1023 ? cd.name_len : 1023;
            if (fread(name, 1, (size_t)nlen, f) != (size_t)nlen) break;
            name[nlen] = '\0';
            cd_pos += sizeof(CentralDirEntry) + cd.name_len + cd.extra_len + cd.comment_len;
        }

        // Skip directories
        size_t nlen_str = strlen(name);
        if (nlen_str == 0 || name[nlen_str - 1] == '/')
            continue;

        char out_path[MC_PATH_MAX];
        mc_path_join(output_dir, name, out_path, sizeof(out_path));

        char dir[MC_PATH_MAX];
        mc_path_dirname(out_path, dir, sizeof(dir));
        mc_path_mkdir_p(dir);

        // Read local file header
        fseek(f, (long)cd.local_offset, SEEK_SET);
        LocalFileHeader local;
        if (fread(&local, sizeof(LocalFileHeader), 1, f) != 1 || local.sig != ZIP_LOCAL_SIG) {
            mc_error("Invalid local header for %s", name);
            continue;
        }

        uint32_t data_offset = cd.local_offset + sizeof(LocalFileHeader) + local.name_len + local.extra_len;
        uint32_t comp_size = cd.comp_size;
        if (cd.flags & 0x08) {
            comp_size = local.comp_size;
        }

        total++;

        FILE *out = open_utf8(out_path, "wb");
        if (!out) {
            mc_error("Cannot create %s", out_path);
            continue;
        }

        int entry_ok = 0;
        if (cd.method == ZIP_COMPRESS_STORED) {
            fseek(f, (long)data_offset, SEEK_SET);
            size_t remaining = comp_size;
            while (remaining > 0) {
                size_t chunk = remaining > buf_size ? buf_size : remaining;
                size_t n = fread(buf, 1, chunk, f);
                if (n == 0) break;
                fwrite(buf, 1, n, out);
                remaining -= n;
            }
            entry_ok = (remaining == 0);
        } else if (cd.method == ZIP_COMPRESS_DEFLATED) {
            if (!in_buf) in_buf = (unsigned char *)malloc(buf_size);
            if (!out_buf) out_buf = (unsigned char *)malloc(buf_size);
            if (!in_buf || !out_buf) {
                free(in_buf); free(out_buf);
                fclose(out); fclose(f); free(buf); free(cd_data);
                return 0;
            }
            fseek(f, (long)data_offset, SEEK_SET);
            z_stream strm;
            memset(&strm, 0, sizeof(strm));
            if (inflateInit2(&strm, -MAX_WBITS) == Z_OK) {
                size_t remaining = comp_size;
                int done = 0;
                int failed = 0;
                while (!done && !failed) {
                    if (strm.avail_in == 0) {
                        size_t to_read = remaining > buf_size ? buf_size : remaining;
                        if (to_read == 0) { failed = 1; break; }
                        size_t n = fread(in_buf, 1, to_read, f);
                        if (n == 0) { failed = 1; break; }
                        remaining -= n;
                        strm.next_in = in_buf;
                        strm.avail_in = (uInt)n;
                    }
                    strm.next_out = out_buf;
                    strm.avail_out = (uInt)buf_size;
                    int ret = inflate(&strm, Z_NO_FLUSH);
                    if (ret != Z_OK && ret != Z_STREAM_END && ret != Z_BUF_ERROR) {
                        failed = 1;
                        break;
                    }
                    size_t have = buf_size - strm.avail_out;
                    if (have > 0 && fwrite(out_buf, 1, have, out) != have) {
                        failed = 1;
                        break;
                    }
                    if (ret == Z_STREAM_END) done = 1;
                    else if (ret == Z_BUF_ERROR && strm.avail_in == 0 && remaining == 0) {
                        failed = 1;
                    }
                }
                inflateEnd(&strm);
                entry_ok = done && !failed;
            }
        } else {
            mc_error("Unsupported compression method %d for %s", cd.method, name);
        }

        fclose(out);
        if (entry_ok) ok++;
        else mc_error("Failed to extract %s", name);
    }

    fclose(f);
    free(buf);
    free(in_buf);
    free(out_buf);
    free(cd_data);
    return ok == total && total > 0;
}
