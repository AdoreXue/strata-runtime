/* Strata plugin ABI v1.
 *
 * A plugin is a shared object with exactly one exported symbol,
 * STRATUM_PLUGIN_QUERY_SYMBOL, whose signature is stratum_plugin_query_fn.
 * Everything a plugin may call comes from the host function table; everything
 * the core may call comes from the plugin function table. Both tables are
 * versioned by (major, minor, patch) and by the leading size field, so both
 * sides can grow independently.
 *
 * Hard rules taken from ADR-0003 / ADR-0013:
 *   - a plugin never swaps or owns the surface; it calls host->present_request
 *   - a plugin never receives a Java object; all callbacks are native
 *   - a plugin never resolves another plugin's symbols (RTLD_LOCAL)
 *   - a plugin imports no stratum_* symbol at all: the core exports nothing but
 *     its JNI entries, so the host function table is the only way in. Errors
 *     from the API are returned as numeric stratum_status values; a plugin that
 *     wants names must carry its own table.
 */
#ifndef STRATA_PLUGIN_H
#define STRATA_PLUGIN_H

#include <stdint.h>

#include <strata/strata.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STRATA_PLUGIN_ABI_MAJOR 1
#define STRATA_PLUGIN_ABI_MINOR 0
#define STRATA_PLUGIN_ABI_PATCH 0

#define STRATA_PLUGIN_QUERY_SYMBOL "stratum_plugin_query"

typedef enum stratum_plugin_kind {
    STRATUM_PLUGIN_KIND_GRAPHICS = 1,
    STRATUM_PLUGIN_KIND_WINDOW = 2,
    STRATUM_PLUGIN_KIND_AUDIO = 3,
    STRATUM_PLUGIN_KIND_OTHER = 99
} stratum_plugin_kind;

/* Which present sink the plugin is written against. A plugin that needs EGL
 * (path A, Kopper) declares EGL; a plugin that presents through Vulkan declares
 * VK. The core refuses to load a plugin whose sink does not match the live one.
 */
typedef enum stratum_sink_kind {
    STRATUM_SINK_ANY = 0,
    STRATUM_SINK_EGL = 1,
    STRATUM_SINK_VK = 2
} stratum_sink_kind;

#define STRATUM_PRESENT_ALLOW_SKIP 0x1u /* frame may be dropped by the core */
#define STRATUM_PRESENT_FIRST_FRAME 0x2u

typedef struct stratum_plugin_desc {
    uint32_t size;
    const char* id;      /* reverse-DNS, stable across versions */
    const char* name;    /* human readable */
    uint32_t version[3]; /* plugin version: major, minor, patch */
    uint32_t abi[3];     /* plugin ABI version it was built against */
    uint32_t kind;       /* stratum_plugin_kind */
    uint32_t sink;       /* stratum_sink_kind */
    const char* const* caps_required;
    uint32_t caps_required_count;
    const char* const* caps_optional;
    uint32_t caps_optional_count;
} stratum_plugin_desc;

/* Per-frame description handed to the plugin. Capacity fields are owned by the
 * core and are constant for the lifetime of an attached plugin unless a resize
 * happens (then plugin->resize is called first). */
typedef struct stratum_frame_info {
    uint32_t size;
    uint64_t frame_id;
    int32_t width;
    int32_t height;
    float refresh_hz;
    int64_t target_ns; /* expected frame budget */
} stratum_frame_info;

/* Host (core) function table. The plugin must treat this table as immutable.
 * Any function may return a negative stratum_status; the plugin should degrade
 * rather than abort. */
typedef struct stratum_host_api_v1 {
    uint32_t size;
    void* host;
    /* Ask the core to present this frame. Returns STRATUM_OK when accepted;
     * STRATUM_E_UNSUPPORTED when presenting is not possible right now (surface
     * lost) — the plugin must keep its state and retry next frame. */
    stratum_status (*present_request)(void* host, uint64_t frame_id, uint32_t flags);
    /* Copy the current capability snapshot (size-negotiated). */
    stratum_status (*get_caps)(void* host, stratum_caps* out_caps);
    /* 1 = supported, 0 = not supported, negative = unknown name. Never fails
     * hard: an unsupported optional capability is a safe value, not an error. */
    int32_t (*has_capability)(void* host, const char* name);
    void (*log)(void* host, int32_t level, const char* message);
} stratum_host_api_v1;

/* Plugin function table. The core calls init once, resize on surface change,
 * draw_frame once per frame, shutdown once before unload.
 *
 * Threading and GL context contract:
 *   - init and shutdown run on the thread that called stratum_plugin_attach /
 *     stratum_plugin_detach, with NO EGL context current. They may allocate,
 *     open files and log, but must not issue GL or EGL calls.
 *   - draw_frame runs on the core's frame thread with the core's EGL context
 *     already made current: that is the only place a plugin may create, use or
 *     delete GL objects. Build GPU state lazily on the first frame.
 * Breaking this contract is an immediate process crash on most drivers, which
 * the core cannot catch (ADR-0003, ADR-0004). */
typedef struct stratum_plugin_api_v1 {
    uint32_t size;
    void* self;
    stratum_status (*init)(void* self, const stratum_host_api_v1* host,
                           const stratum_caps* caps);
    stratum_status (*resize)(void* self, int32_t width, int32_t height);
    stratum_status (*draw_frame)(void* self, const stratum_frame_info* info);
    void (*shutdown)(void* self);
} stratum_plugin_api_v1;

/* The single exported entry point.
 *
 * host_major/host_minor describe the core. A plugin must refuse (return
 * STRATUM_E_ABI_MISMATCH) when major differs or when the core's minor is older
 * than the minor the plugin was built against. On success it fills *out_desc and
 * *out_api with pointers that stay valid until the library is unloaded. */
typedef stratum_status (*stratum_plugin_query_fn)(uint32_t host_major, uint32_t host_minor,
                                                  const stratum_plugin_desc** out_desc,
                                                  const stratum_plugin_api_v1** out_api);

#ifdef __cplusplus
}
#endif
#endif /* STRATA_PLUGIN_H */
