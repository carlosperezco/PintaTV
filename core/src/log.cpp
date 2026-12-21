/**
 * @file log.cpp
 * @brief Implementación del registro de mensajes.
 */
#include "vtvcore/log.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <mutex>

namespace vtv::log {
namespace {

std::atomic<int> g_level{static_cast<int>(Level::Info)};
std::mutex g_mutex;
Sink g_sink;
const char* const kNames[] = {"DEBUG", "INFO", "WARN", "ERROR"};

} // namespace

void setLevel(Level level) { g_level = static_cast<int>(level); }

Level level() { return static_cast<Level>(g_level.load()); }

bool enabled(Level l) { return static_cast<int>(l) >= g_level.load(); }

void setSink(Sink sink)
{
    std::lock_guard<std::mutex> lock(g_mutex);
    g_sink = std::move(sink);
}

void write(Level l, const char* tag, const std::string& msg)
{
    if (!enabled(l)) return;

    const auto now = std::chrono::system_clock::now();
    const std::time_t t = std::chrono::system_clock::to_time_t(now);
    const int ms = static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
    std::tm tmv{};
#ifdef _WIN32
    localtime_s(&tmv, &t);
#else
    localtime_r(&t, &tmv);
#endif
    char ts[16];
    std::snprintf(ts, sizeof ts, "%02d:%02d:%02d", tmv.tm_hour, tmv.tm_min, tmv.tm_sec);

    std::lock_guard<std::mutex> lock(g_mutex);
    std::fprintf(stderr, "%s.%03d [%s] %s: %s\n", ts, ms, kNames[static_cast<int>(l)], tag, msg.c_str());
    std::fflush(stderr);
    if (g_sink) g_sink(l, tag, msg);
}

} // namespace vtv::log
