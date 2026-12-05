#include "host_api.h"

#include <cstring>

#include "capabilities.h"
#include "internal.h"
#include "present_target.h"

namespace stratum {

stratum_status host_present_request(void* ctx, uint64_t frame_id, uint32_t flags) {
    if (ctx == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    auto* target = static_cast<PresentTarget*>(ctx);
    if (!sink_valid(&target->sink)) {
        return STRATUM_E_UNSUPPORTED;
    }
    if (frame_id != target->frame_id) {
        /* A plugin drawing a stale frame (pipelined submission) must not turn
         * into a present of the wrong frame. Reject, do not queue (ADR-0003). */
        SLOGV("present_request for stale frame %llu (current %llu) ignored",
              static_cast<unsigned long long>(frame_id),
              static_cast<unsigned long long>(target->frame_id));
        return STRATUM_E_STALE_HANDLE;
    }
    target->present_requested = true;
    target->request_flags = flags;
    return STRATUM_OK;
}

stratum_status host_get_caps(void* ctx, stratum_caps* out_caps) {
    (void)ctx;
    if (out_caps == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    const uint32_t size = out_caps->size;
    *out_caps = rt().caps;
    out_caps->size = size != 0 ? size : static_cast<uint32_t>(sizeof(stratum_caps));
    return STRATUM_OK;
}

int32_t host_has_capability(void* ctx, const char* name) {
    (void)ctx;
    return capability_supported(name);
}

void host_log(void* ctx, int32_t level, const char* message) {
    (void)ctx;
    const stratum_log_level lvl =
        level >= STRATUM_LOG_ERROR   ? STRATUM_LOG_ERROR
        : level >= STRATUM_LOG_WARN  ? STRATUM_LOG_WARN
        : level >= STRATUM_LOG_INFO  ? STRATUM_LOG_INFO
        : level >= STRATUM_LOG_DEBUG ? STRATUM_LOG_DEBUG
                                     : STRATUM_LOG_VERBOSE;
    log_write(lvl, "[plugin] %s", message != nullptr ? message : "(null)");
}

}  // namespace stratum
