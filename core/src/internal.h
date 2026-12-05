#pragma once

#include <strata/strata.h>

#include <cstdarg>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

namespace stratum {

#define STRATA_TAG "Strata"
#define STRATA_HANDLE_TYPE_PRESENTER 1u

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
};

RuntimeState& rt();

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

}  // namespace stratum

#define SLOGV(...) ::stratum::log_write(STRATUM_LOG_VERBOSE, __VA_ARGS__)
#define SLOGD(...) ::stratum::log_write(STRATUM_LOG_DEBUG, __VA_ARGS__)
#define SLOGI(...) ::stratum::log_write(STRATUM_LOG_INFO, __VA_ARGS__)
#define SLOGW(...) ::stratum::log_write(STRATUM_LOG_WARN, __VA_ARGS__)
#define SLOGE(...) ::stratum::log_write(STRATUM_LOG_ERROR, __VA_ARGS__)
