//! Strata runtime shell.
//!
//! Rust owns the JNI edge and the plugin-facing ABI; the C++ core owns EGL,
//! the frame loop and the single swap point. Nothing in here is called per
//! frame: the frame loop lives entirely in native code.
//!
//! Every `extern "C"` / `extern "system"` entry below runs its body through
//! [`boundary::catch`], so a Rust panic is turned into the E_PANIC status
//! instead of unwinding into C or aborting the process (ADR-0002). Resources
//! that must be released exactly once are owned by the guards in [`guard`].

mod boundary;
mod ffi;
mod guard;
#[allow(dead_code)] // exported, never called from Rust
mod host_abi;

use core::ffi::{c_char, CStr};
use std::ffi::CString;
use std::sync::atomic::{AtomicI32, AtomicU64, Ordering};
use std::sync::Once;

use boundary::{Result, Status, E_PANIC, OK};
use ffi::*;

fn status_name(status: Status) -> String {
    unsafe {
        let ptr = stratum_status_name(status);
        if ptr.is_null() {
            return format!("E_UNKNOWN({})", status);
        }
        CStr::from_ptr(ptr).to_string_lossy().into_owned()
    }
}

/// # Safety
/// `env` must be a valid JNIEnv and `value` a valid jstring (or null).
unsafe fn read_jstring(env: JniEnv, value: JObject) -> String {
    match guard::UtfChars::new(env, value) {
        // The guard releases the UTF chars on drop, including on a caught panic.
        Some(chars) => chars.as_str().into_owned(),
        None => String::new(),
    }
}

fn to_cstring(value: &str) -> CString {
    CString::new(value.replace('\0', "")).unwrap_or_default()
}

unsafe fn return_string(env: JniEnv, value: &str) -> JObject {
    let text = to_cstring(value);
    strata_jni_new_utf(env, text.as_ptr())
}

// ---- FFI boundary helpers ------------------------------------------------
//
// All three take the body by value and wrap it in `AssertUnwindSafe` so call
// sites never have to spell out the unwind-safety bounds. On a panic they log
// one line and return `E_PANIC`; on a core error they log the status name and
// return the status itself, so callers keep their original error codes.

fn ffi_status(ctx: &str, body: impl FnOnce() -> Result<Status>) -> Status {
    match boundary::catch(std::panic::AssertUnwindSafe(body)) {
        boundary::Outcome::Ok(status) => status,
        boundary::Outcome::Err(status) => {
            log_error(&format!("{} failed: {} ({})", ctx, status_name(status), status));
            status
        }
        boundary::Outcome::Panic => {
            log_error(&format!("{} panicked at the FFI boundary, contained", ctx));
            E_PANIC
        }
    }
}

fn ffi_value<T>(ctx: &str, default: T, body: impl FnOnce() -> Result<T>) -> T {
    match boundary::catch(std::panic::AssertUnwindSafe(body)) {
        boundary::Outcome::Ok(value) => value,
        boundary::Outcome::Err(status) => {
            log_error(&format!("{} failed: {} ({})", ctx, status_name(status), status));
            default
        }
        boundary::Outcome::Panic => {
            log_error(&format!("{} panicked at the FFI boundary, contained", ctx));
            default
        }
    }
}

fn ffi_void(ctx: &str, body: impl FnOnce() -> Result<()>) {
    match boundary::catch(std::panic::AssertUnwindSafe(body)) {
        boundary::Outcome::Ok(()) => {}
        boundary::Outcome::Err(status) => {
            log_error(&format!("{} failed: {} ({})", ctx, status_name(status), status));
        }
        boundary::Outcome::Panic => {
            log_error(&format!("{} panicked at the FFI boundary, contained", ctx));
        }
    }
}

// ---- JNI entries ---------------------------------------------------------

