/*
 * MIT License
 *
 * Copyright (c) 2026 fuqicn
 *
 * SPDX-License-Identifier: MIT
 */
#include "mc_log.h"
#include <iostream>
#include <mutex>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include <string.h>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

#define MC_LOG_MAX_BYTES (4 * 1024 * 1024)

static McLogLevel g_level = MC_LOG_INFO;
static FILE *g_file = nullptr;
static long long g_file_size = 0;
static std::mutex g_log_mtx;
static int g_progress_active = 0;
static McOutputMode g_output_mode = MC_OUTPUT_HUMAN;
static std::string g_file_path;

static const char *level_names[] = { "DEBUG", "INFO", "WARN", "ERROR" };

void mc_log_set_level(McLogLevel level) { g_level = level; }

void mc_log_set_progress(int active) {
    std::lock_guard<std::mutex> lock(g_log_mtx);
    g_progress_active = active;
}

static long long file_size_of(FILE *f) {
    if (!f) return 0;
#ifdef _WIN32
    __int64 cur = _ftelli64(f);
    if (cur < 0) return 0;
    if (_fseeki64(f, 0, SEEK_END) != 0) return cur;
    __int64 end = _ftelli64(f);
    _fseeki64(f, cur, SEEK_SET);
    return end > 0 ? (long long)end : 0;
#else
    long cur = ftell(f);
    if (cur < 0) return 0;
    if (fseek(f, 0, SEEK_END) != 0) return cur;
    long end = ftell(f);
    fseek(f, cur, SEEK_SET);
    return end > 0 ? (long long)end : 0;
#endif
}

// Rotate the log file when it exceeds MC_LOG_MAX_BYTES: the current file is
// renamed to "<path>.old" (overwriting any previous backup) and a fresh file
// is opened, so the log stays bounded in size.
static void rotate_log_if_needed(void) {
    if (!g_file || g_file_path.empty()) return;
    if (g_file_size < MC_LOG_MAX_BYTES) return;
    fclose(g_file);
    g_file = nullptr;
    std::string oldPath = g_file_path + ".old";
    std::remove(oldPath.c_str());
    std::rename(g_file_path.c_str(), oldPath.c_str());
    g_file = fopen(g_file_path.c_str(), "ab");
    if (g_file) {
        static char filebuf[65536];
        setvbuf(g_file, filebuf, _IOFBF, sizeof(filebuf));
        g_file_size = 0;
        char banner[512];
        int n = snprintf(banner, sizeof(banner),
            "=== log rotated, previous log saved to %s (limit %d bytes) ===\n",
            oldPath.c_str(), MC_LOG_MAX_BYTES);
        if (n > 0) {
            if ((size_t)n > sizeof(banner)) n = (int)sizeof(banner);
            fwrite(banner, 1, (size_t)n, g_file);
            g_file_size += n;
            fflush(g_file);
        }
    }
}

static char g_file_buf[65536];

void mc_log_set_file(const char *path) {
    if (g_file) { fclose(g_file); g_file = nullptr; }
    g_file_size = 0;
    g_file_path = path ? path : "";
    if (path) {
        g_file = fopen(path, "ab");
        if (g_file) {
            setvbuf(g_file, g_file_buf, _IOFBF, sizeof(g_file_buf));
            g_file_size = file_size_of(g_file);
            rotate_log_if_needed();
        }
    }
}

void mc_output_set_mode(McOutputMode mode) {
    g_output_mode = mode;
}

McOutputMode mc_output_get_mode(void) {
    return g_output_mode;
}

// Custom streambuf that routes cout through WriteConsoleW on Windows
// for correct UTF-8 output, while the rest of the code uses std::cout.
class ConsoleBuf : public std::streambuf {
    char m_buf[4096];
protected:
    int overflow(int c) override {
        if (c != EOF) {
            *pptr() = (char)c;
            pbump(1);
        }
        if (c == EOF || pptr() >= epptr())
            return sync() == -1 ? EOF : c;
        return c;
    }
    int sync() override {
        std::ptrdiff_t n = pptr() - pbase();
        if (n <= 0) return 0;
#ifdef _WIN32
        HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode;
        if (h != INVALID_HANDLE_VALUE && GetConsoleMode(h, &mode)) {
            int wlen = MultiByteToWideChar(CP_UTF8, 0, pbase(), (int)n, nullptr, 0);
            if (wlen > 0) {
                wchar_t stack_buf[2048];
                wchar_t *wbuf = stack_buf;
                if (wlen > 2048) wbuf = (wchar_t*)malloc((size_t)wlen * sizeof(wchar_t));
                if (wbuf) {
                    MultiByteToWideChar(CP_UTF8, 0, pbase(), (int)n, wbuf, wlen);
                    DWORD written = 0;
                    WriteConsoleW(h, wbuf, (DWORD)wlen, &written, nullptr);
                    if (wbuf != stack_buf) free(wbuf);
                    setp(m_buf, m_buf + sizeof(m_buf));
                    return 0;
                }
            }
        }
        // Fallback: piped or unable to convert
        fwrite(pbase(), 1, (size_t)n, stdout);
        fflush(stdout);
#else
        fwrite(pbase(), 1, (size_t)n, stdout);
        fflush(stdout);
#endif
        setp(m_buf, m_buf + sizeof(m_buf));
        return 0;
    }
public:
    ConsoleBuf() { setp(m_buf, m_buf + sizeof(m_buf)); }
    void flush_buf() { sync(); }
};

static ConsoleBuf g_console_buf;
static bool g_console_atexit_registered = false;

static void console_atexit_flush() {
    g_console_buf.flush_buf();
    fflush(stdout);
}

static void write_console_raw(const char *str, size_t len) {
    std::cout.write(str, (std::streamsize)len);
}

