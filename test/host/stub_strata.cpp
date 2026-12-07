/* Minimal stand-in for the core's presenter API, so the GLFW compatibility
 * layer can be exercised on a Linux host: no EGL, no Android, no JVM.
 *
 * It behaves like a live presenter for exactly one handle and counts every call
 * the layer makes, which is how the test asserts the frame contract
 * (acquire -> present -> re-acquire, ADR-0016).
 */
#include <strata/strata.h>

#include <cstring>

struct StubState {
    uint64_t live = 0;
    int acquires = 0;
    int presents = 0;
    int resizes = 0;
    int32_t width = 1080;
    int32_t height = 2400;
    float hz = 60.0f;
    /* Frame loop state: the self test stops and restarts the loop, and it reads
     * the core's own counters to prove real presents happened. */
    bool loop_running = false;
    int32_t loop_fps = 60;
    uint64_t frames = 0;
    uint64_t presents_total = 0;
};

StubState& stub() {
    static StubState state;
    return state;
}

StubState* stub_state() { return &stub(); }

extern "C" {

const char* stratum_runtime_abi_string(void) { return STRATA_ABI_STRING; }

stratum_status stratum_runtime_current_presenter(stratum_handle* out_presenter) {
    if (out_presenter == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    if (stub().live == STRATUM_HANDLE_NULL) {
        *out_presenter = STRATUM_HANDLE_NULL;
        return STRATUM_E_NOT_INITIALIZED;
    }
    *out_presenter = stub().live;
    return STRATUM_OK;
}

stratum_status stratum_presenter_get_size(stratum_handle presenter, int32_t* out_width,
                                          int32_t* out_height) {
    if (presenter != stub().live || out_width == nullptr || out_height == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    *out_width = stub().width;
    *out_height = stub().height;
    return STRATUM_OK;
}

stratum_status stratum_presenter_begin_frame(stratum_handle presenter) {
    if (presenter != stub().live) {
        return STRATUM_E_STALE_HANDLE;
    }
    ++stub().acquires;
    return STRATUM_OK;
}

stratum_status stratum_presenter_present(stratum_handle presenter) {
    if (presenter != stub().live) {
        return STRATUM_E_STALE_HANDLE;
    }
    ++stub().presents;
    ++stub().presents_total;
    return STRATUM_OK;
}

stratum_status stratum_presenter_resize(stratum_handle presenter, int32_t width, int32_t height) {
    if (presenter != stub().live || width <= 0 || height <= 0) {
        return STRATUM_E_STALE_HANDLE;
    }
    ++stub().resizes;
    stub().width = width;
    stub().height = height;
    return STRATUM_OK;
}

stratum_status stratum_presenter_refresh_hz(stratum_handle presenter, float* out_hz) {
    if (presenter != stub().live || out_hz == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    *out_hz = stub().hz;
    return STRATUM_OK;
}

stratum_status stratum_frame_loop_stop(void) {
    stub().loop_running = false;
    return STRATUM_OK;
}

stratum_status stratum_frame_loop_start(stratum_handle presenter, int32_t target_fps) {
    if (presenter != stub().live) {
        return STRATUM_E_STALE_HANDLE;
    }
    stub().loop_running = true;
    stub().loop_fps = target_fps;
    return STRATUM_OK;
}

stratum_status stratum_frame_loop_stats(stratum_frame_stats* out_stats) {
    if (out_stats == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    out_stats->target_fps = stub().loop_fps;
    out_stats->presents = stub().presents_total;
    out_stats->frames = stub().frames;
    return STRATUM_OK;
}

}  // extern "C"