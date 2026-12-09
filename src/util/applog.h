// The in-app log: messages from the receiver, the tuner and the app, kept in a
// bounded buffer the diagnostics window shows, and optionally echoed to stderr.
#pragma once

#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <vector>

namespace hdrx {

enum class LogLevel { Debug = 0, Info = 1, Warn = 2, Error = 3 };

struct LogEntry {
    double time;          // seconds since program start
    double wall;          // unix time
    LogLevel level;
    std::string source;   // "tuner", "nrsc5", "audio", "app", ...
    std::string text;
    uint64_t seq;
};

class AppLog {
public:
    static AppLog &get();

    void add(LogLevel level, const char *source, const std::string &text);
    // Entries with seq > after (for incremental UI updates).
    std::vector<LogEntry> since(uint64_t after, size_t max = 5000) const;
    std::vector<LogEntry> all() const { return since(0, 1000000); }
    uint64_t last_seq() const;
    void clear();

    void set_echo(bool echo, LogLevel min_level = LogLevel::Info);
    size_t capacity() const { return capacity_; }

private:
    AppLog() = default;
    mutable std::mutex mu_;
    std::deque<LogEntry> entries_;
    uint64_t seq_ = 0;
    size_t capacity_ = 20000;
    bool echo_ = false;
    LogLevel echo_level_ = LogLevel::Info;
};

std::string strprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
double now_seconds();   // monotonic, since program start
double wall_seconds();  // unix time

void log_debug(const char *src, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void log_info(const char *src, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void log_warn(const char *src, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void log_error(const char *src, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

const char *level_name(LogLevel l);

}  // namespace hdrx
