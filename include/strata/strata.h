/* Strata runtime public C ABI. This header is the only thing a host or a
 * plugin may include (plugins also include strata/plugin.h). Everything else is
 * internal and may change. */
#ifndef STRATA_STRATA_H
#define STRATA_STRATA_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define STRATA_ABI_MAJOR 0
#define STRATA_ABI_MINOR 3
#define STRATA_ABI_PATCH 0
#define STRATA_ABI_VERSION \
    ((uint32_t)((STRATA_ABI_MAJOR << 16) | (STRATA_ABI_MINOR << 8) | STRATA_ABI_PATCH))

#define STRATA_ABI_STRING "0.3.0"

/* Every function below is exported from libstrata.so and is the only surface a
 * host may call. The core is compiled with -fvisibility=hidden so internal C++
 * symbols stay private; this attribute is what keeps the C ABI reachable.
 * Plugins do NOT call these: they talk through the host function table
 * (include/strata/plugin.h), and the loader's symbol audit still rejects a
 * plugin that imports the dangerous subset (ADR-0003, ADR-0013). */
#if defined(_WIN32)
#  define STRATUM_API __declspec(dllexport)
#elif defined(__GNUC__)
#  define STRATUM_API __attribute__((visibility("default")))
#else
#  define STRATUM_API
#endif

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
    STRATUM_E_TIMEOUT = -11,
    /* The handle is well formed but was never allocated, or belongs to another
     * object type. Distinguished from E_STALE_HANDLE, which means it was valid
     * once and has since been released (ADR-0005). */
    STRATUM_E_INVALID_HANDLE = -12
};

STRATUM_API const char* stratum_status_name(stratum_status status);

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

stratum_status STRATUM_API stratum_runtime_init(const stratum_runtime_config* cfg);
void STRATUM_API stratum_runtime_shutdown(void);
STRATUM_API const char* stratum_runtime_abi_string(void);
stratum_status STRATUM_API stratum_runtime_caps(stratum_caps* out_caps);

/* Debug aid: tee every core log line into an append-only file, flushed per line.
 * On a device where logcat is unavailable a crash then leaves the last reached
 * step on disk. Pass NULL or "" to close it. */
stratum_status STRATUM_API strata_set_log_file(const char* path);

/* Presenter: the core owns the single present point. Plugins request, never swap. */
stratum_status STRATUM_API stratum_presenter_create(void* native_window, stratum_handle* out_presenter);
stratum_status STRATUM_API stratum_presenter_set_clear_color(stratum_handle presenter, float r, float g,
                                                 float b, float a);
stratum_status STRATUM_API stratum_presenter_resize(stratum_handle presenter, int32_t width, int32_t height);
stratum_status STRATUM_API stratum_presenter_present(stratum_handle presenter);
stratum_status STRATUM_API stratum_presenter_destroy(stratum_handle presenter);

/* Host-driven rendering (the GLFW compat layer, ADR-0016): a caller that owns
 * its own draw loop binds the core's context for the current frame, draws, then
 * calls stratum_presenter_present. begin_frame is the only bind point; present
 * remains the single swap (ADR-0003). Do not mix these with the frame loop. */
stratum_status STRATUM_API stratum_presenter_begin_frame(stratum_handle presenter);
stratum_status STRATUM_API stratum_presenter_get_size(stratum_handle presenter, int32_t* out_width,
                                          int32_t* out_height);
stratum_status STRATUM_API stratum_presenter_refresh_hz(stratum_handle presenter, float* out_hz);

/* The presenter most recently created and still alive. The GLFW layer wraps the
 * host's surface rather than creating a second one, so it needs to find it. */
stratum_status STRATUM_API stratum_runtime_current_presenter(stratum_handle* out_presenter);

/* Frame loop: a native thread that owns the present cadence. Draw work comes
 * from an attached plugin; with no plugin attached the loop only clears. */
stratum_status STRATUM_API stratum_frame_loop_start(stratum_handle presenter, int32_t target_fps);
stratum_status STRATUM_API stratum_frame_loop_stop(void);

/* Frame statistics snapshot. All latency figures are milliseconds measured with
 * CLOCK_MONOTONIC inside the frame loop. Zeros when the loop never ran. */
typedef struct stratum_frame_stats {
    uint32_t size;
    int32_t target_fps;
    uint32_t samples; /* frame durations currently in the ring */
    uint64_t frames;
    uint64_t present_requests;
    uint64_t presents;
    uint64_t skipped_frames;
    uint64_t present_errors;
    uint64_t draw_errors;
    uint64_t jni_calls_in_frame; /* must stay 0 (ADR-0011) */
    double refresh_hz;
    double avg_ms;
    double p50_ms;
    double p95_ms;
    double max_ms;
} stratum_frame_stats;

