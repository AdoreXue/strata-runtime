#include "internal.h"

#include <cstdio>
#include <cstring>
#include <mutex>

#if defined(__ANDROID__)
#include <android/log.h>
#endif

namespace stratum {
namespace {

std::mutex g_log_file_mu;
FILE* g_log_fp = nullptr;

/* Written before the line reaches the sink or logcat: a crash a few instructions
 * later still leaves the step that was reached on disk. */
void log_file_line(const char* text) {
    std::lock_guard<std::mutex> lock(g_log_file_mu);
    if (g_log_fp == nullptr) {
        return;
    }
    std::fprintf(g_log_fp, "%s\n", text);
    std::fflush(g_log_fp);
}

}  // namespace

void log_set_file(const char* path) {
    std::lock_guard<std::mutex> lock(g_log_file_mu);
    if (g_log_fp != nullptr) {
        std::fclose(g_log_fp);
        g_log_fp = nullptr;
    }
    if (path == nullptr || path[0] == '\0') {
        return;
    }
    /* Append: a relaunch keeps the lines from the run that crashed. */
    g_log_fp = std::fopen(path, "a");
}

#if !defined(__ANDROID__)
namespace {

const char* level_name(stratum_log_level level) {
    switch (level) {
        case STRATUM_LOG_VERBOSE:
            return "V";
        case STRATUM_LOG_DEBUG:
            return "D";
        case STRATUM_LOG_INFO:
            return "I";
        case STRATUM_LOG_WARN:
            return "W";
        case STRATUM_LOG_ERROR:
            return "E";
        default:
            return "?";
    }
}

}  // namespace
#endif  // !__ANDROID__

void log_write(stratum_log_level level, const char* fmt, ...) {
    char buffer[1024];
    va_list args;
    va_start(args, fmt);
    int written = vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    if (written < 0) {
        buffer[0] = '\0';
    }

    log_file_line(buffer);

    RuntimeState& state = rt();
    if (state.sink != nullptr) {
        state.sink(static_cast<int>(level), buffer);
        return;
    }
#if defined(__ANDROID__)
    int prio = ANDROID_LOG_INFO;
    switch (level) {
        case STRATUM_LOG_VERBOSE:
            prio = ANDROID_LOG_VERBOSE;
            break;
        case STRATUM_LOG_DEBUG:
            prio = ANDROID_LOG_DEBUG;
            break;
        case STRATUM_LOG_INFO:
            prio = ANDROID_LOG_INFO;
            break;
        case STRATUM_LOG_WARN:
            prio = ANDROID_LOG_WARN;
            break;
        case STRATUM_LOG_ERROR:
            prio = ANDROID_LOG_ERROR;
            break;
        default:
            break;
    }
    __android_log_write(prio, STRATA_TAG, buffer);
#else
    fprintf(stderr, "[%s] %s\n", level_name(level), buffer);
    fflush(stderr);
#endif
}

}  // namespace stratum

/* C entry point so the Rust shell can mirror a message into the same log file.
 * Rust-side failures (a rejected plugin, a failed dlopen) never pass through the
 * C++ core, and logcat is gone once the process dies, so this is how they reach
 * the exported strata.log that explains a crash. */
extern "C" void strata_log_line(int32_t level, const char* message) {
    if (message == nullptr) {
        return;
    }
    const bool known = level >= STRATUM_LOG_VERBOSE && level <= STRATUM_LOG_ERROR;
    stratum::log_write(known ? static_cast<stratum_log_level>(level) : STRATUM_LOG_INFO, "%s",
                       message);
}
