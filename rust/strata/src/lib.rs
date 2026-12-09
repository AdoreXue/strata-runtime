//! Strata runtime shell.
//!
//! Rust owns the JNI edge and the plugin-facing ABI; the C++ core owns EGL,
//! the frame loop and the single swap point. Nothing in here is called per
//! frame: the frame loop lives entirely in native code.

mod ffi;
#[allow(dead_code)] // exported, never called from Rust
mod host_abi;

use core::ffi::{c_char, c_void, CStr};
use std::ffi::CString;
use std::sync::atomic::{AtomicI32, AtomicU64, Ordering};
use std::sync::Once;

use ffi::*;

const OK: i32 = 0;

fn status_name(status: i32) -> String {
    unsafe {
        let ptr = stratum_status_name(status);
        if ptr.is_null() {
            return format!("E_UNKNOWN({})", status);
        }
        CStr::from_ptr(ptr).to_string_lossy().into_owned()
    }
}

/// # Safety
/// `env` must be a valid JNIEnv and `value` a valid jstring.
unsafe fn read_jstring(env: JniEnv, value: JObject) -> String {
    if value.is_null() {
        return String::new();
    }
    let chars = strata_jni_utf_chars(env, value, core::ptr::null_mut());
    if chars.is_null() {
        return String::new();
    }
    let out = CStr::from_ptr(chars).to_string_lossy().into_owned();
    strata_jni_release_utf(env, value, chars);
    out
}

fn to_cstring(value: &str) -> CString {
    CString::new(value.replace('\0', "")).unwrap_or_default()
}

unsafe fn return_string(env: JniEnv, value: &str) -> JObject {
    let text = to_cstring(value);
    strata_jni_new_utf(env, text.as_ptr())
}

