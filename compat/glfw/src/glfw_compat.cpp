/* Strata GLFW 3.3 compatibility layer (ADR-0016).
 *
 * Goal: an unmodified GLFW program (LWJGL, Minecraft's bootstrap) runs on the
 * Strata core without knowing it is not on desktop GLFW.
 *
 * What this layer does NOT do, on purpose:
 *   - create a surface or a GL context. The host creates the presenter from its
 *     own SurfaceView; this layer wraps it via stratum_runtime_current_presenter.
 *   - swap anywhere but through stratum_presenter_present (ADR-0003: one swap
 *     point, owned by the core).
 *
 * Frame contract (the one gotcha): the core releases the EGL context after every
 * swap and re-binds it in begin_frame. So glfwSwapBuffers presents first and then
 * re-binds, which keeps the desktop "context is current between swaps" illusion
 * alive for the next frame.
 *
 * The subset is real; the rest is a safe stub that fails the way desktop GLFW
 * fails on an unsupported platform (GLFW_API_UNAVAILABLE / NULL / 0), never by
 * crashing a renderer that probed for a feature.
 */
/* The GLFW header wants the Vulkan types visible when it is included without
 * GLFW_INCLUDE_VULKAN; include them first and skip GL headers entirely, this
 * layer issues no GL calls of its own. Where Vulkan headers are absent (the
 * host test build) opaque stand-ins are enough: nothing here dereferences one. */
#define GLFW_INCLUDE_NONE
#include "glfw_vk_types.h"

#include <GLFW/glfw3.h>
#include <strata/glfw_bridge.h>
#include <strata/strata.h>

#include <dlfcn.h>

#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

/* --------------------------------------------------------------- EGL access */

/* Only used to answer glfwGetProcAddress. We deliberately avoid linking libEGL
 * headers: one function pointer is all we need. */
typedef void (*GlProc)(void);
typedef GlProc (*EglGetProcAddressFn)(const char* name);

/* Resolved lazily: libEGL is already loaded in this process (the core links it),
 * and a dlsym lookup keeps this layer free of a hard libEGL dependency. */
GlProc lookup_gl_proc(const char* name) {
    static EglGetProcAddressFn fn = nullptr;
    static bool tried = false;
    if (!tried) {
        tried = true;
        fn = reinterpret_cast<EglGetProcAddressFn>(dlsym(RTLD_DEFAULT, "eglGetProcAddress"));
    }
    return fn != nullptr ? fn(name) : nullptr;
}

struct GLFWmonitor {
    int unused = 0;
};

struct GLFWcursor {
    int shape = 0;
};

struct GLFWwindow {
    uint64_t presenter = STRATUM_HANDLE_NULL;
    int32_t width = 0;
    int32_t height = 0;
    int32_t fb_width = 0;
    int32_t fb_height = 0;
    float content_scale = 1.0f;
    bool should_close = false;
    bool visible = true;
    bool focused = true;
    bool iconified = false;
    bool maximized = false;
    bool decorated = true;
    bool resizable = true;
    bool floating = false;
    bool hovered = true;
    bool context_current = false;
    int32_t swap_interval = 1;
    int32_t cursor_mode = GLFW_CURSOR_NORMAL;
    bool raw_motion = false;
    bool sticky_keys = false;
    bool sticky_buttons = false;
    bool lock_keys = false;
    std::string title = "Strata";
    std::string clipboard;
    void* user = nullptr;
    GLFWcursor* cursor = nullptr;
    double cursor_x = 0.0;
    double cursor_y = 0.0;
    unsigned char keys[GLFW_KEY_LAST + 1];
    unsigned char buttons[GLFW_MOUSE_BUTTON_LAST + 1];

    GLFWkeyfun f_key = nullptr;
    GLFWcharfun f_char = nullptr;
    GLFWcharmodsfun f_charmods = nullptr;
    GLFWmousebuttonfun f_mouse_button = nullptr;
    GLFWcursorposfun f_cursor_pos = nullptr;
    GLFWcursorenterfun f_cursor_enter = nullptr;
    GLFWscrollfun f_scroll = nullptr;
    GLFWdropfun f_drop = nullptr;
    GLFWframebuffersizefun f_fb_size = nullptr;
    GLFWwindowsizefun f_win_size = nullptr;
    GLFWwindowfocusfun f_focus = nullptr;
    GLFWwindowiconifyfun f_iconify = nullptr;
    GLFWwindowclosefun f_close = nullptr;
    GLFWwindowrefreshfun f_refresh = nullptr;
    GLFWwindowmaximizefun f_maximize = nullptr;
    GLFWwindowcontentscalefun f_content_scale = nullptr;
    GLFWwindowposfun f_pos = nullptr;
};

