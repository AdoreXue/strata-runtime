#pragma once

#include <strata/strata.h>

#include "present_sink.h"

namespace stratum {

/* A present target is what a presenter handle points at: one sink plus the
 * plugin currently allowed to draw into it. The frame loop only ever sees this
 * struct, which is why the host test can drive it with a fake sink. */
struct PresentTarget {
    PresentSinkV1 sink{};
    uint64_t plugin = STRATUM_HANDLE_NULL;
    int32_t width = 0;
    int32_t height = 0;
    float refresh_hz = 60.0f;
    float clear[4] = {0.06f, 0.13f, 0.22f, 1.0f};
    uint64_t frame_id = 0;
    /* Set by the plugin through host->present_request during draw_frame. */
    bool present_requested = false;
    uint32_t request_flags = 0;
};

/* Presents the current frame through the sink and reconciles the counters
 * (A4: one request, one present). */
stratum_status present_target_present(PresentTarget* target, uint32_t flags);

/* Destroys the sink and the target. Safe to call with nullptr. */
void present_target_destroy(PresentTarget* target);

}  // namespace stratum