/// Debug aid: mirror core logs into a file on disk (see strata_set_log_file).
#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeSetLogFile(
    env: JniEnv,
    _class: JObject,
    path: JObject,
) -> i32 {
    unsafe {
        let path = to_cstring(&read_jstring(env, path));
        strata_set_log_file(path.as_ptr())
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeAbiVersion(
    env: JniEnv,
    _class: JObject,
) -> JObject {
    unsafe {
        let ptr = stratum_runtime_abi_string();
        let version = if ptr.is_null() {
            "unknown".to_string()
        } else {
            CStr::from_ptr(ptr).to_string_lossy().into_owned()
        };
        return_string(env, &version)
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeInit(
    env: JniEnv,
    _class: JObject,
    lib_dir: JObject,
    files_dir: JObject,
    cache_dir: JObject,
    api_level: i32,
) -> i32 {
    install_panic_hook();
    unsafe {
        let lib_dir = to_cstring(&read_jstring(env, lib_dir));
        let files_dir = to_cstring(&read_jstring(env, files_dir));
        let cache_dir = to_cstring(&read_jstring(env, cache_dir));

        let cfg = RuntimeConfig {
            size: core::mem::size_of::<RuntimeConfig>() as u32,
            native_library_dir: lib_dir.as_ptr(),
            files_dir: files_dir.as_ptr(),
            cache_dir: cache_dir.as_ptr(),
            api_level,
            log_sink: None,
        };
        let status = stratum_runtime_init(&cfg);
        if status != OK {
            log_error(&format!(
                "stratum_runtime_init failed: {}",
                status_name(status)
            ));
        }
        status
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeShutdown(
    _env: JniEnv,
    _class: JObject,
) {
    unsafe {
        let _ = stratum_frame_loop_stop();
        stratum_runtime_shutdown();
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeCaps(
    env: JniEnv,
    _class: JObject,
) -> JObject {
    unsafe {
        let mut caps = Caps {
            size: core::mem::size_of::<Caps>() as u32,
            api_level: 0,
            has_adpf: 0,
            gl_es_major: 0,
            gl_es_minor: 0,
            renderer: [0; 128],
            vendor: [0; 128],
            gl_version: [0; 64],
        };
        let status = stratum_runtime_caps(&mut caps);
        if status != OK {
            return return_string(env, &format!("error: {}", status_name(status)));
        }
        let text = format!(
            "api={} adpf={} gles={}.{} renderer={} vendor={} version={}",
            caps.api_level,
            caps.has_adpf,
            caps.gl_es_major,
            caps.gl_es_minor,
            cstr_array(&caps.renderer),
            cstr_array(&caps.vendor),
            cstr_array(&caps.gl_version)
        );
        return_string(env, &text)
    }
}

fn cstr_array(buffer: &[c_char]) -> String {
    unsafe {
        let ptr = buffer.as_ptr();
        CStr::from_ptr(ptr).to_string_lossy().into_owned()
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeAttachSurface(
    env: JniEnv,
    _class: JObject,
    surface: JObject,
    target_fps: i32,
) -> i32 {
    unsafe {
        if surface.is_null() {
            return -1;
        }
        let window = strata_jni_native_window_from_surface(env, surface);
        if window.is_null() {
            log_error("ANativeWindow_fromSurface returned null");
            return -2;
        }
        let mut handle: u64 = 0;
        let status = stratum_presenter_create(window, &mut handle);
        if status != OK {
            log_error(&format!(
                "stratum_presenter_create failed: {}",
                status_name(status)
            ));
            // The presenter takes ownership on success only; release on failure.
            ANativeWindow_release(window);
            return status;
        }
        let _ = stratum_presenter_set_clear_color(handle, 0.06, 0.13, 0.22, 1.0);
        let status = stratum_frame_loop_start(handle, target_fps);
        if status != OK {
            log_error(&format!(
                "stratum_frame_loop_start failed: {}",
                status_name(status)
            ));
            let _ = stratum_presenter_destroy(handle);
            return status;
        }
        PRESENTER_HANDLE.store(handle, Ordering::Release);
        OK
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeDetachSurface(
    _env: JniEnv,
    _class: JObject,
) {
    unsafe {
        let handle = PRESENTER_HANDLE.swap(0, Ordering::AcqRel);
        let _ = stratum_frame_loop_stop();
        if handle != 0 {
            let status = stratum_presenter_destroy(handle);
            if status != OK {
                log_error(&format!(
                    "stratum_presenter_destroy failed: {}",
                    status_name(status)
                ));
            }
        }
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativePresentOnce(
    _env: JniEnv,
    _class: JObject,
) -> i32 {
    unsafe {
        let handle = PRESENTER_HANDLE.load(Ordering::Acquire);
        if handle == 0 {
            return -1;
        }
        stratum_presenter_present(handle)
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeResize(
    _env: JniEnv,
    _class: JObject,
    width: i32,
    height: i32,
) -> i32 {
    unsafe {
        let handle = PRESENTER_HANDLE.load(Ordering::Acquire);
        if handle == 0 {
            return -1;
        }
        let status = stratum_presenter_resize(handle, width, height);
        if status != OK {
            log_error(&format!(
                "stratum_presenter_resize({}x{}) failed: {}",
                width,
                height,
                status_name(status)
            ));
        }
        status
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeFrameStats(
    env: JniEnv,
    _class: JObject,
) -> JObject {
    unsafe {
        let mut stats: FrameStats = core::mem::zeroed();
        stats.size = core::mem::size_of::<FrameStats>() as u32;
        let status = stratum_frame_loop_stats(&mut stats);
        if status != OK {
            return return_string(env, &format!("error: {}", status_name(status)));
        }
        let text = format!(
            "frames={} samples={} avg={:.2} p50={:.2} p95={:.2} max={:.2} ms | \
             present req={} ok={} skip={} err={} draw_err={} jni={}",
            stats.frames,
            stats.samples,
            stats.avg_ms,
            stats.p50_ms,
            stats.p95_ms,
            stats.max_ms,
            stats.present_requests,
            stats.presents,
            stats.skipped_frames,
            stats.present_errors,
            stats.draw_errors,
            stats.jni_calls_in_frame
        );
        return_string(env, &text)
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeLoadPlugin(
    env: JniEnv,
    _class: JObject,
    path: JObject,
) -> u64 {
    unsafe {
        let path = to_cstring(&read_jstring(env, path));
        let mut handle: u64 = 0;
        let status = stratum_plugin_load(path.as_ptr(), &mut handle);
        if status != OK {
            log_error(&format!(
                "stratum_plugin_load('{}') failed: {}",
                path.to_string_lossy(),
                status_name(status)
            ));
            return 0;
        }
        PLUGIN_HANDLE.store(handle, Ordering::Release);
        handle
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeAttachPlugin(
    _env: JniEnv,
    _class: JObject,
) -> i32 {
    unsafe {
        let presenter = PRESENTER_HANDLE.load(Ordering::Acquire);
        let plugin = PLUGIN_HANDLE.load(Ordering::Acquire);
        if presenter == 0 || plugin == 0 {
            return -1;
        }
        let status = stratum_plugin_attach(presenter, plugin);
        if status != OK {
            log_error(&format!(
                "stratum_plugin_attach failed: {}",
                status_name(status)
            ));
        }
        status
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeDescribePlugin(
    env: JniEnv,
    _class: JObject,
) -> JObject {
    unsafe {
        let plugin = PLUGIN_HANDLE.load(Ordering::Acquire);
        if plugin == 0 {
            return return_string(env, "(no plugin)");
        }
        // c_char is signed on x86_64 and unsigned on aarch64; spell it out so the
        // host build and the Android build agree.
        let mut buffer = [0 as c_char; 256];
        let status = stratum_plugin_describe(plugin, buffer.as_mut_ptr(), buffer.len() as u32);
        if status != OK {
            return return_string(env, &format!("error: {}", status_name(status)));
        }
        return_string(env, &cstr_array(&buffer))
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeDetachPlugin(
    _env: JniEnv,
    _class: JObject,
) {
    unsafe {
        let presenter = PRESENTER_HANDLE.load(Ordering::Acquire);
        if presenter != 0 {
            let _ = stratum_plugin_detach(presenter);
        }
        let plugin = PLUGIN_HANDLE.swap(0, Ordering::AcqRel);
        if plugin != 0 {
            let status = stratum_plugin_destroy(plugin);
            if status != OK {
                log_error(&format!(
                    "stratum_plugin_destroy failed: {}",
                    status_name(status)
                ));
            }
        }
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeBootJvm(
    env: JniEnv,
    _class: JObject,
    jre_dir: JObject,
    class_path: JObject,
    max_heap_mb: i32,
    initial_heap_mb: i32,
    active_processors: i32,
) -> i32 {
    unsafe {
        let jre_dir = to_cstring(&read_jstring(env, jre_dir));
        let class_path = to_cstring(&read_jstring(env, class_path));
        let cfg = JvmConfig {
            size: core::mem::size_of::<JvmConfig>() as u32,
            jre_dir: jre_dir.as_ptr(),
            class_path: class_path.as_ptr(),
            vm_args: core::ptr::null(),
            vm_arg_count: 0,
            max_heap_mb,
            initial_heap_mb,
            active_processors,
        };
        let status = stratum_jvm_boot(&cfg);
        if status != OK {
            log_error(&format!("stratum_jvm_boot failed: {}", status_name(status)));
        }
        status
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeRunMain(
    env: JniEnv,
    _class: JObject,
    main_class: JObject,
) -> i32 {
    unsafe {
        let main_class = to_cstring(&read_jstring(env, main_class));
        let status = stratum_jvm_run_main(main_class.as_ptr());
        if status != OK {
            log_error(&format!(
                "stratum_jvm_run_main failed: {}",
                status_name(status)
            ));
        }
        status
    }
}

/// Exit code of the last launch (ADR-0018): main returning normally is 0, a
/// thrown exception or a missing class is non-zero. -1 before any launch.
static LAST_LAUNCH_EXIT_CODE: AtomicI32 = AtomicI32::new(-1);

/// Launch entry with arguments and system properties (ADR-0018). argv and the
/// property arrays may be null or empty; the core applies the properties before
/// it runs main, so -Djava.library.path and the -Dorg.lwjgl.* flags arrive
/// without vm_args (which are fixed once the VM exists).
#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeRunMainArgs(
    env: JniEnv,
    _class: JObject,
    main_class: JObject,
    argv: JObject,
    prop_keys: JObject,
    prop_values: JObject,
) -> i32 {
    let mut exit_code: i32 = -1;
    let status = unsafe {
        stratum_jvm_run_main_arrays(env, main_class, argv, prop_keys, prop_values, &mut exit_code)
    };
    LAST_LAUNCH_EXIT_CODE.store(exit_code, Ordering::Relaxed);
    if status != OK {
        log_error(&format!(
            "stratum_jvm_run_main_arrays failed: {} (main exit code {})",
            status_name(status),
            exit_code
        ));
    }
    status
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeLastMainExitCode(
    _env: JniEnv,
    _class: JObject,
) -> i32 {
    LAST_LAUNCH_EXIT_CODE.load(Ordering::Relaxed)
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeJvmInfo(
    env: JniEnv,
    _class: JObject,
) -> JObject {
    unsafe {
        let mut info = JvmInfo {
            size: core::mem::size_of::<JvmInfo>() as u32,
            jni_version: 0,
            java_version: [0 as c_char; 64],
            java_home: [0 as c_char; 512],
            libjvm_path: [0 as c_char; 512],
        };
        let status = stratum_jvm_get_info(&mut info);
        if status != OK {
            return return_string(env, &format!("jvm: {}", status_name(status)));
        }
        // One field per line: the debug host shows this text in a TextView and the
        // phone screen reader truncates a long single line, which would hide
        // java.home and libjvm during on-device acceptance.
        let text = format!(
            "java.version={}\njava.home={}\nlibjvm={}",
            cstr_array(&info.java_version),
            cstr_array(&info.java_home),
            cstr_array(&info.libjvm_path)
        );
        return_string(env, &text)
    }
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeShutdownJvm(
    _env: JniEnv,
    _class: JObject,
) -> i32 {
    unsafe { stratum_jvm_shutdown() }
}

extern "C" {
    // libandroid.so exports these directly.
    fn ANativeWindow_release(window: *mut c_void);
    fn __android_log_write(prio: i32, tag: *const c_char, text: *const c_char) -> i32;
}

static PRESENTER_HANDLE: AtomicU64 = AtomicU64::new(0);
static PLUGIN_HANDLE: AtomicU64 = AtomicU64::new(0);

fn log_error(message: &str) {
    let text = to_cstring(message);
    let tag = CString::new("Strata").unwrap();
    unsafe {
        __android_log_write(6 /* ANDROID_LOG_ERROR */, tag.as_ptr(), text.as_ptr());
        // Mirror into the core log file as well: the mirrored file is the only
        // evidence that survives a crashed process (see strata_set_log_file).
        strata_log_line(6 /* STRATUM_LOG_ERROR */, text.as_ptr());
    }
}

static PANIC_HOOK: Once = Once::new();

/// Rust panics abort this process (panic = "abort"), so the hook is the last
/// chance to leave a breadcrumb: it runs before the abort and writes a line
/// into the mirrored log file that the app exports after a crash.
fn install_panic_hook() {
    PANIC_HOOK.call_once(|| {
        let previous = std::panic::take_hook();
        std::panic::set_hook(Box::new(move |info| {
            let text = to_cstring(&format!("rust panic: {}", info));
            unsafe {
                strata_log_line(6 /* STRATUM_LOG_ERROR */, text.as_ptr());
            }
            previous(info);
        }));
    });
}


// ---- Exported C ABI for libglfw.so (ADR-0016) ------------------------------
// rustc links the C++ core as a static archive with --exclude-libs,ALL and
// emits a cdylib version script that only exports #[no_mangle] items. The C++
// definitions therefore carry an _impl suffix (see ffi.rs), and these thin
// #[no_mangle] wrappers are what actually lands in libstrata.so's .dynsym so
// libglfw.so can resolve them at dlopen time. Keep this list in sync with what
// compat/glfw imports (readelf --dyn-syms libglfw.so | grep " UND ").

#[no_mangle]
pub extern "C" fn stratum_runtime_abi_string() -> *const c_char {
    unsafe { ffi::stratum_runtime_abi_string() }
}

#[no_mangle]
pub extern "C" fn stratum_runtime_current_presenter(out: *mut u64) -> i32 {
    unsafe { ffi::stratum_runtime_current_presenter(out) }
}

#[no_mangle]
pub extern "C" fn stratum_presenter_begin_frame(h: u64) -> i32 {
    unsafe { ffi::stratum_presenter_begin_frame(h) }
}

#[no_mangle]
pub extern "C" fn stratum_presenter_resize(h: u64, width: i32, height: i32) -> i32 {
    unsafe { ffi::stratum_presenter_resize(h, width, height) }
}

#[no_mangle]
pub extern "C" fn stratum_presenter_present(h: u64) -> i32 {
    unsafe { ffi::stratum_presenter_present(h) }
}

#[no_mangle]
pub extern "C" fn stratum_presenter_get_size(h: u64, out_w: *mut i32, out_h: *mut i32) -> i32 {
    unsafe { ffi::stratum_presenter_get_size(h, out_w, out_h) }
}

#[no_mangle]
pub extern "C" fn stratum_presenter_refresh_hz(h: u64, out_hz: *mut f32) -> i32 {
    unsafe { ffi::stratum_presenter_refresh_hz(h, out_hz) }
}

#[no_mangle]
pub extern "C" fn stratum_frame_loop_start(h: u64, target_fps: i32) -> i32 {
    unsafe { ffi::stratum_frame_loop_start(h, target_fps) }
}

#[no_mangle]
pub extern "C" fn stratum_frame_loop_stop() -> i32 {
    unsafe { ffi::stratum_frame_loop_stop() }
}

#[no_mangle]
pub extern "C" fn stratum_frame_loop_stats(out_stats: *mut ffi::FrameStats) -> i32 {
    unsafe { ffi::stratum_frame_loop_stats(out_stats) }
}
