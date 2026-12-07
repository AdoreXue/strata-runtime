/* Strata GLFW 3.3 compatibility layer -- public bridge for the host.
 *
 * The compat layer (libglfw.so, ADR-0016) lets an unmodified GLFW program run on
 * top of the Strata core: it does not own a surface and does not create a
 * second EGL context. It wraps whichever presenter the host created from its
 * own SurfaceView, and forwards every input event the host's UI thread sees.
 *
 * This header is only for the host that embeds the layer (our app); plugins and
 * GLFW programs link against GLFW itself and never see these functions.
 *
 * Threading: every push function may be called from any thread. Queued events
 * are drained by glfwPollEvents / glfwWaitEvents on the thread that owns the
 * GLFW window, and the GLFW callbacks fire there.
 */
#ifndef STRATA_GLFW_BRIDGE_H
#define STRATA_GLFW_BRIDGE_H

#include <stdint.h>

/* libglfw.so is built with -fvisibility=hidden so that it exports the GLFW API
 * and this bridge, and nothing else (ADR-0016). */
#if defined(_WIN32)
#  define STRATUM_GLFW_API __declspec(dllexport)
#elif defined(__GNUC__)
#  define STRATUM_GLFW_API __attribute__((visibility("default")))
#else
#  define STRATUM_GLFW_API
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Lock the layer onto a presenter right after the host created one. Passing an
 * invalid handle detaches it again. Returns 0 on success. */
STRATUM_GLFW_API int32_t stratum_glfw_bind_presenter(uint64_t presenter);

/* Feed host input into the GLFW queue. GLFW constants are used for the codes
 * (GLFW_PRESS / GLFW_RELEASE / GLFW_REPEAT, GLFW_KEY_*, GLFW_MOUSE_BUTTON_*). */
STRATUM_GLFW_API void stratum_glfw_push_key(int32_t key, int32_t action, int32_t mods);
STRATUM_GLFW_API void stratum_glfw_push_char(uint32_t codepoint);
STRATUM_GLFW_API void stratum_glfw_push_mouse_button(int32_t button, int32_t action, int32_t mods);
STRATUM_GLFW_API void stratum_glfw_push_cursor(double x, double y);
STRATUM_GLFW_API void stratum_glfw_push_scroll(double xoffset, double yoffset);
STRATUM_GLFW_API void stratum_glfw_push_resize(int32_t width, int32_t height);
STRATUM_GLFW_API void stratum_glfw_push_focus(int32_t focused);

/* Diagnostics: number of events dropped because the queue was full. */
STRATUM_GLFW_API uint64_t stratum_glfw_dropped_events(void);

/* End-to-end self test, used on device and by the host tests: stops the core
 * frame loop, runs one real GLFW cycle against the host's presenter (init ->
 * create window -> make current -> swap twice -> destroy -> terminate) and
 * restarts the loop. Writes a one-line report into out_text and returns 0 when
 * the entire cycle succeeded. */
STRATUM_GLFW_API int32_t stratum_glfw_selftest(char* out_text, int32_t out_size);

#ifdef __cplusplus
}
#endif

#endif /* STRATA_GLFW_BRIDGE_H */