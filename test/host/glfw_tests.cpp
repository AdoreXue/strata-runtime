/* Host tests for the GLFW 3.3 compatibility layer (ADR-0016).
 *
 * The layer runs on a Linux host against stub_strata.cpp, a presenter that only
 * counts calls. That is enough to pin down what actually breaks GLFW programs
 * when this layer is wrong:
 *   - the frame contract: acquire, present, re-acquire (the core releases the
 *     context with every swap)
 *   - event delivery: pushed input reaches the GLFW callbacks on poll, in order
 *   - window geometry following the presenter, not a window manager
 *   - the safe stubs telling a probing program "no" instead of crashing it
 */
#define GLFW_INCLUDE_NONE
#include "glfw_vk_types.h"
/* The GLFW header only declares its Vulkan entry points when the Vulkan version
 * macro is visible, exactly as in a program that includes vulkan.h first. */
#ifndef VK_VERSION_1_0
#define VK_VERSION_1_0 1
#endif

#include <GLFW/glfw3.h>
#include <strata/glfw_bridge.h>
#include <strata/strata.h>

extern "C" {
int glfwGetPlatform(void);
int glfwPlatformSupported(int platform);
void glfwInitAllocator(const void* allocator);
void glfwInitVulkanLoader(void* loader);
void glfwFreeCallbacks(GLFWwindow* window);
void* glfwGetWin32Window(GLFWwindow* window);
void* glfwGetWaylandDisplay(void);
void* glfwGetEGLDisplay(void);
const char* glfwGetX11SelectionString(void);
void* glfwGetX11Display(void);
unsigned long glfwGetX11Window(GLFWwindow* window);
}

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

struct StubState {
    uint64_t live;
    int acquires;
    int presents;
    int resizes;
    int32_t width;
    int32_t height;
    float hz;
    bool loop_running;
};

StubState* stub_state();

namespace {

int g_checks = 0;
int g_failures = 0;

void check(const char* name, bool ok, const std::string& detail = std::string()) {
    ++g_checks;
    if (ok) {
        std::printf("  [PASS] %s%s%s\n", name, detail.empty() ? "" : " -- ", detail.c_str());
    } else {
        ++g_failures;
        std::printf("  [FAIL] %s%s%s\n", name, detail.empty() ? "" : " -- ", detail.c_str());
    }
}

/* ------------------------------------------------------------ call capture */

struct Captured {
    int keys = 0;
    int chars = 0;
    int buttons = 0;
    int cursor_moves = 0;
    int scrolls = 0;
    int sizes = 0;
    int fb_sizes = 0;
    int focus = 0;
    int errors = 0;
    int last_key = -1;
    int last_key_action = -1;
    int last_action = -1;
    int last_mods = -1;
    unsigned int last_char = 0;
    int last_button = -1;
    double last_x = 0.0;
    double last_y = 0.0;
    int last_width = 0;
    int last_height = 0;
    int last_error = 0;
    std::string last_error_text;
};

Captured g_cap;

void on_key(GLFWwindow* window, int key, int scancode, int action, int mods) {
    (void)window;
    (void)scancode;
    ++g_cap.keys;
    g_cap.last_key = key;
    g_cap.last_key_action = action;
    g_cap.last_mods = mods;
}

void on_char(GLFWwindow* window, unsigned int codepoint) {
    (void)window;
    ++g_cap.chars;
    g_cap.last_char = codepoint;
}

void on_button(GLFWwindow* window, int button, int action, int mods) {
    (void)window;
    (void)mods;
    ++g_cap.buttons;
    g_cap.last_button = button;
    g_cap.last_action = action;
}

void on_cursor(GLFWwindow* window, double x, double y) {
    (void)window;
    ++g_cap.cursor_moves;
    g_cap.last_x = x;
    g_cap.last_y = y;
}

void on_scroll(GLFWwindow* window, double dx, double dy) {
    (void)window;
    ++g_cap.scrolls;
    g_cap.last_x = dx;
    g_cap.last_y = dy;
}

void on_size(GLFWwindow* window, int width, int height) {
    (void)window;
    ++g_cap.sizes;
    g_cap.last_width = width;
    g_cap.last_height = height;
}

void on_fb_size(GLFWwindow* window, int width, int height) {
    (void)window;
    ++g_cap.fb_sizes;
    g_cap.last_width = width;
    g_cap.last_height = height;
}

void on_focus(GLFWwindow* window, int focused) {
    (void)window;
    ++g_cap.focus;
    g_cap.last_action = focused;
}

void on_error(int code, const char* description) {
    ++g_cap.errors;
    g_cap.last_error = code;
    g_cap.last_error_text = description == nullptr ? "" : description;
}

}  // namespace