static void write_console_str(const char *str) {
    std::cout.write(str, (std::streamsize)strlen(str));
}

// Cached per-second HH:MM:SS time formatter (POD thread-local: no destructor).
namespace {
struct TimeCache {
    time_t sec;
    char buf[16];
};
static thread_local TimeCache t_time_cache = { (time_t)-1, {0} };
}

static const char *time_hms_now() {
    time_t now = time(NULL);
    if (now != t_time_cache.sec) {
        struct tm tmv;
#ifdef _WIN32
        struct tm *tm = localtime_s(&tmv, &now) == 0 ? &tmv : nullptr;
#else
        struct tm *tm = localtime_r(&now, &tmv);
#endif
        if (tm) strftime(t_time_cache.buf, sizeof(t_time_cache.buf), "%H:%M:%S", tm);
        else strcpy(t_time_cache.buf, "00:00:00");
        t_time_cache.sec = now;
    }
    return t_time_cache.buf;
}

static size_t json_escape_count(const char *s, size_t len) {
    size_t n = 0;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"': case '\\': case '\n': case '\t': case '\r':
                n += 2; break;
            default:
                if (c < 0x20) n += 6; else n += 1;
                break;
        }
    }
    return n;
}

static void json_escape_into(const char *s, size_t len, char *out) {
    char *j = out;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        switch (c) {
            case '"': *j++ = '\\'; *j++ = '"'; break;
            case '\\': *j++ = '\\'; *j++ = '\\'; break;
            case '\n': *j++ = '\\'; *j++ = 'n'; break;
            case '\t': *j++ = '\\'; *j++ = 't'; break;
            case '\r': *j++ = '\\'; *j++ = 'r'; break;
            default:
                if (c < 0x20) {
                    static const char hex[] = "0123456789abcdef";
                    *j++ = '\\'; *j++ = 'u'; *j++ = '0'; *j++ = '0';
                    *j++ = hex[(c >> 4) & 0xf]; *j++ = hex[c & 0xf];
                } else {
                    *j++ = (char)c;
                }
                break;
        }
    }
}

static void write_json_record(const char *timebuf, const char *level, const char *msg, size_t len) {
    std::cout.write("{\"time\":\"", 9);
    write_console_str(timebuf);
    std::cout.write("\",\"level\":\"", 11);
    write_console_str(level);
    std::cout.write("\",\"msg\":\"", 9);
    size_t need = json_escape_count(msg, len);
    if (need <= 4096) {
        char stack_esc[4096];
        json_escape_into(msg, len, stack_esc);
        std::cout.write(stack_esc, (std::streamsize)need);
    } else {
        std::string esc;
        esc.resize(need);
        json_escape_into(msg, len, &esc[0]);
        std::cout.write(esc.data(), (std::streamsize)need);
    }
    std::cout.write("\"}\n", 3);
}

static void write_console_len(const char *str, size_t len) {
    if (g_output_mode == MC_OUTPUT_JSON) {
        const char *timebuf = time_hms_now();
        // Split multi-line strings into individual JSON lines
        const char *p = str;
        const char *end = str + len;
        while (p < end) {
            const char *nl = (const char *)memchr(p, '\n', (size_t)(end - p));
            size_t seg_len = nl ? (size_t)(nl - p) : (size_t)(end - p);
            if (seg_len > 0) {
                write_json_record(timebuf, "DATA", p, seg_len);
            }
            if (nl) p = nl + 1; else break;
        }
    } else {
        write_console_raw(str, len);
    }
    std::cout.flush();
}

void mc_console_write(const char *str) {
    if (!str) return;
    write_console_len(str, strlen(str));
}

void mc_console_init(void) {
    std::cout.rdbuf(&g_console_buf);
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    if (!g_console_atexit_registered) {
        g_console_atexit_registered = true;
        std::atexit(console_atexit_flush);
    }
}

void mc_console_printf(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    char buf[4096];
    int n = vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    if (n < 0) return;
    size_t len = (size_t)n;
    if (len >= sizeof(buf)) len = sizeof(buf) - 1;
    if (g_output_mode == MC_OUTPUT_JSON) {
        const char *timebuf = time_hms_now();
        write_json_record(timebuf, "DATA", buf, len);
    } else {
        write_console_raw(buf, len);
    }
    std::cout.flush();
}

void mc_log(McLogLevel level, const char *fmt, ...) {
    if (level < g_level) return;
    std::lock_guard<std::mutex> lock(g_log_mtx);
    rotate_log_if_needed();
    if (g_progress_active)
        write_console_str("\r                                                                                \r");
    const char *timebuf = time_hms_now();
    const char *lvl = (level >= 0 && level <= 3) ? level_names[level] : "?";
    va_list ap;
    va_start(ap, fmt);
    char buf[4096];
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    size_t len = (n < 0) ? 0 : ((size_t)n >= sizeof(buf) ? sizeof(buf) - 1 : (size_t)n);
    if (g_output_mode == MC_OUTPUT_JSON) {
        write_json_record(timebuf, lvl, buf, len);
    } else {
        char line[4160];
        int ln = snprintf(line, sizeof(line), "[%s] %s: %s\n", timebuf, lvl, buf);
        if (ln > 0) {
            size_t llen = (size_t)ln >= sizeof(line) ? sizeof(line) - 1 : (size_t)ln;
            write_console_raw(line, llen);
        }
    }
    std::cout.flush();
    if (g_file) {
        int wn = fprintf(g_file, "[%s] %s: %s\n", timebuf, lvl, buf);
        if (wn > 0) g_file_size += wn;
        fflush(g_file);
        if (g_file_size >= MC_LOG_MAX_BYTES) rotate_log_if_needed();
    }
}
