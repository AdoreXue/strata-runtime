#include "presenter.h"

#include "internal.h"

#include <GLES3/gl3.h>

#include <cstring>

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

void copy_into(char* dst, size_t dst_size, const char* src) {
    if (dst == nullptr || dst_size == 0) {
        return;
    }
    if (src == nullptr) {
        dst[0] = '\0';
        return;
    }
    size_t len = strlen(src);
    if (len >= dst_size) {
        len = dst_size - 1;
    }
    memcpy(dst, src, len);
    dst[len] = '\0';
}

}  // namespace

stratum_status presenter_create(ANativeWindow* window, Presenter** out_presenter) {
    if (window == nullptr || out_presenter == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    *out_presenter = nullptr;

    Presenter* presenter = new (std::nothrow) Presenter();
    if (presenter == nullptr) {
        return STRATUM_E_OUT_OF_MEMORY;
    }

    presenter->display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (presenter->display == EGL_NO_DISPLAY) {
        SLOGE("eglGetDisplay failed");
        delete presenter;
        return STRATUM_E_PLATFORM;
    }

    EGLint major = 0;
    EGLint minor = 0;
    if (eglInitialize(presenter->display, &major, &minor) != EGL_TRUE) {
        SLOGE("eglInitialize failed: 0x%x", eglGetError());
        delete presenter;
        return STRATUM_E_PLATFORM;
    }
    SLOGI("EGL %d.%d initialized", static_cast<int>(major), static_cast<int>(minor));

    if (eglBindAPI(EGL_OPENGL_ES_API) != EGL_TRUE) {
        SLOGE("eglBindAPI(ES) failed: 0x%x", eglGetError());
        presenter_destroy(presenter);
        return STRATUM_E_PLATFORM;
    }

    EGLint config_count = 0;
    if (eglChooseConfig(presenter->display, kConfigAttribs, &presenter->config, 1,
                        &config_count) != EGL_TRUE ||
        config_count < 1) {
        SLOGE("eglChooseConfig found no ES3 RGBA8888 config: 0x%x", eglGetError());
        presenter_destroy(presenter);
        return STRATUM_E_UNSUPPORTED;
    }

    presenter->window = window;
    presenter->surface = eglCreateWindowSurface(presenter->display, presenter->config, window,
                                                nullptr);
    if (presenter->surface == EGL_NO_SURFACE) {
        SLOGE("eglCreateWindowSurface failed: 0x%x", eglGetError());
        presenter_destroy(presenter);
        return STRATUM_E_PLATFORM;
    }

    const EGLint context_attribs[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    presenter->context =
        eglCreateContext(presenter->display, presenter->config, EGL_NO_CONTEXT, context_attribs);
    if (presenter->context == EGL_NO_CONTEXT) {
        SLOGE("eglCreateContext(ES3) failed: 0x%x", eglGetError());
        presenter_destroy(presenter);
        return STRATUM_E_UNSUPPORTED;
    }

    if (eglMakeCurrent(presenter->display, presenter->surface, presenter->surface,
                       presenter->context) != EGL_TRUE) {
        SLOGE("eglMakeCurrent failed: 0x%x", eglGetError());
        presenter_destroy(presenter);
        return STRATUM_E_PLATFORM;
    }

    EGLint width = 0;
    EGLint height = 0;
    eglQuerySurface(presenter->display, presenter->surface, EGL_WIDTH, &width);
    eglQuerySurface(presenter->display, presenter->surface, EGL_HEIGHT, &height);
    presenter->width = width;
    presenter->height = height;
    SLOGI("presenter ready: %dx%d", static_cast<int>(width), static_cast<int>(height));

    *out_presenter = presenter;
    return STRATUM_OK;
}

void presenter_probe_caps(Presenter* presenter, stratum_caps* caps) {
    if (presenter == nullptr || caps == nullptr || presenter->context == EGL_NO_CONTEXT) {
        return;
    }
    if (eglMakeCurrent(presenter->display, presenter->surface, presenter->surface,
                       presenter->context) != EGL_TRUE) {
        SLOGW("probe: eglMakeCurrent failed");
        return;
    }
    const char* version = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    const char* renderer = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* vendor = reinterpret_cast<const char*>(glGetString(GL_VENDOR));

    copy_into(caps->gl_version, sizeof(caps->gl_version), version);
    copy_into(caps->renderer, sizeof(caps->renderer), renderer);
    copy_into(caps->vendor, sizeof(caps->vendor), vendor);

    int major = 0;
    int minor = 0;
    glGetIntegerv(GL_MAJOR_VERSION, &major);
    glGetIntegerv(GL_MINOR_VERSION, &minor);
    if (major <= 0) {
        /* GLES 2 contexts do not expose GL_MAJOR_VERSION; parse the string. */
        major = 2;
        minor = 0;
        if (version != nullptr && strncmp(version, "OpenGL ES 3.", 12) == 0 &&
            version[12] >= '0' && version[12] <= '9') {
            major = 3;
            minor = version[12] - '0';
        }
    }
    caps->gl_es_major = major;
    caps->gl_es_minor = minor;
    caps->size = sizeof(stratum_caps);
}

stratum_status presenter_present(Presenter* presenter) {
    if (presenter == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    if (presenter->context == EGL_NO_CONTEXT || presenter->surface == EGL_NO_SURFACE) {
        return STRATUM_E_NOT_INITIALIZED;
    }
    if (eglMakeCurrent(presenter->display, presenter->surface, presenter->surface,
                       presenter->context) != EGL_TRUE) {
        return STRATUM_E_PLATFORM;
    }

    glViewport(0, 0, presenter->width, presenter->height);
    glClearColor(presenter->clear[0], presenter->clear[1], presenter->clear[2],
                 presenter->clear[3]);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    /* The single swap point of the whole runtime. Nothing else may call this. */
    if (eglSwapBuffers(presenter->display, presenter->surface) != EGL_TRUE) {
        return STRATUM_E_PLATFORM;
    }
    presenter->frames += 1;
    return STRATUM_OK;
}

void presenter_destroy(Presenter* presenter) {
    if (presenter == nullptr) {
        return;
    }
    if (presenter->display != EGL_NO_DISPLAY) {
        eglMakeCurrent(presenter->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        if (presenter->context != EGL_NO_CONTEXT) {
            eglDestroyContext(presenter->display, presenter->context);
            presenter->context = EGL_NO_CONTEXT;
        }
        if (presenter->surface != EGL_NO_SURFACE) {
            eglDestroySurface(presenter->display, presenter->surface);
            presenter->surface = EGL_NO_SURFACE;
        }
        eglTerminate(presenter->display);
        presenter->display = EGL_NO_DISPLAY;
    }
    if (presenter->window != nullptr) {
        ANativeWindow_release(presenter->window);
        presenter->window = nullptr;
    }
    delete presenter;
}

}  // namespace stratum
