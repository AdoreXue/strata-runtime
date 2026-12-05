#include <strata/strata.h>

#include "frame_loop.h"
#include "internal.h"
#include "presenter.h"

using namespace stratum;

extern "C" {

stratum_status stratum_presenter_create(void* native_window, stratum_handle* out_presenter) {
    if (out_presenter == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    *out_presenter = STRATUM_HANDLE_NULL;
    if (!rt().initialized) {
        return STRATUM_E_NOT_INITIALIZED;
    }

    Presenter* presenter = nullptr;
    stratum_status status =
        presenter_create(reinterpret_cast<ANativeWindow*>(native_window), &presenter);
    if (status != STRATUM_OK) {
        return status;
    }

    stratum_caps caps = rt().caps;
    presenter_probe_caps(presenter, &caps);
    rt().caps = caps;
    rt().caps_valid = true;
    SLOGI("caps: GLES %d.%d renderer=%s vendor=%s", caps.gl_es_major, caps.gl_es_minor,
          caps.renderer, caps.vendor);

    *out_presenter = handles().alloc(presenter, STRATA_HANDLE_TYPE_PRESENTER);
    return STRATUM_OK;
}

stratum_status stratum_presenter_set_clear_color(stratum_handle presenter_handle, float r, float g,
                                                 float b, float a) {
    Presenter* presenter =
        static_cast<Presenter*>(handles().get(presenter_handle, STRATA_HANDLE_TYPE_PRESENTER));
    if (presenter == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    presenter->clear[0] = r;
    presenter->clear[1] = g;
    presenter->clear[2] = b;
    presenter->clear[3] = a;
    return STRATUM_OK;
}

stratum_status stratum_presenter_present(stratum_handle presenter_handle) {
    Presenter* presenter =
        static_cast<Presenter*>(handles().get(presenter_handle, STRATA_HANDLE_TYPE_PRESENTER));
    if (presenter == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    return presenter_present(presenter);
}

stratum_status stratum_presenter_destroy(stratum_handle presenter_handle) {
    Presenter* presenter =
        static_cast<Presenter*>(handles().get(presenter_handle, STRATA_HANDLE_TYPE_PRESENTER));
    if (presenter == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    handles().release(presenter_handle);
    presenter_destroy(presenter);
    return STRATUM_OK;
}

stratum_status stratum_frame_loop_start(stratum_handle presenter_handle, int32_t target_fps) {
    Presenter* presenter =
        static_cast<Presenter*>(handles().get(presenter_handle, STRATA_HANDLE_TYPE_PRESENTER));
    if (presenter == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    return frame_loop().start(presenter_handle, target_fps);
}

stratum_status stratum_frame_loop_stop(void) {
    frame_loop().stop();
    return STRATUM_OK;
}

}  // extern "C"
