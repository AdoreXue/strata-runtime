//! Raw bindings to the C++ core and to the JNI surface. Everything here is
//! `unsafe` and is wrapped by safe functions in `lib.rs`.

use core::ffi::{c_char, c_void};

pub type JniEnv = *mut c_void;
pub type JObject = *mut c_void;

pub type LogSink = unsafe extern "C" fn(level: i32, message: *const c_char);

#[repr(C)]
pub struct RuntimeConfig {
    pub size: u32,
    pub native_library_dir: *const c_char,
    pub files_dir: *const c_char,
    pub cache_dir: *const c_char,
    pub api_level: i32,
    pub log_sink: Option<LogSink>,
}

#[repr(C)]
pub struct Caps {
    pub size: u32,
    pub api_level: i32,
    pub has_adpf: i32,
    pub gl_es_major: i32,
    pub gl_es_minor: i32,
    pub renderer: [c_char; 128],
    pub vendor: [c_char; 128],
    pub gl_version: [c_char; 64],
}

#[repr(C)]
pub struct FrameStats {
    pub size: u32,
    pub target_fps: i32,
    pub samples: u32,
    pub frames: u64,
    pub present_requests: u64,
    pub presents: u64,
    pub skipped_frames: u64,
    pub present_errors: u64,
    pub draw_errors: u64,
    pub jni_calls_in_frame: u64,
    pub refresh_hz: f64,
    pub avg_ms: f64,
    pub p50_ms: f64,
    pub p95_ms: f64,
    pub max_ms: f64,
}

#[repr(C)]
pub struct JvmConfig {
    pub size: u32,
    pub jre_dir: *const c_char,
    pub class_path: *const c_char,
    pub vm_args: *const *const c_char,
    pub vm_arg_count: u32,
    pub max_heap_mb: i32,
    pub initial_heap_mb: i32,
    pub active_processors: i32,
}

/// Mirrors stratum_launch_desc (ADR-0018): a launcher fills what it knows and
/// the core only reads it.
#[repr(C)]
pub struct LaunchDesc {
    pub size: u32,
    pub desc_version: u32,
    pub main_class: *const c_char,
    pub argv: *const *const c_char,
    pub argc: u32,
    pub flags: u32,
    pub prop_keys: *const *const c_char,
    pub prop_values: *const *const c_char,
    pub prop_count: u32,
    pub reserved0: u32,
}

#[repr(C)]
pub struct JvmInfo {
    pub size: u32,
    pub jni_version: i32,
    pub java_version: [c_char; 64],
    pub java_home: [c_char; 512],
    pub libjvm_path: [c_char; 512],
}

