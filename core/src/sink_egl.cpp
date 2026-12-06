#include "sink_egl.h"

#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <android/native_window.h>

#include <cstdio>
#include <cstring>
#include <new>

#include "internal.h"

namespace stratum {
namespace {

const EGLint kConfigAttribs[] = {
    EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
    EGL_SURFACE_TYPE,    EGL_WINDOW_BIT,
    EGL_RED_SIZE,        8,
    EGL_GREEN_SIZE,      8,
    EGL_BLUE_SIZE,       8,
    EGL_ALPHA_SIZE,      8,
    EGL_DEPTH_SIZE,      24,
    EGL_STENCIL_SIZE,    8,
    EGL_NONE,
};

struct EglSink {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLContext context = EGL_NO_CONTEXT;
    EGLConfig config = nullptr;
    ANativeWindow* window = nullptr;
    int32_t width = 0;
    int32_t height = 0;
};

void copy_into(char* dst, size_t dst_size, const char* src) {
    if (dst == nullptr || dst_size == 0) {
        return;
    }
    if (src == nullptr) {
        dst[0] = '\0';
        return;
    }
    size_t len = std::strlen(src);
    if (len >= dst_size) {
        len = dst_size - 1;
    }
    std::memcpy(dst, src, len);
    dst[len] = '\0';
}

/* EGL allows a context to be current on exactly one thread at a time. The
 * context is created on whatever thread attaches the surface (the UI thread),
 * and frames are drawn on the frame loop thread, so every bind site must also
 * release: bind -> use -> unbind. Leaving it current on the creating thread
 * makes every frame's eglMakeCurrent fail with EGL_BAD_ACCESS and the loop then
 * skips all frames (frames=0, skipped climbing). */
bool bind_current(EglSink* sink) {
    if (sink == nullptr || sink->surface == EGL_NO_SURFACE || sink->context == EGL_NO_CONTEXT) {
        return false;
    }
    return eglMakeCurrent(sink->display, sink->surface, sink->surface, sink->context) == EGL_TRUE;
}

void release_current(EglSink* sink) {
    if (sink == nullptr || sink->display == EGL_NO_DISPLAY) {
        return;
    }
    eglMakeCurrent(sink->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
}

stratum_status sink_resize(void* self, int32_t width, int32_t height) {
    auto* sink = static_cast<EglSink*>(self);
    if (sink == nullptr || width <= 0 || height <= 0) {
        return STRATUM_E_INVALID_ARG;
    }
    sink->width = width;
    sink->height = height;
    return STRATUM_OK;
}

stratum_status sink_acquire(void* self, uint64_t frame_id) {
    (void)frame_id;
    auto* sink = static_cast<EglSink*>(self);
    if (sink == nullptr || sink->surface == EGL_NO_SURFACE) {
        return STRATUM_E_PLATFORM;
    }
    if (!bind_current(sink)) {
        /* Throttle: this fires once per frame while the surface is unusable. */
        static uint32_t failures = 0;
        const EGLint error = eglGetError();
        if (failures++ % 120u == 0u) {
            SLOGE("sink acquire: eglMakeCurrent failed: 0x%x (%u failures)", error, failures);
        }
        return STRATUM_E_PLATFORM;
    }
    return STRATUM_OK;
}

stratum_status sink_present(void* self, uint64_t frame_id, uint32_t flags) {
    (void)frame_id;
    (void)flags;
    auto* sink = static_cast<EglSink*>(self);
    if (sink == nullptr || sink->surface == EGL_NO_SURFACE) {
        return STRATUM_E_PLATFORM;
    }
    /* The single present point of the whole runtime (ADR-0003). Nothing else in
     * this codebase may call eglSwapBuffers. */
    if (eglSwapBuffers(sink->display, sink->surface) != EGL_TRUE) {
        const EGLint error = eglGetError();
        /* EGL_BAD_SURFACE / EGL_CONTEXT_LOST happen on background transitions;
         * the host treats them as surface-lost, not as a crash. */
        SLOGW("sink present: eglSwapBuffers failed: 0x%x", error);
        release_current(sink);
        return STRATUM_E_PLATFORM;
    }
    /* Hand the context back so any other thread (UI thread capability probe,
     * shutdown) can bind it. */
    release_current(sink);
    return STRATUM_OK;
}

stratum_status sink_clear(void* self, const float rgba[4]) {
    auto* sink = static_cast<EglSink*>(self);
    if (sink == nullptr || rgba == nullptr || sink->surface == EGL_NO_SURFACE) {
        return STRATUM_E_INVALID_ARG;
    }
    glClearColor(rgba[0], rgba[1], rgba[2], rgba[3]);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    return STRATUM_OK;
}

stratum_status sink_query_refresh_hz(void* self, float* out_hz) {
    (void)self;
    if (out_hz == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    /* The NDK has no ANativeWindow_getFrameRate (verified against r27c
     * headers); AChoreographer refresh callbacks land with the ADPF work in M2.
     * Until then the frame loop paces against an assumed rate. */
    *out_hz = 60.0f;
    return STRATUM_OK;
}

void sink_destroy(void* self) {
    auto* sink = static_cast<EglSink*>(self);
    if (sink == nullptr) {
        return;
    }
    if (sink->display != EGL_NO_DISPLAY) {
        eglMakeCurrent(sink->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (sink->surface != EGL_NO_SURFACE) {
            eglDestroySurface(sink->display, sink->surface);
            sink->surface = EGL_NO_SURFACE;
        }
        if (sink->context != EGL_NO_CONTEXT) {
            eglDestroyContext(sink->display, sink->context);
            sink->context = EGL_NO_CONTEXT;
        }
        eglTerminate(sink->display);
        sink->display = EGL_NO_DISPLAY;
    }
    if (sink->window != nullptr) {
        ANativeWindow_release(sink->window);
        sink->window = nullptr;
    }
    delete sink;
}

}  // namespace

stratum_status egl_sink_create(void* native_window, PresentSinkV1* slot) {
    if (native_window == nullptr || slot == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    auto* sink = new (std::nothrow) EglSink();
    if (sink == nullptr) {
        return STRATUM_E_OUT_OF_MEMORY;
    }
    sink->window = static_cast<ANativeWindow*>(native_window);

    sink->display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (sink->display == EGL_NO_DISPLAY) {
        SLOGE("eglGetDisplay failed");
        sink_destroy(sink);
        return STRATUM_E_PLATFORM;
    }
    EGLint major = 0;
    EGLint minor = 0;
    if (eglInitialize(sink->display, &major, &minor) != EGL_TRUE) {
        SLOGE("eglInitialize failed: 0x%x", eglGetError());
        sink_destroy(sink);
        return STRATUM_E_PLATFORM;
    }
    if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) {
        SLOGE("eglBindAPI(ES) failed: 0x%x", eglGetError());
        sink_destroy(sink);
        return STRATUM_E_PLATFORM;
    }

    EGLint config_count = 0;
    if (eglChooseConfig(sink->display, kConfigAttribs, &sink->config, 1, &config_count) != EGL_TRUE ||
        config_count < 1) {
        SLOGE("no ES3 RGBA8888 config: 0x%x", eglGetError());
        sink_destroy(sink);
        return STRATUM_E_UNSUPPORTED;
    }

    sink->surface = eglCreateWindowSurface(sink->display, sink->config,
                                           static_cast<ANativeWindow*>(native_window), nullptr);
    if (sink->surface == EGL_NO_SURFACE) {
        SLOGE("eglCreateWindowSurface failed: 0x%x", eglGetError());
        sink_destroy(sink);
        return STRATUM_E_PLATFORM;
    }

    const EGLint context_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    sink->context = eglCreateContext(sink->display, sink->config, EGL_NO_CONTEXT, context_attribs);
    if (sink->context == EGL_NO_CONTEXT) {
        SLOGE("eglCreateContext(ES3) failed: 0x%x", eglGetError());
        sink_destroy(sink);
        return STRATUM_E_UNSUPPORTED;
    }
    if (!bind_current(sink)) {
        SLOGE("eglMakeCurrent failed: 0x%x", eglGetError());
        sink_destroy(sink);
        return STRATUM_E_PLATFORM;
    }

    EGLint width = 0;
    EGLint height = 0;
    eglQuerySurface(sink->display, sink->surface, EGL_WIDTH, &width);
    eglQuerySurface(sink->display, sink->surface, EGL_HEIGHT, &height);
    sink->width = width;
    sink->height = height;
    /* Release before handing the sink out: the frame loop thread owns the
     * context from now on and binds it itself in acquire(). */
    release_current(sink);

    slot->size = sizeof(PresentSinkV1);
    slot->kind = STRATUM_SINK_EGL;
    slot->self = sink;
    slot->resize = &sink_resize;
    slot->acquire = &sink_acquire;
    slot->present = &sink_present;
    slot->query_refresh_hz = &sink_query_refresh_hz;
    slot->clear = &sink_clear;
    slot->destroy = &sink_destroy;

    SLOGI("EGL sink ready: EGL %d.%d %dx%d", static_cast<int>(major), static_cast<int>(minor),
          static_cast<int>(width), static_cast<int>(height));
    return STRATUM_OK;
}

void egl_sink_fill_caps(PresentSinkV1* sink, stratum_caps* caps) {
    if (!sink_valid(sink) || caps == nullptr) {
        return;
    }
    auto* egl = static_cast<EglSink*>(sink->self);
    if (egl == nullptr || egl->context == EGL_NO_CONTEXT) {
        return;
    }
    if (!bind_current(egl)) {
        SLOGW("caps probe: eglMakeCurrent failed");
        return;
    }
    copy_into(caps->renderer, sizeof(caps->renderer),
              reinterpret_cast<const char*>(glGetString(GL_RENDERER)));
    copy_into(caps->vendor, sizeof(caps->vendor),
              reinterpret_cast<const char*>(glGetString(GL_VENDOR)));
    copy_into(caps->gl_version, sizeof(caps->gl_version),
              reinterpret_cast<const char*>(glGetString(GL_VERSION)));

    GLint major = 0;
    GLint minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (major == 0) {
        /* GLES2 contexts do not answer GL_MAJOR_VERSION; parse the string. */
        const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
        if (version != nullptr) {
            int parsed_major = 0;
            int parsed_minor = 0;
            if (std::sscanf(version, "OpenGL ES %d.%d", &parsed_major, &parsed_minor) == 2) {
                major = parsed_major;
                minor = parsed_minor;
            }
        }
    }
    caps->gl_es_major = major;
    caps->gl_es_minor = minor;
}

}  // namespace stratum