namespace {

enum {
    kMaxKeys = GLFW_KEY_LAST + 1,
    kMaxButtons = GLFW_MOUSE_BUTTON_LAST + 1,
    kEventQueueSize = 512,
};

const char* kVersionString = "3.3.9 Strata 0.1.0";

/* ------------------------------------------------------------------- events */

struct Event {
    int32_t type = 0;
    int32_t a = 0;
    int32_t b = 0;
    int32_t c = 0;
    double x = 0.0;
    double y = 0.0;
};

enum EventType {
    kEventKey = 1,
    kEventChar,
    kEventMouseButton,
    kEventCursor,
    kEventScroll,
    kEventResize,
    kEventFocus,
};

std::mutex g_event_mutex;
std::condition_variable g_event_cv;
Event g_events[kEventQueueSize];
int g_event_head = 0;
int g_event_tail = 0;
bool g_events_posted = false;
uint64_t g_events_dropped = 0;

void push_event(const Event& ev) {
    std::lock_guard<std::mutex> lock(g_event_mutex);
    const int next = (g_event_tail + 1) % kEventQueueSize;
    if (next == g_event_head) {
        ++g_events_dropped;
        return;
    }
    g_events[g_event_tail] = ev;
    g_event_tail = next;
    g_events_posted = true;
    g_event_cv.notify_all();
}

bool pop_event(Event* out) {
    std::lock_guard<std::mutex> lock(g_event_mutex);
    if (g_event_head == g_event_tail) {
        return false;
    }
    *out = g_events[g_event_head];
    g_event_head = (g_event_head + 1) % kEventQueueSize;
    return true;
}

/* ------------------------------------------------------------- error report */

int g_error_code = GLFW_NO_ERROR;
std::mutex g_error_mutex;
char g_error_desc[512];
GLFWerrorfun g_error_callback = nullptr;

void report_error(int code, const char* desc) {
    {
        std::lock_guard<std::mutex> lock(g_error_mutex);
        g_error_code = code;
        std::snprintf(g_error_desc, sizeof(g_error_desc), "%s", desc == nullptr ? "" : desc);
    }
    if (g_error_callback != nullptr) {
        g_error_callback(code, g_error_desc);
    }
}

/* ------------------------------------------------------------------- window */


GLFWwindow g_window;
bool g_initialized = false;
double g_time_offset = 0.0;
double g_timer_start = 0.0;

/* Hints: only those with an observable effect are kept. */
constexpr int kHintSlots = 32;
int g_hint_key[kHintSlots];
int g_hint_value[kHintSlots];
int g_hint_count = 0;
std::string g_hint_string;

int hint_get(int key, int fallback) {
    for (int i = 0; i < g_hint_count; ++i) {
        if (g_hint_key[i] == key) {
            return g_hint_value[i];
        }
    }
    return fallback;
}

void hint_set(int key, int value) {
    for (int i = 0; i < g_hint_count; ++i) {
        if (g_hint_key[i] == key) {
            g_hint_value[i] = value;
            return;
        }
    }
    if (g_hint_count < kHintSlots) {
        g_hint_key[g_hint_count] = key;
        g_hint_value[g_hint_count] = value;
        ++g_hint_count;
    }
}

bool presenter_alive(uint64_t handle) {
    int32_t width = 0;
    int32_t height = 0;
    return stratum_presenter_get_size(handle, &width, &height) == STRATUM_OK;
}

uint64_t active_presenter() {
    if (g_window.presenter != STRATUM_HANDLE_NULL && presenter_alive(g_window.presenter)) {
        return g_window.presenter;
    }
    uint64_t current = STRATUM_HANDLE_NULL;
    if (stratum_runtime_current_presenter(&current) == STRATUM_OK) {
        g_window.presenter = current;
        return current;
    }
    return STRATUM_HANDLE_NULL;
}

/* The surface is the host's, so "window size" always follows the presenter.
 * This is the single place a resize is noticed: the sink is what actually
 * changes geometry (the host resized it, or glfwSetWindowSize asked for it), so
 * the presenter is the source of truth and the size callbacks fire here, once,
 * when polling. Getters pass notify = false: reading a size must not fire
 * callbacks. */
void sync_size(bool notify) {
    const uint64_t presenter = active_presenter();
    if (presenter == STRATUM_HANDLE_NULL) {
        return;
    }
    int32_t width = 0;
    int32_t height = 0;
    if (stratum_presenter_get_size(presenter, &width, &height) != STRATUM_OK) {
        return;
    }
    if (width == g_window.width && height == g_window.height) {
        return;
    }
    g_window.width = width;
    g_window.height = height;
    g_window.fb_width = width;
    g_window.fb_height = height;
    if (!notify) {
        return;
    }
    if (g_window.f_win_size != nullptr) {
        g_window.f_win_size(&g_window, width, height);
    }
    if (g_window.f_fb_size != nullptr) {
        g_window.f_fb_size(&g_window, width, height);
    }
}

bool bind_context() {
    const uint64_t presenter = active_presenter();
    if (presenter == STRATUM_HANDLE_NULL) {
        report_error(GLFW_NO_WINDOW_CONTEXT, "Strata has no live presenter; the host must create one first");
        return false;
    }
    const stratum_status status = stratum_presenter_begin_frame(presenter);
    if (status != STRATUM_OK) {
        char text[128];
        std::snprintf(text, sizeof(text), "stratum_presenter_begin_frame failed (%d)", static_cast<int>(status));
        report_error(GLFW_PLATFORM_ERROR, text);
        g_window.context_current = false;
        return false;
    }
    g_window.context_current = true;
    return true;
}

double monotonic_seconds() {
    return std::chrono::duration<double>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

/* ------------------------------------------------------------- input gluing */

void set_key_state(int key, int action) {
    if (key < 0 || key > GLFW_KEY_LAST) {
        return;
    }
    if (action == GLFW_PRESS) {
        g_window.keys[key] = 1;
    } else if (action == GLFW_RELEASE) {
        g_window.keys[key] = 0;
    }
}

void set_button_state(int button, int action) {
    if (button < 0 || button > GLFW_MOUSE_BUTTON_LAST) {
        return;
    }
    if (action == GLFW_PRESS) {
        g_window.buttons[button] = 1;
    } else if (action == GLFW_RELEASE) {
        g_window.buttons[button] = 0;
    }
}

/* --------------------------------------------------------------- dispatch */

void dispatch(const Event& ev) {
    switch (ev.type) {
        case kEventKey:
            set_key_state(ev.a, ev.b);
            if (g_window.f_key != nullptr) {
                g_window.f_key(&g_window, ev.a, ev.a, ev.b, ev.c);
            }
            break;
        case kEventChar:
            if (g_window.f_char != nullptr) {
                g_window.f_char(&g_window, static_cast<unsigned int>(ev.a));
            }
            if (g_window.f_charmods != nullptr) {
                g_window.f_charmods(&g_window, static_cast<unsigned int>(ev.a), 0);
            }
            break;
        case kEventMouseButton:
            set_button_state(ev.a, ev.b);
            if (g_window.f_mouse_button != nullptr) {
                g_window.f_mouse_button(&g_window, ev.a, ev.b, ev.c);
            }
            break;
        case kEventCursor:
            g_window.cursor_x = ev.x;
            g_window.cursor_y = ev.y;
            if (g_window.f_cursor_pos != nullptr) {
                g_window.f_cursor_pos(&g_window, ev.x, ev.y);
            }
            break;
        case kEventScroll:
            if (g_window.f_scroll != nullptr) {
                g_window.f_scroll(&g_window, ev.x, ev.y);
            }
            break;
        case kEventResize:
            /* The sink is the source of truth; re-read it and notify. */
            sync_size(true);
            break;
        case kEventFocus: {
            const bool focused = ev.a != 0;
            if (focused != g_window.focused) {
                g_window.focused = focused;
                if (g_window.f_focus != nullptr) {
                    g_window.f_focus(&g_window, focused ? GLFW_TRUE : GLFW_FALSE);
                }
            }
            break;
        }
        default:
            break;
    }
}

bool pump_one() {
    Event ev;
    if (!pop_event(&ev)) {
        return false;
    }
    dispatch(ev);
    return true;
}

/* ----------------------------------------------------------------- monitor */

GLFWvidmode g_video_mode{};
GLFWmonitor g_monitor;

void refresh_video_mode() {
    const uint64_t presenter = active_presenter();
    float hz = 60.0f;
    if (presenter != STRATUM_HANDLE_NULL) {
        stratum_presenter_refresh_hz(presenter, &hz);
    }
    int32_t width = g_window.width > 0 ? g_window.width : 1080;
    int32_t height = g_window.height > 0 ? g_window.height : 2400;
    g_video_mode.width = width;
    g_video_mode.height = height;
    g_video_mode.redBits = 8;
    g_video_mode.greenBits = 8;
    g_video_mode.blueBits = 8;
    g_video_mode.refreshRate = static_cast<int>(hz + 0.5f);
}

GLFWmonitor* primary_monitor() {
    refresh_video_mode();
    return &g_monitor;
}

/* A curated ES 3.x extension list. Real GLFW asks the driver; here the driver is
 * the core's EGL context, which we cannot query from this layer, so we answer
 * with the extensions a GLES 3.2 driver on Android reliably exposes. Probe
 * results only ever add capability, so an extra "true" is safe, a false negative
 * is not -- hence the list is generous but limited to real ES extensions. */
const char* const kExtensions[] = {
    "GL_OES_EGL_image",
    "GL_OES_EGL_image_external",
    "GL_OES_EGL_sync",
    "GL_KHR_debug",
    "GL_KHR_texture_compression_astc_ldr",
    "GL_KHR_blend_equation_advanced",
    "GL_EXT_texture_compression_s3tc",
    "GL_EXT_texture_filter_anisotropic",
    "GL_EXT_sRGB",
    "GL_EXT_disjoint_timer_query",
    "GL_EXT_buffer_storage",
    "GL_EXT_texture_storage",
    "GL_EXT_multisampled_render_to_texture",
    "GL_EXT_robustness",
    "GL_EXT_shader_framebuffer_fetch",
    "GL_ANDROID_extension_pack_es31a",
    "GL_NV_texture_barrier",
    "GL_QCOM_alpha_test",
    "GL_QCOM_binning_control",
};

}  // namespace

/* =====================================================  public GLFW surface */

extern "C" {

/* ------------------------------------------------------------- lifecycle */

/* Whether a GLFW window has been created. Distinct from "a presenter is bound":
 * the host may bind its presenter before any window exists (and the self test
 * does exactly that), which must not look like a second window. */
bool g_have_window = false;

int glfwInit(void) {
    if (g_initialized) {
        return GLFW_TRUE;
    }
    if (stratum_runtime_abi_string() == nullptr) {
        report_error(GLFW_NOT_INITIALIZED, "the Strata core is not loaded");
        return GLFW_FALSE;
    }
    g_timer_start = monotonic_seconds();
    g_time_offset = 0.0;
    g_hint_count = 0;
    g_window = GLFWwindow{};
    g_window.presenter = STRATUM_HANDLE_NULL;
    g_window.content_scale = 1.0f;
    g_window.swap_interval = 1;
    g_window.cursor_mode = GLFW_CURSOR_NORMAL;
    g_window.decorated = true;
    g_window.resizable = true;
    g_window.visible = true;
    g_window.focused = true;
    g_window.hovered = true;
    std::memset(g_window.keys, 0, sizeof(g_window.keys));
    std::memset(g_window.buttons, 0, sizeof(g_window.buttons));
    g_initialized = true;
    if (stratum_runtime_current_presenter(&g_window.presenter) != STRATUM_OK) {
        g_window.presenter = STRATUM_HANDLE_NULL;
    }
    sync_size(false);
    refresh_video_mode();
    return GLFW_TRUE;
}

void glfwTerminate(void) {
    if (!g_initialized) {
        return;
    }
    g_window.context_current = false;
    g_window.presenter = STRATUM_HANDLE_NULL;
    g_initialized = false;
    std::lock_guard<std::mutex> lock(g_event_mutex);
    g_event_head = g_event_tail;
}

void glfwGetVersion(int* major, int* minor, int* rev) {
    if (major != nullptr) {
        *major = GLFW_VERSION_MAJOR;
    }
    if (minor != nullptr) {
        *minor = GLFW_VERSION_MINOR;
    }
    if (rev != nullptr) {
        *rev = GLFW_VERSION_REVISION;
    }
}

const char* glfwGetVersionString(void) { return kVersionString; }

int glfwGetError(const char** description) {
    std::lock_guard<std::mutex> lock(g_error_mutex);
    const int code = g_error_code;
    if (description != nullptr) {
        *description = code == GLFW_NO_ERROR ? nullptr : g_error_desc;
    }
    g_error_code = GLFW_NO_ERROR;
    return code;
}

GLFWerrorfun glfwSetErrorCallback(GLFWerrorfun callback) {
    GLFWerrorfun previous = g_error_callback;
    g_error_callback = callback;
    return previous;
}

/* ---------------------------------------------------------------- monitors */

GLFWmonitor** glfwGetMonitors(int* count) {
    static GLFWmonitor* list[1] = {&g_monitor};
    if (count != nullptr) {
        *count = 1;
    }
    refresh_video_mode();
    return list;
}

GLFWmonitor* glfwGetPrimaryMonitor(void) { return primary_monitor(); }

void glfwGetMonitorPos(GLFWmonitor* monitor, int* xpos, int* ypos) {
    (void)monitor;
    if (xpos != nullptr) {
        *xpos = 0;
    }
    if (ypos != nullptr) {
        *ypos = 0;
    }
}

void glfwGetMonitorWorkarea(GLFWmonitor* monitor, int* xpos, int* ypos, int* width, int* height) {
    (void)monitor;
    refresh_video_mode();
    if (xpos != nullptr) {
        *xpos = 0;
    }
    if (ypos != nullptr) {
        *ypos = 0;
    }
    if (width != nullptr) {
        *width = g_video_mode.width;
    }
    if (height != nullptr) {
        *height = g_video_mode.height;
    }
}

void glfwGetMonitorPhysicalSize(GLFWmonitor* monitor, int* width_mm, int* height_mm) {
    (void)monitor;
    if (width_mm != nullptr) {
        *width_mm = 0;
    }
    if (height_mm != nullptr) {
        *height_mm = 0;
    }
}

void glfwGetMonitorContentScale(GLFWmonitor* monitor, float* xscale, float* yscale) {
    (void)monitor;
    if (xscale != nullptr) {
        *xscale = 1.0f;
    }
    if (yscale != nullptr) {
        *yscale = 1.0f;
    }
}

const char* glfwGetMonitorName(GLFWmonitor* monitor) {
    (void)monitor;
    return "Strata display";
}

void glfwSetMonitorUserPointer(GLFWmonitor* monitor, void* pointer) {
    (void)monitor;
    (void)pointer;
}

void* glfwGetMonitorUserPointer(GLFWmonitor* monitor) {
    (void)monitor;
    return nullptr;
}

GLFWmonitorfun glfwSetMonitorCallback(GLFWmonitorfun callback) {
    (void)callback;
    return nullptr;
}

const GLFWvidmode* glfwGetVideoModes(GLFWmonitor* monitor, int* count) {
    (void)monitor;
    refresh_video_mode();
    if (count != nullptr) {
        *count = 1;
    }
    return &g_video_mode;
}

const GLFWvidmode* glfwGetVideoMode(GLFWmonitor* monitor) {
    (void)monitor;
    refresh_video_mode();
    return &g_video_mode;
}

void glfwSetGamma(GLFWmonitor* monitor, float gamma) {
    (void)monitor;
    (void)gamma;
}

const GLFWgammaramp* glfwGetGammaRamp(GLFWmonitor* monitor) {
    (void)monitor;
    return nullptr;
}

void glfwSetGammaRamp(GLFWmonitor* monitor, const GLFWgammaramp* ramp) {
    (void)monitor;
    (void)ramp;
}

/* ------------------------------------------------------------------ window */

void glfwDefaultWindowHints(void) { g_hint_count = 0; }

void glfwWindowHint(int hint, int value) { hint_set(hint, value); }

void glfwInitHint(int hint, int value) { hint_set(hint, value); }

void glfwWindowHintString(int hint, const char* value) {
    (void)hint;
    if (value != nullptr) {
        g_hint_string = value;
    }
}

GLFWwindow* glfwCreateWindow(int width, int height, const char* title, GLFWmonitor* monitor,
                             GLFWwindow* share) {
    (void)monitor;
    (void)share;
    if (!g_initialized) {
        report_error(GLFW_NOT_INITIALIZED, "glfwCreateWindow called before glfwInit");
        return nullptr;
    }
    if (g_have_window) {
        report_error(GLFW_INVALID_VALUE, "only one Strata window exists: the host owns the surface");
        return nullptr;
    }
    uint64_t presenter = STRATUM_HANDLE_NULL;
    if (stratum_runtime_current_presenter(&presenter) != STRATUM_OK) {
        report_error(GLFW_NO_WINDOW_CONTEXT,
                     "the host has not created a presenter yet; the surface comes from the app");
        return nullptr;
    }
    g_window.presenter = presenter;
    g_window.visible = hint_get(GLFW_VISIBLE, GLFW_TRUE) != GLFW_FALSE;
    g_window.resizable = hint_get(GLFW_RESIZABLE, GLFW_TRUE) != GLFW_FALSE;
    g_window.decorated = hint_get(GLFW_DECORATED, GLFW_TRUE) != GLFW_FALSE;
    g_window.floating = hint_get(GLFW_FLOATING, GLFW_FALSE) != GLFW_FALSE;
    g_window.should_close = false;
    g_window.context_current = false;
    g_window.user = nullptr;
    g_window.width = width;
    g_window.height = height;
    g_window.fb_width = width;
    g_window.fb_height = height;
    if (title != nullptr) {
        g_window.title = title;
    }
    sync_size(false);
    if (g_window.width <= 0 || g_window.height <= 0) {
        /* The host has not measured the surface yet; ask the sink next frame. */
        int32_t measured_width = 0;
        int32_t measured_height = 0;
        if (stratum_presenter_get_size(presenter, &measured_width, &measured_height) == STRATUM_OK) {
            g_window.width = measured_width;
            g_window.height = measured_height;
            g_window.fb_width = measured_width;
            g_window.fb_height = measured_height;
        }
    }
    refresh_video_mode();
    g_have_window = true;
    return &g_window;
}

void glfwDestroyWindow(GLFWwindow* window) {
    if (window == nullptr) {
        return;
    }
    window->context_current = false;
    window->presenter = STRATUM_HANDLE_NULL;
    g_have_window = false;
}

int glfwWindowShouldClose(GLFWwindow* window) {
    if (window == nullptr) {
        return GLFW_TRUE;
    }
    return window->should_close ? GLFW_TRUE : GLFW_FALSE;
}

void glfwSetWindowShouldClose(GLFWwindow* window, int value) {
    if (window != nullptr) {
        window->should_close = value != GLFW_FALSE;
    }
}

void glfwSetWindowTitle(GLFWwindow* window, const char* title) {
    if (window != nullptr && title != nullptr) {
        window->title = title;
    }
}

void glfwSetWindowIcon(GLFWwindow* window, int count, const GLFWimage* images) {
    (void)window;
    (void)count;
    (void)images;
}

void glfwGetWindowPos(GLFWwindow* window, int* xpos, int* ypos) {
    (void)window;
    if (xpos != nullptr) {
        *xpos = 0;
    }
    if (ypos != nullptr) {
        *ypos = 0;
    }
}

void glfwSetWindowPos(GLFWwindow* window, int xpos, int ypos) {
    (void)window;
    (void)xpos;
    (void)ypos;
}

void glfwGetWindowSize(GLFWwindow* window, int* width, int* height) {
    if (window == nullptr) {
        return;
    }
    sync_size(false);
    if (width != nullptr) {
        *width = window->width;
    }
    if (height != nullptr) {
        *height = window->height;
    }
}

void glfwSetWindowSizeLimits(GLFWwindow* window, int minwidth, int minheight, int maxwidth,
                             int maxheight) {
    (void)window;
    (void)minwidth;
    (void)minheight;
    (void)maxwidth;
    (void)maxheight;
}

void glfwSetWindowAspectRatio(GLFWwindow* window, int numer, int denom) {
    (void)window;
    (void)numer;
    (void)denom;
}

void glfwSetWindowSize(GLFWwindow* window, int width, int height) {
    if (window == nullptr) {
        return;
    }
    const uint64_t presenter = active_presenter();
    if (presenter == STRATUM_HANDLE_NULL) {
        return;
    }
    const stratum_status status =
        stratum_presenter_resize(presenter, width, height);
    if (status != STRATUM_OK) {
        report_error(GLFW_PLATFORM_ERROR, "stratum_presenter_resize failed");
        return;
    }
    /* The sink now reports the new size; sync_size fires the callbacks once. */
    sync_size(true);
}

void glfwGetFramebufferSize(GLFWwindow* window, int* width, int* height) {
    if (window == nullptr) {
        return;
    }
    sync_size(false);
    if (width != nullptr) {
        *width = window->fb_width;
    }
    if (height != nullptr) {
        *height = window->fb_height;
    }
}

void glfwGetWindowFrameSize(GLFWwindow* window, int* left, int* top, int* right, int* bottom) {
    (void)window;
    if (left != nullptr) {
        *left = 0;
    }
    if (top != nullptr) {
        *top = 0;
    }
    if (right != nullptr) {
        *right = 0;
    }
    if (bottom != nullptr) {
        *bottom = 0;
    }
}

void glfwGetWindowContentScale(GLFWwindow* window, float* xscale, float* yscale) {
    const float scale = window != nullptr ? window->content_scale : 1.0f;
    if (xscale != nullptr) {
        *xscale = scale;
    }
    if (yscale != nullptr) {
        *yscale = scale;
    }
}

float glfwGetWindowOpacity(GLFWwindow* window) {
    (void)window;
    return 1.0f;
}

void glfwSetWindowOpacity(GLFWwindow* window, float opacity) {
    (void)window;
    (void)opacity;
}

void glfwIconifyWindow(GLFWwindow* window) {
    if (window != nullptr) {
        window->iconified = true;
        if (window->f_iconify != nullptr) {
            window->f_iconify(window, GLFW_TRUE);
        }
    }
}

void glfwRestoreWindow(GLFWwindow* window) {
    if (window != nullptr) {
        window->iconified = false;
        window->maximized = false;
        if (window->f_iconify != nullptr) {
            window->f_iconify(window, GLFW_FALSE);
        }
    }
}

void glfwMaximizeWindow(GLFWwindow* window) {
    if (window != nullptr) {
        window->maximized = true;
        if (window->f_maximize != nullptr) {
            window->f_maximize(window, GLFW_TRUE);
        }
    }
}

void glfwShowWindow(GLFWwindow* window) {
    if (window != nullptr) {
        window->visible = true;
    }
}

void glfwHideWindow(GLFWwindow* window) {
    if (window != nullptr) {
        window->visible = false;
    }
}

void glfwFocusWindow(GLFWwindow* window) {
    if (window != nullptr && !window->focused) {
        window->focused = true;
        if (window->f_focus != nullptr) {
            window->f_focus(window, GLFW_TRUE);
        }
    }
}

void glfwRequestWindowAttention(GLFWwindow* window) { (void)window; }

GLFWmonitor* glfwGetWindowMonitor(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

void glfwSetWindowMonitor(GLFWwindow* window, GLFWmonitor* monitor, int xpos, int ypos, int width,
                          int height, int refresh_rate) {
    (void)monitor;
    (void)xpos;
    (void)ypos;
    (void)refresh_rate;
    if (window != nullptr && width > 0 && height > 0) {
        glfwSetWindowSize(window, width, height);
    }
}

int glfwGetWindowAttrib(GLFWwindow* window, int attrib) {
    if (window == nullptr) {
        return 0;
    }
    switch (attrib) {
        case GLFW_FOCUSED:
            return window->focused ? GLFW_TRUE : GLFW_FALSE;
        case GLFW_ICONIFIED:
            return window->iconified ? GLFW_TRUE : GLFW_FALSE;
        case GLFW_VISIBLE:
            return window->visible ? GLFW_TRUE : GLFW_FALSE;
        case GLFW_RESIZABLE:
            return window->resizable ? GLFW_TRUE : GLFW_FALSE;
        case GLFW_DECORATED:
            return window->decorated ? GLFW_TRUE : GLFW_FALSE;
        case GLFW_FLOATING:
            return window->floating ? GLFW_TRUE : GLFW_FALSE;
        case GLFW_MAXIMIZED:
            return window->maximized ? GLFW_TRUE : GLFW_FALSE;
        case GLFW_HOVERED:
            return window->hovered ? GLFW_TRUE : GLFW_FALSE;
        case GLFW_FOCUS_ON_SHOW:
        case GLFW_TRANSPARENT_FRAMEBUFFER:
            return GLFW_FALSE;
        case GLFW_CLIENT_API:
            return GLFW_OPENGL_ES_API;
        case GLFW_CONTEXT_CREATION_API:
            return GLFW_EGL_CONTEXT_API;
        case GLFW_CONTEXT_VERSION_MAJOR:
            return 3;
        case GLFW_CONTEXT_VERSION_MINOR:
            return 0;
        case GLFW_CONTEXT_ROBUSTNESS:
            return GLFW_NO_ROBUSTNESS;
        case GLFW_CONTEXT_RELEASE_BEHAVIOR:
            return GLFW_ANY_RELEASE_BEHAVIOR;
        case GLFW_OPENGL_PROFILE:
            return GLFW_OPENGL_ANY_PROFILE;
        case GLFW_DOUBLEBUFFER:
            return GLFW_TRUE;
        case GLFW_SRGB_CAPABLE:
            return GLFW_TRUE;
        default:
            return 0;
    }
}

void glfwSetWindowAttrib(GLFWwindow* window, int attrib, int value) {
    if (window == nullptr) {
        return;
    }
    const bool on = value != GLFW_FALSE;
    switch (attrib) {
        case GLFW_RESIZABLE:
            window->resizable = on;
            break;
        case GLFW_DECORATED:
            window->decorated = on;
            break;
        case GLFW_FLOATING:
            window->floating = on;
            break;
        default:
            break;
    }
}

void glfwSetWindowUserPointer(GLFWwindow* window, void* pointer) {
    if (window != nullptr) {
        window->user = pointer;
    }
}

void* glfwGetWindowUserPointer(GLFWwindow* window) {
    return window != nullptr ? window->user : nullptr;
}

/* --------------------------------------------------------------- callbacks */

GLFWwindowsizefun glfwSetWindowSizeCallback(GLFWwindow* window, GLFWwindowsizefun callback) {
    GLFWwindowsizefun previous = window != nullptr ? window->f_win_size : nullptr;
    if (window != nullptr) {
        window->f_win_size = callback;
    }
    return previous;
}

GLFWwindowclosefun glfwSetWindowCloseCallback(GLFWwindow* window, GLFWwindowclosefun callback) {
    GLFWwindowclosefun previous = window != nullptr ? window->f_close : nullptr;
    if (window != nullptr) {
        window->f_close = callback;
    }
    return previous;
}

GLFWwindowrefreshfun glfwSetWindowRefreshCallback(GLFWwindow* window,
                                                  GLFWwindowrefreshfun callback) {
    GLFWwindowrefreshfun previous = window != nullptr ? window->f_refresh : nullptr;
    if (window != nullptr) {
        window->f_refresh = callback;
    }
    return previous;
}

GLFWwindowposfun glfwSetWindowPosCallback(GLFWwindow* window, GLFWwindowposfun callback) {
    GLFWwindowposfun previous = window != nullptr ? window->f_pos : nullptr;
    if (window != nullptr) {
        window->f_pos = callback;
    }
    return previous;
}

GLFWwindowiconifyfun glfwSetWindowIconifyCallback(GLFWwindow* window,
                                                  GLFWwindowiconifyfun callback) {
    GLFWwindowiconifyfun previous = window != nullptr ? window->f_iconify : nullptr;
    if (window != nullptr) {
        window->f_iconify = callback;
    }
    return previous;
}

GLFWwindowmaximizefun glfwSetWindowMaximizeCallback(GLFWwindow* window,
                                                    GLFWwindowmaximizefun callback) {
    GLFWwindowmaximizefun previous = window != nullptr ? window->f_maximize : nullptr;
    if (window != nullptr) {
        window->f_maximize = callback;
    }
    return previous;
}

GLFWwindowfocusfun glfwSetWindowFocusCallback(GLFWwindow* window, GLFWwindowfocusfun callback) {
    GLFWwindowfocusfun previous = window != nullptr ? window->f_focus : nullptr;
    if (window != nullptr) {
        window->f_focus = callback;
    }
    return previous;
}

GLFWframebuffersizefun glfwSetFramebufferSizeCallback(GLFWwindow* window,
                                                     GLFWframebuffersizefun callback) {
    GLFWframebuffersizefun previous = window != nullptr ? window->f_fb_size : nullptr;
    if (window != nullptr) {
        window->f_fb_size = callback;
    }
    return previous;
}

GLFWwindowcontentscalefun glfwSetWindowContentScaleCallback(GLFWwindow* window,
                                                           GLFWwindowcontentscalefun callback) {
    GLFWwindowcontentscalefun previous = window != nullptr ? window->f_content_scale : nullptr;
    if (window != nullptr) {
        window->f_content_scale = callback;
    }
    return previous;
}

/* ---------------------------------------------------------------- main loop */

void glfwPollEvents(void) {
    sync_size(true);
    while (pump_one()) {
    }
}

void glfwWaitEvents(void) {
    glfwPollEvents();
    std::unique_lock<std::mutex> lock(g_event_mutex);
    if (g_event_head == g_event_tail) {
        g_event_cv.wait(lock, [] { return g_event_head != g_event_tail || !g_initialized; });
    }
    lock.unlock();
    glfwPollEvents();
}

void glfwWaitEventsTimeout(double timeout) {
    glfwPollEvents();
    std::unique_lock<std::mutex> lock(g_event_mutex);
    if (g_event_head == g_event_tail) {
        g_event_cv.wait_for(lock, std::chrono::duration<double>(timeout > 0.0 ? timeout : 0.0),
                            [] { return g_event_head != g_event_tail || !g_initialized; });
    }
    lock.unlock();
    glfwPollEvents();
}

void glfwPostEmptyEvent(void) {
    std::lock_guard<std::mutex> lock(g_event_mutex);
    g_events_posted = true;
    g_event_cv.notify_all();
}

/* -------------------------------------------------------------- input state */

int glfwGetInputMode(GLFWwindow* window, int mode) {
    if (window == nullptr) {
        return 0;
    }
    switch (mode) {
        case GLFW_CURSOR:
            return window->cursor_mode;
        case GLFW_STICKY_KEYS:
            return window->sticky_keys ? GLFW_TRUE : GLFW_FALSE;
        case GLFW_STICKY_MOUSE_BUTTONS:
            return window->sticky_buttons ? GLFW_TRUE : GLFW_FALSE;
        case GLFW_LOCK_KEY_MODS:
            return window->lock_keys ? GLFW_TRUE : GLFW_FALSE;
        case GLFW_RAW_MOUSE_MOTION:
            return window->raw_motion ? GLFW_TRUE : GLFW_FALSE;
        default:
            return 0;
    }
}

void glfwSetInputMode(GLFWwindow* window, int mode, int value) {
    if (window == nullptr) {
        return;
    }
    switch (mode) {
        case GLFW_CURSOR:
            window->cursor_mode = value;
            break;
        case GLFW_STICKY_KEYS:
            window->sticky_keys = value != GLFW_FALSE;
            break;
        case GLFW_STICKY_MOUSE_BUTTONS:
            window->sticky_buttons = value != GLFW_FALSE;
            break;
        case GLFW_LOCK_KEY_MODS:
            window->lock_keys = value != GLFW_FALSE;
            break;
        case GLFW_RAW_MOUSE_MOTION:
            window->raw_motion = value != GLFW_FALSE;
            break;
        default:
            break;
    }
}

int glfwRawMouseMotionSupported(void) { return GLFW_FALSE; }

const char* glfwGetKeyName(int key, int scancode) {
    (void)key;
    (void)scancode;
    return nullptr;
}

int glfwGetKeyScancode(int key) { return key; }

int glfwGetKey(GLFWwindow* window, int key) {
    if (window == nullptr || key < 0 || key > GLFW_KEY_LAST) {
        return GLFW_RELEASE;
    }
    return window->keys[key] ? GLFW_PRESS : GLFW_RELEASE;
}

int glfwGetMouseButton(GLFWwindow* window, int button) {
    if (window == nullptr || button < 0 || button > GLFW_MOUSE_BUTTON_LAST) {
        return GLFW_RELEASE;
    }
    return window->buttons[button] ? GLFW_PRESS : GLFW_RELEASE;
}

void glfwGetCursorPos(GLFWwindow* window, double* xpos, double* ypos) {
    if (window == nullptr) {
        return;
    }
    if (xpos != nullptr) {
        *xpos = window->cursor_x;
    }
    if (ypos != nullptr) {
        *ypos = window->cursor_y;
    }
}

void glfwSetCursorPos(GLFWwindow* window, double xpos, double ypos) {
    if (window == nullptr) {
        return;
    }
    window->cursor_x = xpos;
    window->cursor_y = ypos;
    if (window->f_cursor_pos != nullptr) {
        window->f_cursor_pos(window, xpos, ypos);
    }
}

GLFWkeyfun glfwSetKeyCallback(GLFWwindow* window, GLFWkeyfun callback) {
    GLFWkeyfun previous = window != nullptr ? window->f_key : nullptr;
    if (window != nullptr) {
        window->f_key = callback;
    }
    return previous;
}

GLFWcharfun glfwSetCharCallback(GLFWwindow* window, GLFWcharfun callback) {
    GLFWcharfun previous = window != nullptr ? window->f_char : nullptr;
    if (window != nullptr) {
        window->f_char = callback;
    }
    return previous;
}

GLFWcharmodsfun glfwSetCharModsCallback(GLFWwindow* window, GLFWcharmodsfun callback) {
    GLFWcharmodsfun previous = window != nullptr ? window->f_charmods : nullptr;
    if (window != nullptr) {
        window->f_charmods = callback;
    }
    return previous;
}

GLFWmousebuttonfun glfwSetMouseButtonCallback(GLFWwindow* window, GLFWmousebuttonfun callback) {
    GLFWmousebuttonfun previous = window != nullptr ? window->f_mouse_button : nullptr;
    if (window != nullptr) {
        window->f_mouse_button = callback;
    }
    return previous;
}

GLFWcursorposfun glfwSetCursorPosCallback(GLFWwindow* window, GLFWcursorposfun callback) {
    GLFWcursorposfun previous = window != nullptr ? window->f_cursor_pos : nullptr;
    if (window != nullptr) {
        window->f_cursor_pos = callback;
    }
    return previous;
}

GLFWcursorenterfun glfwSetCursorEnterCallback(GLFWwindow* window, GLFWcursorenterfun callback) {
    GLFWcursorenterfun previous = window != nullptr ? window->f_cursor_enter : nullptr;
    if (window != nullptr) {
        window->f_cursor_enter = callback;
    }
    return previous;
}

GLFWscrollfun glfwSetScrollCallback(GLFWwindow* window, GLFWscrollfun callback) {
    GLFWscrollfun previous = window != nullptr ? window->f_scroll : nullptr;
    if (window != nullptr) {
        window->f_scroll = callback;
    }
    return previous;
}

GLFWdropfun glfwSetDropCallback(GLFWwindow* window, GLFWdropfun callback) {
    GLFWdropfun previous = window != nullptr ? window->f_drop : nullptr;
    if (window != nullptr) {
        window->f_drop = callback;
    }
    return previous;
}

/* -------------------------------------------------------- context and swap */

void glfwMakeContextCurrent(GLFWwindow* window) {
    if (window == nullptr) {
        g_window.context_current = false;
        return;
    }
    if (!window->context_current) {
        bind_context();
    }
}

GLFWwindow* glfwGetCurrentContext(void) {
    return g_window.context_current ? &g_window : nullptr;
}

void glfwSwapBuffers(GLFWwindow* window) {
    if (window == nullptr) {
        return;
    }
    const uint64_t presenter = active_presenter();
    if (presenter == STRATUM_HANDLE_NULL) {
        return;
    }
    const stratum_status status = stratum_presenter_present(presenter);
    if (status != STRATUM_OK) {
        char text[128];
        std::snprintf(text, sizeof(text), "stratum_presenter_present failed (%d)",
                      static_cast<int>(status));
        report_error(GLFW_PLATFORM_ERROR, text);
        window->context_current = false;
        return;
    }
    /* The core released the context with the swap; re-bind so the next frame's
     * GL calls find a current context, as a desktop GLFW loop expects. */
    window->context_current = false;
    bind_context();
}

void glfwSwapInterval(int interval) {
    if (interval < 0) {
        return;
    }
    g_window.swap_interval = interval;
}

/* ------------------------------------------------------------ proc address */

GLFWglproc glfwGetProcAddress(const char* procname) {
    if (procname == nullptr) {
        return nullptr;
    }
    void* symbol = dlsym(RTLD_DEFAULT, procname);
    if (symbol != nullptr) {
        return reinterpret_cast<GLFWglproc>(symbol);
    }
    GlProc proc = lookup_gl_proc(procname);
    if (proc != nullptr) {
        return reinterpret_cast<GLFWglproc>(proc);
    }
    return nullptr;
}

int glfwExtensionSupported(const char* extension) {
    if (extension == nullptr) {
        return GLFW_FALSE;
    }
    for (const char* known : kExtensions) {
        if (std::strcmp(known, extension) == 0) {
            return GLFW_TRUE;
        }
    }
    return GLFW_FALSE;
}

/* --------------------------------------------------------------- clipboard */

void glfwSetClipboardString(GLFWwindow* window, const char* string) {
    if (window != nullptr && string != nullptr) {
        window->clipboard = string;
    }
}

const char* glfwGetClipboardString(GLFWwindow* window) {
    return window != nullptr ? window->clipboard.c_str() : nullptr;
}

/* ----------------------------------------------------------------- cursors */

GLFWcursor* glfwCreateCursor(const GLFWimage* image, int xhot, int yhot) {
    (void)image;
    (void)xhot;
    (void)yhot;
    static GLFWcursor cursor;
    return &cursor;
}

GLFWcursor* glfwCreateStandardCursor(int shape) {
    (void)shape;
    static GLFWcursor cursors[8];
    static int next = 0;
    if (next >= 8) {
        next = 0;
    }
    return &cursors[next++];
}

void glfwDestroyCursor(GLFWcursor* cursor) { (void)cursor; }

void glfwSetCursor(GLFWwindow* window, GLFWcursor* cursor) {
    if (window != nullptr) {
        window->cursor = cursor;
    }
}

/* --------------------------------------------------------------------- time */

double glfwGetTime(void) {
    if (!g_initialized) {
        return 0.0;
    }
    return monotonic_seconds() - g_timer_start + g_time_offset;
}

void glfwSetTime(double time) {
    g_time_offset = time - (monotonic_seconds() - g_timer_start);
}

uint64_t glfwGetTimerValue(void) {
    return static_cast<uint64_t>(monotonic_seconds() * 1.0e9);
}

uint64_t glfwGetTimerFrequency(void) { return 1000000000ull; }

/* ---------------------------------------------------------------- joysticks */

int glfwJoystickPresent(int jid) {
    (void)jid;
    return GLFW_FALSE;
}

const float* glfwGetJoystickAxes(int jid, int* count) {
    (void)jid;
    if (count != nullptr) {
        *count = 0;
    }
    return nullptr;
}

const unsigned char* glfwGetJoystickButtons(int jid, int* count) {
    (void)jid;
    if (count != nullptr) {
        *count = 0;
    }
    return nullptr;
}

const unsigned char* glfwGetJoystickHats(int jid, int* count) {
    (void)jid;
    if (count != nullptr) {
        *count = 0;
    }
    return nullptr;
}

const char* glfwGetJoystickName(int jid) {
    (void)jid;
    return nullptr;
}

const char* glfwGetJoystickGUID(int jid) {
    (void)jid;
    return nullptr;
}

void glfwSetJoystickUserPointer(int jid, void* pointer) {
    (void)jid;
    (void)pointer;
}

void* glfwGetJoystickUserPointer(int jid) {
    (void)jid;
    return nullptr;
}

int glfwJoystickIsGamepad(int jid) {
    (void)jid;
    return GLFW_FALSE;
}

int glfwUpdateGamepadMappings(const char* string) {
    (void)string;
    return GLFW_FALSE;
}

const char* glfwGetGamepadName(int jid) {
    (void)jid;
    return nullptr;
}

int glfwGetGamepadState(int jid, GLFWgamepadstate* state) {
    (void)jid;
    (void)state;
    return GLFW_FALSE;
}

GLFWjoystickfun glfwSetJoystickCallback(GLFWjoystickfun callback) { (void)callback; return nullptr; }

/* ------------------------------------------------------------------ Vulkan */

int glfwVulkanSupported(void) { return GLFW_FALSE; }

const char** glfwGetRequiredInstanceExtensions(uint32_t* count) {
    if (count != nullptr) {
        *count = 0;
    }
    report_error(GLFW_API_UNAVAILABLE, "Vulkan is not available through the Strata GLFW layer yet");
    return nullptr;
}

GLFWvkproc glfwGetInstanceProcAddress(VkInstance instance, const char* procname) {
    (void)instance;
    (void)procname;
    return nullptr;
}

int glfwGetPhysicalDevicePresentationSupport(VkInstance instance, VkPhysicalDevice device,
                                             uint32_t queuefamily) {
    (void)instance;
    (void)device;
    (void)queuefamily;
    return GLFW_FALSE;
}

VkResult glfwCreateWindowSurface(VkInstance instance, GLFWwindow* window,
                                const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface) {
    (void)instance;
    (void)window;
    (void)allocator;
    if (surface != nullptr) {
        *surface = nullptr;
    }
    report_error(GLFW_API_UNAVAILABLE, "Vulkan surfaces come later (path B); use the GL path");
    return VK_ERROR_INITIALIZATION_FAILED;
}

/* ------------------------------------------------------- host bridge (ours) */

int32_t stratum_glfw_bind_presenter(uint64_t presenter) {
    if (presenter == STRATUM_HANDLE_NULL) {
        g_window.presenter = STRATUM_HANDLE_NULL;
        return STRATUM_E_INVALID_ARG;
    }
    if (!presenter_alive(presenter)) {
        return STRATUM_E_STALE_HANDLE;
    }
    g_window.presenter = presenter;
    sync_size(true);
    return STRATUM_OK;
}

void stratum_glfw_push_key(int32_t key, int32_t action, int32_t mods) {
    Event ev;
    ev.type = kEventKey;
    ev.a = key;
    ev.b = action;
    ev.c = mods;
    push_event(ev);
}

void stratum_glfw_push_char(uint32_t codepoint) {
    Event ev;
    ev.type = kEventChar;
    ev.a = static_cast<int32_t>(codepoint);
    push_event(ev);
}

void stratum_glfw_push_mouse_button(int32_t button, int32_t action, int32_t mods) {
    Event ev;
    ev.type = kEventMouseButton;
    ev.a = button;
    ev.b = action;
    ev.c = mods;
    push_event(ev);
}

void stratum_glfw_push_cursor(double x, double y) {
    Event ev;
    ev.type = kEventCursor;
    ev.x = x;
    ev.y = y;
    push_event(ev);
}

void stratum_glfw_push_scroll(double xoffset, double yoffset) {
    Event ev;
    ev.type = kEventScroll;
    ev.x = xoffset;
    ev.y = yoffset;
    push_event(ev);
}

void stratum_glfw_push_resize(int32_t width, int32_t height) {
    /* The sink already has the new geometry: the host resized it. The sizes here
     * are only a cross-check hint, so the layer re-reads the presenter inside the
     * GLFW poll on the GLFW thread rather than mutating window state from the UI
     * thread. */
    Event ev;
    ev.type = kEventResize;
    ev.a = width;
    ev.b = height;
    push_event(ev);
}

void stratum_glfw_push_focus(int32_t focused) {
    Event ev;
    ev.type = kEventFocus;
    ev.a = focused != 0 ? 1 : 0;
    push_event(ev);
}

uint64_t stratum_glfw_dropped_events(void) { return g_events_dropped; }

/* ------------------------------------------------------------- self test */

/* The frame loop owns the present cadence, so a host-driven GLFW cycle has to
 * borrow it: stop the loop, run one cycle on this thread, restart the loop. The
 * evidence is the core's own frame counters: swap twice and `presents` must have
 * grown by two. That proves the whole chain (GLFW API -> presenter -> sink ->
 * eglSwapBuffers) without trusting this layer's own bookkeeping. */
int32_t stratum_glfw_selftest(char* out_text, int32_t out_size) {
    if (out_text == nullptr || out_size <= 0) {
        return -1;
    }
    out_text[0] = '\0';

    uint64_t presenter = STRATUM_HANDLE_NULL;
    if (stratum_runtime_current_presenter(&presenter) != STRATUM_OK) {
        std::snprintf(out_text, static_cast<size_t>(out_size),
                      "selftest: no presenter yet (attach a surface first)");
        return -2;
    }
    if (stratum_glfw_bind_presenter(presenter) != 0) {
        std::snprintf(out_text, static_cast<size_t>(out_size), "selftest: bind presenter failed");
        return -3;
    }

    /* The loop must not present while this thread borrows the context. */
    stratum_frame_loop_stop();

    stratum_frame_stats before;
    std::memset(&before, 0, sizeof(before));
    before.size = sizeof(before);
    stratum_frame_loop_stats(&before);

    int32_t rc = 0;
    const char* stage = "init";
    do {
        if (glfwInit() != GLFW_TRUE) {
            rc = -4;
            break;
        }
        stage = "create window";
        GLFWwindow* window = glfwCreateWindow(320, 240, "strata glfw selftest", nullptr, nullptr);
        if (window == nullptr) {
            const char* why = nullptr;
            glfwGetError(&why);
            std::snprintf(out_text, static_cast<size_t>(out_size),
                          "selftest: glfwCreateWindow failed: %s", why != nullptr ? why : "?");
            rc = -5;
            glfwTerminate();
            break;
        }
        stage = "make context current";
        glfwMakeContextCurrent(window);
        if (glfwGetCurrentContext() != window) {
            rc = -6;
            glfwDestroyWindow(window);
            glfwTerminate();
            break;
        }
        stage = "swap";
        glfwSwapBuffers(window);
        glfwSwapBuffers(window);
        stage = "teardown";
        glfwDestroyWindow(window);
        glfwTerminate();
    } while (false);

    stratum_frame_stats after;
    std::memset(&after, 0, sizeof(after));
    after.size = sizeof(after);
    stratum_frame_loop_stats(&after);

    /* Restart the loop whether the cycle worked or not: the app keeps running. */
    stratum_glfw_bind_presenter(presenter);
    stratum_frame_loop_start(presenter, after.target_fps > 0 ? after.target_fps : 60);

    const uint64_t gained = after.presents - before.presents;
    if (rc == 0 && gained < 2) {
        rc = -7;
        std::snprintf(out_text, static_cast<size_t>(out_size),
                      "selftest: %s ok but the sink only presented %llu time(s)",
                      stage, static_cast<unsigned long long>(gained));
        return rc;
    }
    if (rc != 0) {
        if (out_text[0] == '\0') {
            std::snprintf(out_text, static_cast<size_t>(out_size), "selftest: failed at %s (%d)", stage, rc);
        }
        return rc;
    }
    int major = 0;
    int minor = 0;
    int rev = 0;
    glfwGetVersion(&major, &minor, &rev);
    std::snprintf(out_text, static_cast<size_t>(out_size),
                  "selftest ok: glfw %d.%d.%d, two swaps presented (presents %llu -> %llu), loop back at %d fps",
                  major, minor, rev, static_cast<unsigned long long>(before.presents),
                  static_cast<unsigned long long>(after.presents),
                  after.target_fps > 0 ? after.target_fps : 60);
    return 0;
}

/* ----------------------- other platforms, and GLFW 3.4 extras: safe stubs */

/* LWJGL resolves every one of these by name when org.lwjgl.glfw.GLFW
 * initialises, so a missing symbol ends the process before the game has drawn
 * anything; a wrong return value (say a made-up X11 display) would end it
 * later. Desktop GLFW answers the native accessors of a platform it was not
 * built for with NULL and no error, and that is what a probing program expects:
 * nothing here reports an error, because asking is not a failure.
 *
 * glfwGetPlatform reports a value no real platform has (GLFW 3.4 gives the
 * null platform 0x00050005), and glfwPlatformSupported says yes to nothing, so
 * a program that switches on the platform takes its unknown branch instead of
 * believing it is on X11. */
const int kStubPlatformNull = 0x00050005;

__attribute__((visibility("default"))) int glfwGetPlatform(void) { return kStubPlatformNull; }

__attribute__((visibility("default"))) int glfwPlatformSupported(int platform) {
    (void)platform;
    return GLFW_FALSE;
}

__attribute__((visibility("default"))) void glfwInitAllocator(const void* allocator) { (void)allocator; }

__attribute__((visibility("default"))) void glfwInitVulkanLoader(void* loader) { (void)loader; }

/* GLFW 3.4 helper: forget the callbacks registered on this window without
 * destroying it. Clearing all of them is exactly what the desktop function
 * does, and our window only ever carries callbacks. */
__attribute__((visibility("default"))) void glfwFreeCallbacks(GLFWwindow* window) {
    if (window == nullptr) {
        return;
    }
    glfwSetWindowSizeCallback(window, nullptr);
    glfwSetWindowPosCallback(window, nullptr);
    glfwSetWindowCloseCallback(window, nullptr);
    glfwSetWindowRefreshCallback(window, nullptr);
    glfwSetWindowFocusCallback(window, nullptr);
    glfwSetWindowIconifyCallback(window, nullptr);
    glfwSetWindowMaximizeCallback(window, nullptr);
    glfwSetFramebufferSizeCallback(window, nullptr);
    glfwSetWindowContentScaleCallback(window, nullptr);
    glfwSetKeyCallback(window, nullptr);
    glfwSetCharCallback(window, nullptr);
    glfwSetCharModsCallback(window, nullptr);
    glfwSetMouseButtonCallback(window, nullptr);
    glfwSetCursorPosCallback(window, nullptr);
    glfwSetCursorEnterCallback(window, nullptr);
    glfwSetScrollCallback(window, nullptr);
    glfwSetDropCallback(window, nullptr);
}

__attribute__((visibility("default"))) void glfwAttachWin32Window(GLFWwindow* window) { (void)window; }

__attribute__((visibility("default"))) void* glfwGetWin32Window(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

__attribute__((visibility("default"))) void* glfwGetWGLContext(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

__attribute__((visibility("default"))) const char* glfwGetWin32Adapter(GLFWmonitor* monitor) {
    (void)monitor;
    return nullptr;
}

__attribute__((visibility("default"))) const char* glfwGetWin32Monitor(GLFWmonitor* monitor) {
    (void)monitor;
    return nullptr;
}

__attribute__((visibility("default"))) void* glfwGetX11Display(void) { return nullptr; }

__attribute__((visibility("default"))) unsigned long glfwGetX11Window(GLFWwindow* window) {
    (void)window;
    return 0;
}

__attribute__((visibility("default"))) void* glfwGetGLXContext(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

__attribute__((visibility("default"))) unsigned long glfwGetGLXWindow(GLFWwindow* window) {
    (void)window;
    return 0;
}

__attribute__((visibility("default"))) void* glfwGetGLXFBConfig(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

__attribute__((visibility("default"))) unsigned long glfwGetX11Adapter(GLFWmonitor* monitor) {
    (void)monitor;
    return 0;
}

__attribute__((visibility("default"))) unsigned long glfwGetX11Monitor(GLFWmonitor* monitor) {
    (void)monitor;
    return 0;
}

__attribute__((visibility("default"))) const char* glfwGetX11SelectionString(void) { return nullptr; }

__attribute__((visibility("default"))) void glfwSetX11SelectionString(const char* string) {
    (void)string;
}

__attribute__((visibility("default"))) void* glfwGetCocoaWindow(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

__attribute__((visibility("default"))) void* glfwGetCocoaMonitor(GLFWmonitor* monitor) {
    (void)monitor;
    return nullptr;
}

__attribute__((visibility("default"))) void* glfwGetNSGLContext(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

__attribute__((visibility("default"))) void* glfwGetEGLDisplay(void) { return nullptr; }

__attribute__((visibility("default"))) void* glfwGetEGLContext(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

__attribute__((visibility("default"))) void* glfwGetEGLSurface(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

__attribute__((visibility("default"))) void* glfwGetEGLConfig(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

__attribute__((visibility("default"))) void* glfwGetOSMesaContext(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

__attribute__((visibility("default"))) void* glfwGetOSMesaColorBuffer(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

__attribute__((visibility("default"))) void* glfwGetOSMesaDepthBuffer(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

__attribute__((visibility("default"))) void* glfwGetWaylandDisplay(void) { return nullptr; }

__attribute__((visibility("default"))) void* glfwGetWaylandMonitor(GLFWmonitor* monitor) {
    (void)monitor;
    return nullptr;
}

__attribute__((visibility("default"))) void* glfwGetWaylandWindow(GLFWwindow* window) {
    (void)window;
    return nullptr;
}

}  // extern "C"