int main() {
    std::printf("== strata glfw compat ==\n");
    glfwSetErrorCallback(&on_error);

    /* --- init and the "no presenter yet" path ---------------------------- */

    check("glfwInit succeeds", glfwInit() == GLFW_TRUE);

    int major = 0;
    int minor = 0;
    int rev = 0;
    glfwGetVersion(&major, &minor, &rev);
    check("version is 3.3", major == 3 && minor == 3, "got " + std::to_string(major) + "." +
                                                          std::to_string(minor) + "." +
                                                          std::to_string(rev));
    check("version string names Strata", std::strstr(glfwGetVersionString(), "Strata") != nullptr,
          glfwGetVersionString());

    GLFWwindow* no_surface = glfwCreateWindow(640, 480, "no surface", nullptr, nullptr);
    check("CreateWindow without a presenter returns NULL", no_surface == nullptr);
    check("... and reports GLFW_NO_WINDOW_CONTEXT", glfwGetError(nullptr) == GLFW_NO_WINDOW_CONTEXT);

    /* --- bind a presenter, create the window ----------------------------- */

    StubState* stub = stub_state();
    stub->live = 0x0000000a11223344ull;
    stub->width = 1080;
    stub->height = 2400;

    GLFWwindow* window = glfwCreateWindow(1080, 2400, "strata", nullptr, nullptr);
    check("CreateWindow returns a window once the host has a presenter", window != nullptr);
    if (window == nullptr) {
        std::printf("cannot continue without a window\n");
        return 1;
    }
    check("current context is NULL before MakeContextCurrent", glfwGetCurrentContext() == nullptr);
    glfwMakeContextCurrent(window);
    check("MakeContextCurrent binds through the core", stub->acquires == 1,
          "acquires=" + std::to_string(stub->acquires));
    check("getCurrentContext reports the window", glfwGetCurrentContext() == window);

    int width = 0;
    int height = 0;
    glfwGetWindowSize(window, &width, &height);
    check("window size follows the presenter", width == 1080 && height == 2400,
          std::to_string(width) + "x" + std::to_string(height));
    glfwGetFramebufferSize(window, &width, &height);
    check("framebuffer size follows the presenter", width == 1080 && height == 2400);

    check("client API is GLES", glfwGetWindowAttrib(window, GLFW_CLIENT_API) == GLFW_OPENGL_ES_API);
    check("context version reports ES 3.0",
          glfwGetWindowAttrib(window, GLFW_CONTEXT_VERSION_MAJOR) == 3);

    /* --- the frame contract --------------------------------------------- */

    glfwSwapBuffers(window);
    check("SwapBuffers presents once", stub->presents == 1,
          "presents=" + std::to_string(stub->presents));
    check("SwapBuffers re-binds the context after the swap", stub->acquires == 2,
          "acquires=" + std::to_string(stub->acquires));
    glfwSwapBuffers(window);
    check("second swap presents again", stub->presents == 2);

    /* --- input reaches the callbacks on poll ---------------------------- */

    glfwSetKeyCallback(window, &on_key);
    glfwSetCharCallback(window, &on_char);
    glfwSetMouseButtonCallback(window, &on_button);
    glfwSetCursorPosCallback(window, &on_cursor);
    glfwSetScrollCallback(window, &on_scroll);
    glfwSetWindowSizeCallback(window, &on_size);
    glfwSetFramebufferSizeCallback(window, &on_fb_size);
    glfwSetWindowFocusCallback(window, &on_focus);

    stratum_glfw_push_key(GLFW_KEY_W, GLFW_PRESS, GLFW_MOD_SHIFT);
    stratum_glfw_push_key(GLFW_KEY_W, GLFW_RELEASE, 0);
    stratum_glfw_push_char('W');
    stratum_glfw_push_mouse_button(GLFW_MOUSE_BUTTON_LEFT, GLFW_PRESS, 0);
    stratum_glfw_push_cursor(11.5, 22.25);
    stratum_glfw_push_scroll(0.0, -1.0);

    check("events do not fire before poll", g_cap.keys == 0);
    glfwPollEvents();
    check("key press and release delivered in order", g_cap.keys == 2,
          "keys=" + std::to_string(g_cap.keys));
    check("last key event was a release", g_cap.last_key_action == GLFW_RELEASE);
    check("key state is released after the release event",
          glfwGetKey(window, GLFW_KEY_W) == GLFW_RELEASE);
    check("char callback fired", g_cap.chars == 1 && g_cap.last_char == 'W');
    check("mouse button callback fired", g_cap.buttons == 1 && g_cap.last_button == 0);
    check("mouse button state is pressed", glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) ==
                                               GLFW_PRESS);
    double cx = 0.0;
    double cy = 0.0;
    glfwGetCursorPos(window, &cx, &cy);
    check("cursor position is remembered", cx == 11.5 && cy == 22.25,
          std::to_string(cx) + "," + std::to_string(cy));
    check("scroll callback fired", g_cap.scrolls == 1);

    stratum_glfw_push_mouse_button(GLFW_MOUSE_BUTTON_LEFT, GLFW_RELEASE, 0);
    glfwPollEvents();
    check("mouse button state clears on release",
          glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_RELEASE);

    /* --- geometry ------------------------------------------------------- */

    const int sizes_before = g_cap.sizes;
    glfwSetWindowSize(window, 800, 600);
    check("SetWindowSize forwards to the core", stub->resizes == 1);
    check("SetWindowSize fires the size callback", g_cap.sizes == sizes_before + 1);
    glfwGetWindowSize(window, &width, &height);
    check("window size updated", width == 800 && height == 600);

    /* The host resizes the sink, then tells the layer; the presenter is what the
     * layer reads geometry from. */
    stub->width = 720;
    stub->height = 1280;
    stratum_glfw_push_resize(720, 1280);
    glfwPollEvents();
    check("host resize reaches the size callback", g_cap.last_width == 720 && g_cap.last_height == 1280,
          std::to_string(g_cap.last_width) + "x" + std::to_string(g_cap.last_height));
    check("host resize reaches the framebuffer callback", g_cap.fb_sizes == 2);
    glfwGetWindowSize(window, &width, &height);
    check("window size follows the host resize", width == 720 && height == 1280);

    stratum_glfw_push_focus(0);
    glfwPollEvents();
    check("focus loss delivered", g_cap.focus == 1 && glfwGetWindowAttrib(window, GLFW_FOCUSED) == 0);

    /* --- safe stubs ----------------------------------------------------- */

    check("extension list answers a real ES extension",
          glfwExtensionSupported("GL_OES_EGL_image") == GLFW_TRUE);
    check("extension list rejects an unknown extension",
          glfwExtensionSupported("GL_STRATA_NOT_A_THING") == GLFW_FALSE);
    check("Vulkan is reported unsupported", glfwVulkanSupported() == GLFW_FALSE);
    uint32_t extension_count = 99;
    check("GetRequiredInstanceExtensions returns NULL",
          glfwGetRequiredInstanceExtensions(&extension_count) == nullptr && extension_count == 0);
    check("... with GLFW_API_UNAVAILABLE", glfwGetError(nullptr) == GLFW_API_UNAVAILABLE);

    VkInstance instance = nullptr;
    VkSurfaceKHR surface = reinterpret_cast<VkSurfaceKHR>(static_cast<uintptr_t>(1));
    const VkResult vk_result = glfwCreateWindowSurface(instance, window, nullptr, &surface);
    check("CreateWindowSurface fails cleanly", vk_result == VK_ERROR_INITIALIZATION_FAILED &&
                                                  surface == nullptr);
    (void)glfwGetError(nullptr);

    check("GetProcAddress returns NULL for an unknown name",
          glfwGetProcAddress("glStrataNotAProc") == nullptr);

    int monitor_count = 0;
    GLFWmonitor** monitors = glfwGetMonitors(&monitor_count);
    check("one monitor is reported", monitor_count == 1 && monitors != nullptr);
    const GLFWvidmode* mode = monitors != nullptr ? glfwGetVideoMode(monitors[0]) : nullptr;
    check("video mode matches the presenter", mode != nullptr && mode->width == 720 && mode->height == 1280,
          mode != nullptr ? std::to_string(mode->width) + "x" + std::to_string(mode->height) : "null");
    check("primary monitor is the same one", glfwGetPrimaryMonitor() == monitors[0]);

    /* --- clipboard, time ------------------------------------------------- */

    glfwSetClipboardString(window, "strata");
    check("clipboard round trips", std::strcmp(glfwGetClipboardString(window), "strata") == 0);

    const double t0 = glfwGetTime();
    glfwSetTime(5.0);
    const double t1 = glfwGetTime();
    check("SetTime rebases the clock", std::fabs(t1 - 5.0) < 0.5,
          std::to_string(t1));
    check("clock advances", glfwGetTime() >= t1 && t0 >= 0.0);
    check("timer frequency is a gigahertz", glfwGetTimerFrequency() == 1000000000ull);

    /* --- events dropped under pressure ---------------------------------- */

    for (int i = 0; i < 900; ++i) {
        stratum_glfw_push_cursor(static_cast<double>(i), 0.0);
    }
    check("the queue drops instead of growing", stratum_glfw_dropped_events() > 0,
          "dropped=" + std::to_string(stratum_glfw_dropped_events()));
    glfwPollEvents();
    /* The ring holds 511 usable slots; the earlier cursor event was already
     * polled, so 511 of these fit and 389 are dropped. */
    check("the queue keeps the oldest events", g_cap.cursor_moves == 512,
          "cursor_moves=" + std::to_string(g_cap.cursor_moves));
    check("the excess is counted as dropped", stratum_glfw_dropped_events() == 389,
          "dropped=" + std::to_string(stratum_glfw_dropped_events()));


    /* --- what LWJGL looks up when its GLFW class initialises ------------- */

    /* LWJGL resolves every GLFW entry point by name at class initialisation:
     * a missing one is UnsatisfiedLinkError before a frame is drawn, and a
     * plausible fake (a made-up X11 display, say) ends the program later when
     * something actually uses it. The layer therefore exports all of them and
     * answers the native accessors of platforms it does not have with NULL. */
    check("glfwGetPlatform reports no real platform", glfwGetPlatform() == 0x00050005,
          std::to_string(glfwGetPlatform()));
    check("glfwPlatformSupported is false for X11", glfwPlatformSupported(0x00050004) == GLFW_FALSE,
          std::to_string(glfwPlatformSupported(0x00050004)));
    check("the X11 display accessor is NULL", glfwGetX11Display() == nullptr);
    check("the X11 selection is NULL", glfwGetX11SelectionString() == nullptr);
    check("the EGL display accessor is NULL (the core owns EGL)", glfwGetEGLDisplay() == nullptr);
    check("the X11 window accessor is 0", glfwGetX11Window(window) == 0,
          std::to_string(glfwGetX11Window(window)));
    check("the Win32 window accessor is NULL", glfwGetWin32Window(window) == nullptr);
    check("the Wayland display accessor is NULL", glfwGetWaylandDisplay() == nullptr);
    glfwInitAllocator(nullptr);
    glfwInitVulkanLoader(nullptr);
    check("InitAllocator and InitVulkanLoader are harmless", true, "called");

    /* GLFW 3.4 helper: clear every callback, keep the window. */
    glfwFreeCallbacks(window);
    check("FreeCallbacks keeps the window current", glfwGetCurrentContext() == window);
    glfwGetWindowSize(window, &width, &height);
    check("FreeCallbacks keeps the window alive", width > 0 && height > 0,
          std::to_string(width) + "x" + std::to_string(height));

    /* --- teardown ------------------------------------------------------- */

    glfwDestroyWindow(window);
    check("after DestroyWindow the context is gone", glfwGetCurrentContext() == nullptr);
    glfwTerminate();

    /* --- self test: the same entry point the phone runs -------------------- */

    /* It stops the frame loop, runs one whole GLFW cycle and restarts the loop;
     * what makes it evidence rather than self-report is that it reads the
     * presenter's own counters to prove two real presents happened. */
    const int presents_before = stub->presents;
    char report[256];
    const int32_t selftest = stratum_glfw_selftest(report, static_cast<int32_t>(sizeof(report)));
    check("selftest succeeds", selftest == 0, report);
    check("selftest presented twice through the presenter", stub->presents == presents_before + 2,
          std::to_string(stub->presents - presents_before) + " presents");
    check("selftest restarted the frame loop", stub->loop_running);
    check("selftest report names the GLFW it exercised",
          std::strstr(report, "glfw 3.3") != nullptr, report);

    /* With no presenter at all the same entry point must decline, not crash. */
    stub->live = 0;
    char declined[256];
    check("selftest declines without a presenter",
          stratum_glfw_selftest(declined, static_cast<int32_t>(sizeof(declined))) != 0 &&
              std::strstr(declined, "no presenter") != nullptr,
          declined);

    std::printf("== %d checks, %d failure(s) ==\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}