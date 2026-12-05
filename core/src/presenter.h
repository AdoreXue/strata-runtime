#pragma once

#include <strata/strata.h>

#include <EGL/egl.h>
#include <android/native_window.h>

namespace stratum {

struct Presenter {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    EGLConfig config = nullptr;
    ANativeWindow* window = nullptr;
    float clear[4] = {0.06f, 0.13f, 0.22f, 1.0f};
    int32_t width = 0;
    int32_t height = 0;
    uint64_t frames = 0;
};

stratum_status presenter_create(ANativeWindow* window, Presenter** out);
stratum_status presenter_present(Presenter* presenter);
void presenter_destroy(Presenter* presenter);
void presenter_probe_caps(Presenter* presenter, stratum_caps* caps);

}  // namespace stratum
