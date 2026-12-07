#pragma once

#include <strata/plugin.h>
#include <strata/strata.h>

#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace stratum {

#define STRATA_TAG "Strata"
#define STRATA_HANDLE_TYPE_PRESENTER 1u
#define STRATA_HANDLE_TYPE_PLUGIN 2u

struct RuntimeState {
    bool initialized = false;
    std::string lib_dir;
    std::string files_dir;
    std::string cache_dir;
    int api_level = 0;
    stratum_log_fn sink = nullptr;
    bool adpf_available = false;
    stratum_caps caps{};
    bool caps_valid = false;
    /* Which present sink backs the runtime; capability routing reports only the
     * features of this one (ADR-0006). */
    int32_t sink_kind = STRATUM_SINK_ANY;
    /* The presenter most recently created. The GLFW compat layer (ADR-0016)
     * wraps the host's surface instead of creating a second one, so it asks the
     * core which presenter is live rather than being handed a handle. */
    uint64_t current_presenter = STRATUM_HANDLE_NULL;
};

RuntimeState& rt();

/* JNI entries observed on the *calling* thread. The frame loop reads this on its
 * own thread, so a non-zero value means something on the frame path crossed
 * into Java — the A5 violation (ADR-0011). The JNI bridge wrappers call
 * note_jni_call() on entry. */
void note_jni_call();
uint64_t jni_call_count();

class HandleTable {
  public:
    uint64_t alloc(void* ptr, uint32_t type);
    void* get(uint64_t handle, uint32_t type);
    void release(uint64_t handle);
    size_t live_count();

  private:
    struct Slot {
        uint32_t gen = 0;
        uint32_t type = 0;
        void* ptr = nullptr;
        bool used = false;
    };
    std::mutex mu_;
    std::vector<Slot> slots_;
    std::vector<uint32_t> free_;
};

HandleTable& handles();

void log_write(stratum_log_level level, const char* fmt, ...)
    __attribute__((format(printf, 2, 3)));

/* Mirror every log line into this file (append, flushed per line). NULL closes. */
void log_set_file(const char* path);

}  // namespace stratum

/* C entry point defined in log.cpp: lets the Rust shell push a message into the
 * same mirrored log file. Rust failures never pass through the C++ core, and the
 * mirrored file is the only record that survives a crashed process. */
extern "C" void strata_log_line(int32_t level, const char* message);

#define SLOGV(...) ::stratum::log_write(STRATUM_LOG_VERBOSE, __VA_ARGS__)
#define SLOGD(...) ::stratum::log_write(STRATUM_LOG_DEBUG, __VA_ARGS__)
#define SLOGI(...) ::stratum::log_write(STRATUM_LOG_INFO, __VA_ARGS__)
#define SLOGW(...) ::stratum::log_write(STRATUM_LOG_WARN, __VA_ARGS__)
#define SLOGE(...) ::stratum::log_write(STRATUM_LOG_ERROR, __VA_ARGS__)
