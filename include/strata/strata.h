/* Strata runtime public C ABI. This header is the only thing a host or a
 * plugin may include. Everything else is internal and may change. */
#ifndef STRATA_STRATA_H
#define STRATA_STRATA_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STRATA_ABI_MAJOR 0
#define STRATA_ABI_MINOR 1
#define STRATA_ABI_PATCH 0
#define STRATA_ABI_VERSION \
    ((uint32_t)((STRATA_ABI_MAJOR << 16) | (STRATA_ABI_MINOR << 8) | STRATA_ABI_PATCH))

typedef int32_t stratum_status;

enum stratum_status_code {
    STRATUM_OK = 0,
    STRATUM_E_INVALID_ARG = -1,
    STRATUM_E_NOT_INITIALIZED = -2,
    STRATUM_E_ALREADY_INITIALIZED = -3,
    STRATUM_E_UNSUPPORTED = -4,
    STRATUM_E_IO = -5,
    STRATUM_E_OUT_OF_MEMORY = -6,
    STRATUM_E_ABI_MISMATCH = -7,
    STRATUM_E_STALE_HANDLE = -8,
    STRATUM_E_PLATFORM = -9,
    STRATUM_E_PLUGIN_REJECTED = -10,
    STRATUM_E_TIMEOUT = -11
};

const char* stratum_status_name(stratum_status status);

typedef enum stratum_log_level {
    STRATUM_LOG_VERBOSE = 2,
    STRATUM_LOG_DEBUG = 3,
    STRATUM_LOG_INFO = 4,
    STRATUM_LOG_WARN = 5,
    STRATUM_LOG_ERROR = 6
} stratum_log_level;

typedef void (*stratum_log_fn)(int level, const char* message);

/* Host-facing runtime configuration. Strings must stay alive for the duration
 * of the call; the runtime copies them. */
typedef struct stratum_runtime_config {
    uint32_t size;
    const char* native_library_dir; /* APK nativeLibraryDir, absolute */
    const char* files_dir;          /* writable application files dir */
    const char* cache_dir;          /* writable cache dir */
    int32_t api_level;              /* Build.VERSION.SDK_INT */
    stratum_log_fn log_sink;        /* NULL: use android log */
} stratum_runtime_config;

typedef uint64_t stratum_handle;
#define STRATUM_HANDLE_NULL ((stratum_handle)0)

typedef struct stratum_caps {
    uint32_t size;
    int32_t api_level;
    int32_t has_adpf;   /* NDK APerformanceHint* resolvable (API 33+) */
    int32_t gl_es_major;
    int32_t gl_es_minor;
    char renderer[128];
    char vendor[128];
    char gl_version[64];
} stratum_caps;

stratum_status stratum_runtime_init(const stratum_runtime_config* cfg);
void stratum_runtime_shutdown(void);
const char* stratum_runtime_abi_string(void);
stratum_status stratum_runtime_caps(stratum_caps* out_caps);

/* Presenter: the core owns the single swap point. Plugins request, never swap. */
stratum_status stratum_presenter_create(void* native_window, stratum_handle* out_presenter);
stratum_status stratum_presenter_set_clear_color(stratum_handle presenter, float r, float g,
                                                 float b, float a);
stratum_status stratum_presenter_present(stratum_handle presenter);
stratum_status stratum_presenter_destroy(stratum_handle presenter);

/* Frame loop: a native thread that owns the present cadence. */
stratum_status stratum_frame_loop_start(stratum_handle presenter, int32_t target_fps);
stratum_status stratum_frame_loop_stop(void);

#ifdef __cplusplus
}
#endif
#endif /* STRATA_STRATA_H */
