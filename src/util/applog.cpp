#include "util/applog.h"

#include <chrono>
#include <cstdarg>
#include <cstdio>

namespace hdrx {

namespace {
const auto g_start = std::chrono::steady_clock::now();
}

double now_seconds()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - g_start).count();
}

double wall_seconds()
{
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

std::string strprintf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    char buf[1024];
    va_list ap2;
    va_copy(ap2, ap);
    int n = vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::string out;
    if (n < (int)sizeof buf) {
        out.assign(buf, n > 0 ? n : 0);
    } else {
        out.resize(n);
        vsnprintf(&out[0], n + 1, fmt, ap2);
    }
    va_end(ap2);
    return out;
}

const char *level_name(LogLevel l)
{
    switch (l) {
    case LogLevel::Debug: return "debug";
    case LogLevel::Info: return "info";
    case LogLevel::Warn: return "warn";
    case LogLevel::Error: return "error";
    }
    return "?";
}

AppLog &AppLog::get()
{
    static AppLog log;
    return log;
}

void AppLog::add(LogLevel level, const char *source, const std::string &text)
{
    std::lock_guard<std::mutex> lk(mu_);
    LogEntry e{now_seconds(), wall_seconds(), level, source ? source : "", text, ++seq_};
    if (echo_ && level >= echo_level_)
        fprintf(stderr, "%8.3f %-5s %-7s %s\n", e.time, level_name(level), e.source.c_str(), text.c_str());
    entries_.push_back(std::move(e));
    while (entries_.size() > capacity_) entries_.pop_front();
}

std::vector<LogEntry> AppLog::since(uint64_t after, size_t max) const
{
    std::lock_guard<std::mutex> lk(mu_);
    std::vector<LogEntry> out;
    auto it = entries_.end();
    while (it != entries_.begin() && (it - 1)->seq > after && (size_t)(entries_.end() - it) < max) --it;
    out.assign(it, entries_.end());
    return out;
}

uint64_t AppLog::last_seq() const
{
    std::lock_guard<std::mutex> lk(mu_);
    return seq_;
}

void AppLog::clear()
{
    std::lock_guard<std::mutex> lk(mu_);
    entries_.clear();
}

void AppLog::set_echo(bool echo, LogLevel min_level)
{
    std::lock_guard<std::mutex> lk(mu_);
    echo_ = echo;
    echo_level_ = min_level;
}

#define HDRX_LOG_IMPL(LEVEL)                         \
    va_list ap;                                      \
    va_start(ap, fmt);                               \
    char buf[2048];                                  \
    vsnprintf(buf, sizeof buf, fmt, ap);             \
    va_end(ap);                                      \
    AppLog::get().add(LEVEL, src, buf);

void log_debug(const char *src, const char *fmt, ...) { HDRX_LOG_IMPL(LogLevel::Debug) }
void log_info(const char *src, const char *fmt, ...) { HDRX_LOG_IMPL(LogLevel::Info) }
void log_warn(const char *src, const char *fmt, ...) { HDRX_LOG_IMPL(LogLevel::Warn) }
void log_error(const char *src, const char *fmt, ...) { HDRX_LOG_IMPL(LogLevel::Error) }

}  // namespace hdrx