/// Debug aid: mirror core logs into a file on disk (see strata_set_log_file).
#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeSetLogFile(
    env: JniEnv,
    _class: JObject,
    path: JObject,
) -> i32 {
    ffi_status("nativeSetLogFile", || unsafe {
        let path = to_cstring(&read_jstring(env, path));
        boundary::check(strata_set_log_file(path.as_ptr()))?;
        Ok(OK)
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeAbiVersion(
    env: JniEnv,
    _class: JObject,
) -> JObject {
    ffi_value("nativeAbiVersion", core::ptr::null_mut(), || unsafe {
        let ptr = stratum_runtime_abi_string();
        let version = if ptr.is_null() {
            "unknown".to_string()
        } else {
            CStr::from_ptr(ptr).to_string_lossy().into_owned()
        };
        Ok(return_string(env, &version))
    })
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
    ffi_status("nativeInit", || unsafe {
        install_panic_hook();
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
        boundary::check(stratum_runtime_init(&cfg))?;
        Ok(OK)
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeShutdown(
    _env: JniEnv,
    _class: JObject,
) {
    ffi_void("nativeShutdown", || unsafe {
        let _ = stratum_frame_loop_stop();
        stratum_runtime_shutdown();
        Ok(())
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeCaps(
    env: JniEnv,
    _class: JObject,
) -> JObject {
    ffi_value("nativeCaps", core::ptr::null_mut(), || unsafe {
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
            return Ok(return_string(env, &format!("error: {}", status_name(status))));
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
        Ok(return_string(env, &text))
    })
}

fn cstr_array(buffer: &[c_char]) -> String {
    unsafe { CStr::from_ptr(buffer.as_ptr()) }.to_string_lossy().into_owned()
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeAttachSurface(
    env: JniEnv,
    _class: JObject,
    surface: JObject,
    target_fps: i32,
) -> i32 {
    ffi_status("nativeAttachSurface", || unsafe {
        if surface.is_null() {
            return Err(-1);
        }
        // The window is released here unless the presenter takes it (success).
        let window = guard::OwnedWindow::new(strata_jni_native_window_from_surface(env, surface));
        if window.is_null() {
            log_error("ANativeWindow_fromSurface returned null");
            return Err(-2);
        }
        let mut handle: u64 = 0;
        boundary::check(stratum_presenter_create(window.as_ptr(), &mut handle))?;
        // Success: the presenter owns the window now.
        window.into_raw();
        // Destroyed automatically if the frame loop fails to start.
        let presenter = guard::Presenter::new(handle);
        let _ = stratum_presenter_set_clear_color(handle, 0.06, 0.13, 0.22, 1.0);
        boundary::check(stratum_frame_loop_start(handle, target_fps))?;
        PRESENTER_HANDLE.store(presenter.into_raw(), Ordering::Release);
        Ok(OK)
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeDetachSurface(
    _env: JniEnv,
    _class: JObject,
) {
    ffi_void("nativeDetachSurface", || unsafe {
        let handle = PRESENTER_HANDLE.swap(0, Ordering::AcqRel);
        let _ = stratum_frame_loop_stop();
        if handle != 0 {
            boundary::check(stratum_presenter_destroy(handle))?;
        }
        Ok(())
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativePresentOnce(
    _env: JniEnv,
    _class: JObject,
) -> i32 {
    ffi_status("nativePresentOnce", || {
        let handle = PRESENTER_HANDLE.load(Ordering::Acquire);
        if handle == 0 {
            return Err(-1);
        }
        boundary::check(stratum_presenter_present(handle))?;
        Ok(OK)
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeResize(
    _env: JniEnv,
    _class: JObject,
    width: i32,
    height: i32,
) -> i32 {
    ffi_status("nativeResize", || {
        let handle = PRESENTER_HANDLE.load(Ordering::Acquire);
        if handle == 0 {
            return Err(-1);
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
        Ok(status)
    })
}
#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeFrameStats(
    env: JniEnv,
    _class: JObject,
) -> JObject {
    ffi_value("nativeFrameStats", core::ptr::null_mut(), || unsafe {
        let mut stats: FrameStats = core::mem::zeroed();
        stats.size = core::mem::size_of::<FrameStats>() as u32;
        let status = stratum_frame_loop_stats(&mut stats);
        if status != OK {
            return Ok(return_string(env, &format!("error: {}", status_name(status))));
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
        Ok(return_string(env, &text))
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeLoadPlugin(
    env: JniEnv,
    _class: JObject,
    path: JObject,
) -> u64 {
    ffi_value("nativeLoadPlugin", 0u64, || unsafe {
        let path = to_cstring(&read_jstring(env, path));
        let mut handle: u64 = 0;
        let status = stratum_plugin_load(path.as_ptr(), &mut handle);
        if status != OK {
            log_error(&format!(
                "stratum_plugin_load('{}') failed: {}",
                path.to_string_lossy(),
                status_name(status)
            ));
            return Ok(0u64);
        }
        // Destroyed on drop unless the global slot takes it.
        let plugin = guard::Plugin::new(handle);
        PLUGIN_HANDLE.store(plugin.into_raw(), Ordering::Release);
        Ok(handle)
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeAttachPlugin(
    _env: JniEnv,
    _class: JObject,
) -> i32 {
    ffi_status("nativeAttachPlugin", || unsafe {
        let presenter = PRESENTER_HANDLE.load(Ordering::Acquire);
        let plugin = PLUGIN_HANDLE.load(Ordering::Acquire);
        if presenter == 0 || plugin == 0 {
            return Err(-1);
        }
        let status = stratum_plugin_attach(presenter, plugin);
        if status != OK {
            log_error(&format!("stratum_plugin_attach failed: {}", status_name(status)));
        }
        Ok(status)
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeDescribePlugin(
    env: JniEnv,
    _class: JObject,
) -> JObject {
    ffi_value("nativeDescribePlugin", core::ptr::null_mut(), || unsafe {
        let plugin = PLUGIN_HANDLE.load(Ordering::Acquire);
        if plugin == 0 {
            return Ok(return_string(env, "(no plugin)"));
        }
        // c_char is signed on x86_64 and unsigned on aarch64; spell it out so the
        // host build and the Android build agree.
        let mut buffer = [0 as c_char; 256];
        let status = stratum_plugin_describe(plugin, buffer.as_mut_ptr(), buffer.len() as u32);
        if status != OK {
            return Ok(return_string(env, &format!("error: {}", status_name(status))));
        }
        Ok(return_string(env, &cstr_array(&buffer)))
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeDetachPlugin(
    _env: JniEnv,
    _class: JObject,
) {
    ffi_void("nativeDetachPlugin", || unsafe {
        let presenter = PRESENTER_HANDLE.load(Ordering::Acquire);
        if presenter != 0 {
            let _ = stratum_plugin_detach(presenter);
        }
        let plugin = PLUGIN_HANDLE.swap(0, Ordering::AcqRel);
        if plugin != 0 {
            boundary::check(stratum_plugin_destroy(plugin))?;
        }
        Ok(())
    })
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
    ffi_status("nativeBootJvm", || unsafe {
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
        boundary::check(stratum_jvm_boot(&cfg))?;
        Ok(OK)
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeRunMain(
    env: JniEnv,
    _class: JObject,
    main_class: JObject,
) -> i32 {
    ffi_status("nativeRunMain", || unsafe {
        let main_class = to_cstring(&read_jstring(env, main_class));
        boundary::check(stratum_jvm_run_main(main_class.as_ptr()))?;
        Ok(OK)
    })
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
    ffi_status("nativeRunMainArgs", || {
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
        Ok(status)
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeLastMainExitCode(
    _env: JniEnv,
    _class: JObject,
) -> i32 {
    ffi_status("nativeLastMainExitCode", || Ok(LAST_LAUNCH_EXIT_CODE.load(Ordering::Relaxed)))
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeJvmInfo(
    env: JniEnv,
    _class: JObject,
) -> JObject {
    ffi_value("nativeJvmInfo", core::ptr::null_mut(), || unsafe {
        let mut info = JvmInfo {
            size: core::mem::size_of::<JvmInfo>() as u32,
            jni_version: 0,
            java_version: [0 as c_char; 64],
            java_home: [0 as c_char; 512],
            libjvm_path: [0 as c_char; 512],
        };
        let status = stratum_jvm_get_info(&mut info);
        if status != OK {
            return Ok(return_string(env, &format!("jvm: {}", status_name(status))));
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
        Ok(return_string(env, &text))
    })
}

#[no_mangle]
pub extern "system" fn Java_com_strata_core_NativeBridge_nativeShutdownJvm(
    _env: JniEnv,
    _class: JObject,
) -> i32 {
    ffi_status("nativeShutdownJvm", || unsafe { Ok(stratum_jvm_shutdown()) })
}

// ---- Process state -------------------------------------------------------

static PRESENTER_HANDLE: AtomicU64 = AtomicU64::new(0);
static PLUGIN_HANDLE: AtomicU64 = AtomicU64::new(0);

extern "C" {
    // libandroid.so exports this directly.
    fn __android_log_write(prio: i32, tag: *const c_char, text: *const c_char) -> i32;
}

fn log_error(message: &str) {
    let text = to_cstring(message);
    let tag = CString::new("Strata").unwrap_or_default();
    unsafe {
        __android_log_write(6 /* ANDROID_LOG_ERROR */, tag.as_ptr(), text.as_ptr());
        // Mirror into the core log file as well: the mirrored file is the only
        // evidence that survives a crashed process (see strata_set_log_file).
        strata_log_line(6 /* STRATUM_LOG_ERROR */, text.as_ptr());
    }
}

static PANIC_HOOK: Once = Once::new();

/// Installs a panic hook that leaves a breadcrumb in the mirrored log before the
/// panic unwinds to [`boundary::catch`] at the FFI edge, where it becomes
/// E_PANIC. The hook fires on every panic (including the contained ones), so a
/// launched session that hits one still shows a line in launcher.log.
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
//
// These are called from a C caller (libglfw), so they get the same panic
// firewall as the JNI entries: unwinding into C is never allowed.

#[no_mangle]
pub extern "C" fn stratum_runtime_abi_string() -> *const c_char {
    ffi_value("stratum_runtime_abi_string", core::ptr::null(), || unsafe {
        Ok(ffi::stratum_runtime_abi_string())
    })
}

#[no_mangle]
pub extern "C" fn stratum_runtime_current_presenter(out: *mut u64) -> i32 {
    ffi_status("stratum_runtime_current_presenter", || unsafe {
        Ok(ffi::stratum_runtime_current_presenter(out))
    })
}

#[no_mangle]
pub extern "C" fn stratum_presenter_begin_frame(h: u64) -> i32 {
    ffi_status("stratum_presenter_begin_frame", || unsafe {
        Ok(ffi::stratum_presenter_begin_frame(h))
    })
}

#[no_mangle]
pub extern "C" fn stratum_presenter_resize(h: u64, width: i32, height: i32) -> i32 {
    ffi_status("stratum_presenter_resize", || unsafe {
        Ok(ffi::stratum_presenter_resize(h, width, height))
    })
}

#[no_mangle]
pub extern "C" fn stratum_presenter_present(h: u64) -> i32 {
    ffi_status("stratum_presenter_present", || unsafe {
        Ok(ffi::stratum_presenter_present(h))
    })
}

#[no_mangle]
pub extern "C" fn stratum_presenter_get_size(h: u64, out_w: *mut i32, out_h: *mut i32) -> i32 {
    ffi_status("stratum_presenter_get_size", || unsafe {
        Ok(ffi::stratum_presenter_get_size(h, out_w, out_h))
    })
}

#[no_mangle]
pub extern "C" fn stratum_presenter_refresh_hz(h: u64, out_hz: *mut f32) -> i32 {
    ffi_status("stratum_presenter_refresh_hz", || unsafe {
        Ok(ffi::stratum_presenter_refresh_hz(h, out_hz))
    })
}

#[no_mangle]
pub extern "C" fn stratum_frame_loop_start(h: u64, target_fps: i32) -> i32 {
    ffi_status("stratum_frame_loop_start", || unsafe {
        Ok(ffi::stratum_frame_loop_start(h, target_fps))
    })
}

#[no_mangle]
pub extern "C" fn stratum_frame_loop_stop() -> i32 {
    ffi_status("stratum_frame_loop_stop", || unsafe { Ok(ffi::stratum_frame_loop_stop()) })
}

#[no_mangle]
pub extern "C" fn stratum_frame_loop_stats(out_stats: *mut ffi::FrameStats) -> i32 {
    ffi_status("stratum_frame_loop_stats", || unsafe {
        Ok(ffi::stratum_frame_loop_stats(out_stats))
    })
}