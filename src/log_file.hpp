#pragma once
// SPDX-License-Identifier: GPL-2.0
#include "settings.hpp"
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <cstdlib>
#include <mutex>

// A log beside settings.cfg, a line at a time with the time of day in front.
// A match played is then enough to see why something went as it did, with
// nothing pasted. More than one thread may write to one.
struct LogFile {
    explicit LogFile(const char* name, long limit = 20 * 1024 * 1024) : name(name), limit(limit) {}
    const char* name;
    FILE* f = nullptr;
    std::string path;
    const long limit;
    ~LogFile() { if (f) fclose(f); }
    LogFile(const LogFile&) = delete;
    LogFile& operator=(const LogFile&) = delete;
    std::mutex m;
    void say(const char* fmt, ...) {
        std::lock_guard<std::mutex> lk(m);
        if (path.empty()) {
            const auto& sp = settingsPath();
            path = sp.substr(0, sp.find_last_of('/') + 1) + name;
        }
        if (!f) f = fopen(path.c_str(), "a");
        if (!f) return;
        const auto now = std::chrono::system_clock::now();
        const std::time_t tt = std::chrono::system_clock::to_time_t(now);
        const int ms = (int)(std::chrono::duration_cast<std::chrono::milliseconds>(
                                 now.time_since_epoch()).count() % 1000);
        std::tm tmv{};
        localtime_r(&tt, &tmv);
        char prefix[32];
        const int prefixSize = snprintf(prefix, sizeof prefix, "%02d:%02d:%02d.%03d ",
                                        tmv.tm_hour, tmv.tm_min, tmv.tm_sec, ms);
        va_list ap;
        va_start(ap, fmt);
        char* line = nullptr;
        const int size = vasprintf(&line, fmt, ap);
        va_end(ap);
        if (size < 0) return;
        const long bytes = ftell(f);
        if (bytes > 0 && bytes + prefixSize + size + 1 > limit) {
            fclose(f);
            if (std::rename(path.c_str(), (path + ".old").c_str()) != 0)
                std::perror("log rotation");
            f = fopen(path.c_str(), "a");
        }
        if (f) {
            fprintf(f, "%s%s\n", prefix, line);
            fflush(f);
        }
        std::free(line);
    }
};