extern "C" {
    // C++ core. The public names in include/strata/strata.h are #[no_mangle]
    // wrappers in host_abi.rs (the C++ definitions carry an _impl suffix),
    // because rustc links this archive with --exclude-libs,ALL and hides it.
    #[link_name = "stratum_runtime_init_impl"]
    pub fn stratum_runtime_init(cfg: *const RuntimeConfig) -> i32;
    #[link_name = "stratum_runtime_shutdown_impl"]
    pub fn stratum_runtime_shutdown();
    #[link_name = "stratum_runtime_abi_string_impl"]
    pub fn stratum_runtime_abi_string() -> *const c_char;
    #[link_name = "stratum_runtime_caps_impl"]
    pub fn stratum_runtime_caps(out_caps: *mut Caps) -> i32;
    pub fn stratum_status_name(status: i32) -> *const c_char;
    pub fn strata_set_log_file(path: *const c_char) -> i32;
    // Mirrors a Rust-side message into the same file as the C++ core log.
    pub fn strata_log_line(level: i32, message: *const c_char);

    pub fn stratum_presenter_create(window: *mut c_void, out: *mut u64) -> i32;
    pub fn stratum_presenter_set_clear_color(h: u64, r: f32, g: f32, b: f32, a: f32) -> i32;
    #[link_name = "stratum_presenter_present_impl"]
    pub fn stratum_presenter_present(h: u64) -> i32;
    // The presenter/frame-loop C ABI exported for libglfw.so (ADR-0016). The C++
    // definitions carry an _impl suffix; the public names are #[no_mangle] wrappers
    // in lib.rs so they land in libstrata.so's .dynsym.
    #[link_name = "stratum_runtime_current_presenter_impl"]
    pub fn stratum_runtime_current_presenter(out: *mut u64) -> i32;
    #[link_name = "stratum_presenter_begin_frame_impl"]
    pub fn stratum_presenter_begin_frame(h: u64) -> i32;
    #[link_name = "stratum_presenter_get_size_impl"]
    pub fn stratum_presenter_get_size(h: u64, out_w: *mut i32, out_h: *mut i32) -> i32;
    #[link_name = "stratum_presenter_refresh_hz_impl"]
    pub fn stratum_presenter_refresh_hz(h: u64, out_hz: *mut f32) -> i32;
    #[link_name = "stratum_presenter_resize_impl"]
    pub fn stratum_presenter_resize(h: u64, width: i32, height: i32) -> i32;
    pub fn stratum_presenter_destroy(h: u64) -> i32;
    #[link_name = "stratum_frame_loop_start_impl"]
    pub fn stratum_frame_loop_start(h: u64, target_fps: i32) -> i32;
    #[link_name = "stratum_frame_loop_stop_impl"]
    pub fn stratum_frame_loop_stop() -> i32;
    #[link_name = "stratum_frame_loop_stats_impl"]
    pub fn stratum_frame_loop_stats(out_stats: *mut FrameStats) -> i32;

    pub fn stratum_plugin_load(path: *const c_char, out_plugin: *mut u64) -> i32;
    pub fn stratum_plugin_attach(presenter: u64, plugin: u64) -> i32;
    pub fn stratum_plugin_detach(presenter: u64) -> i32;
    pub fn stratum_plugin_destroy(plugin: u64) -> i32;
    pub fn stratum_plugin_describe(plugin: u64, out: *mut c_char, out_size: u32) -> i32;

    // Embedded JVM (ADR-0012)
    #[link_name = "stratum_jvm_boot_impl"]
    pub fn stratum_jvm_boot(cfg: *const JvmConfig) -> i32;
    #[link_name = "stratum_jvm_run_main_impl"]
    pub fn stratum_jvm_run_main(main_class: *const c_char) -> i32;
    #[link_name = "stratum_jvm_run_main_args_impl"]
    pub fn stratum_jvm_run_main_args(desc: *const LaunchDesc, out_exit_code: *mut i32) -> i32;
    // JNI edge: array arguments are marshalled in the C++ core, because the Rust
    // shell has no port of the JNIEnv function table.
    pub fn stratum_jvm_run_main_arrays(
        env: JniEnv,
        main_class: JObject,
        argv: JObject,
        prop_keys: JObject,
        prop_values: JObject,
        out_exit_code: *mut i32,
    ) -> i32;
    #[link_name = "stratum_jvm_get_info_impl"]
    pub fn stratum_jvm_get_info(out_info: *mut JvmInfo) -> i32;
    #[link_name = "stratum_jvm_shutdown_impl"]
    pub fn stratum_jvm_shutdown() -> i32;

    // JNI bridge: JNI entry points live in the JNIEnv function table, which is not
    // linkable from Rust, so the C++ core exposes them as flat C functions.
    pub fn strata_jni_utf_chars(env: JniEnv, s: JObject, is_copy: *mut u8) -> *const c_char;
    pub fn strata_jni_release_utf(env: JniEnv, s: JObject, chars: *const c_char);
    pub fn strata_jni_new_utf(env: JniEnv, text: *const c_char) -> JObject;
    pub fn strata_jni_native_window_from_surface(env: JniEnv, surface: JObject) -> *mut c_void;
}