stratum_status STRATUM_API stratum_frame_loop_stats(stratum_frame_stats* out_stats);

/* Plugin management. Loading is a core decision: the host only supplies the
 * library path (from the plugin APK's nativeLibraryDir). */
stratum_status STRATUM_API stratum_plugin_load(const char* library_path, stratum_handle* out_plugin);
stratum_status STRATUM_API stratum_plugin_attach(stratum_handle presenter, stratum_handle plugin);
stratum_status STRATUM_API stratum_plugin_detach(stratum_handle presenter);
stratum_status STRATUM_API stratum_plugin_destroy(stratum_handle plugin);
/* Human-readable one-liner describing a loaded plugin (id, version, abi, sink,
 * negotiated capabilities). Returns E_INVALID_ARG when the buffer is too small. */
stratum_status STRATUM_API stratum_plugin_describe(stratum_handle plugin, char* out, uint32_t out_size);


/* ---- Embedded JVM (ADR-0012) ---------------------------------------------- */

/* The JRE ships inside the APK and the host extracts it to a writable
 * directory; the core dlopens libjli/libjvm from there and creates one VM per
 * process. Requires a bionic build (see docs/jre-bootstrap.md). */
typedef struct stratum_jvm_config {
    uint32_t size;             /* sizeof(stratum_jvm_config) */
    const char* jre_dir;       /* absolute path of the extracted JRE root */
    const char* class_path;    /* -Djava.class.path; may be NULL or "" */
    char* const* vm_args;      /* extra -X/-D options, may be NULL */
    uint32_t vm_arg_count;
    int32_t max_heap_mb;       /* <= 0: JVM default */
    int32_t initial_heap_mb;   /* <= 0: JVM default */
    int32_t active_processors; /* <= 0: JVM default */
} stratum_jvm_config;

typedef struct stratum_jvm_info {
    uint32_t size;
    int32_t jni_version; /* 0x00010006 == JNI 1.6 (Android <jni.h> max) */
    char java_version[64];
    char java_home[512];
    char libjvm_path[512];
} stratum_jvm_info;

stratum_status STRATUM_API stratum_jvm_boot(const stratum_jvm_config* cfg);

/* Launch descriptor for stratum_jvm_run_main_args (ADR-0018). A launcher fills
 * every field it knows; the core only reads them and never guesses defaults
 * (java.library.path, -Dorg.lwjgl.* and gameDir all arrive as properties). */
#define STRATUM_LAUNCH_DESC_VERSION 1u
typedef struct stratum_launch_desc {
    uint32_t size;                  /* sizeof(stratum_launch_desc) */
    uint32_t desc_version;          /* STRATUM_LAUNCH_DESC_VERSION */
    const char* main_class;         /* e.g. "net.minecraft.client.main.Main" */
    const char* const* argv;        /* main(String[]) entries; NULL when argc == 0 */
    uint32_t argc;
    uint32_t flags;                 /* reserved, must be 0 */
    const char* const* prop_keys;   /* system properties applied before main */
    const char* const* prop_values; /* one value per key */
    uint32_t prop_count;
    uint32_t reserved0;             /* must be 0 */
} stratum_launch_desc;

/* Runs desc->main_class.main(argv) with desc->prop_keys/prop_values applied as
 * System properties first, then blocks until main returns. The class path is the
 * one passed to stratum_jvm_boot. *out_exit_code (may be NULL) receives the
 * process-style exit code: 0 when main returned normally, non-zero when it threw
 * or could not be found. */
stratum_status STRATUM_API stratum_jvm_run_main_args(const stratum_launch_desc* desc,
                                                     int32_t* out_exit_code);

/* Runs <main_class>.main(new String[0]) and blocks until it returns. The class
 * path is the one passed to stratum_jvm_boot. Kept for hosts that launch a
 * argument-free entry point; equivalent to argc == 0, prop_count == 0. */
stratum_status STRATUM_API stratum_jvm_run_main(const char* main_class);
/* Named *_get_info because stratum_jvm_info is the result struct. */
stratum_status STRATUM_API stratum_jvm_get_info(stratum_jvm_info* out_info);
/* Destroys the VM. The JRE libraries stay mapped: HotSpot cannot be dlclosed. */
stratum_status STRATUM_API stratum_jvm_shutdown(void);

#ifdef __cplusplus
}
#endif
#endif /* STRATA_STRATA_H */
