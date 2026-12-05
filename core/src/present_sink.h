#pragma once

#include <strata/strata.h>

#include <cstdint>

namespace stratum {

/* ADR-0003: the core owns exactly one present point, but that point is a
 * mechanism, not a backend. An EGL sink swaps through eglSwapBuffers; a Vulkan
 * sink would present through vkQueuePresentKHR. Everything above this vtable
 * (frame loop, plugin present_request, statistics, ADPF reporting) is written
 * against the vtable only, so path B can land without touching the frame loop.
 *
 * Ownership: whoever creates the sink destroys it through destroy(). The sink
 * owns the ANativeWindow reference it was given. */
struct PresentSinkV1 {
    uint32_t size;
    uint32_t kind; /* stratum_sink_kind */
    void* self;
    /* Surface size changed (or first known). May be called before acquire. */
    stratum_status (*resize)(void* self, int32_t width, int32_t height);
    /* Bind the rendering context for this frame. Called once per frame before
     * any plugin draw work. */
    stratum_status (*acquire)(void* self, uint64_t frame_id);
    /* The single present point. flags is the STRATUM_PRESENT_* mask. */
    stratum_status (*present)(void* self, uint64_t frame_id, uint32_t flags);
    /* Current display refresh rate; used for ADPF target and stats. */
    stratum_status (*query_refresh_hz)(void* self, float* out_hz);
    /* Clears the target to the core-owned clear colour. Optional: used when no
     * plugin drew this frame, so the loop stays observable without one. */
    stratum_status (*clear)(void* self, const float rgba[4]);
    void (*destroy)(void* self);
};

inline bool sink_valid(const PresentSinkV1* sink) {
    return sink != nullptr && sink->size >= sizeof(PresentSinkV1) && sink->present != nullptr;
}

}  // namespace stratum
