//! Strata runtime shell.
//!
//! Rust owns the JNI edge and the plugin-facing ABI; the C++ core owns EGL,
//! the frame loop and the single swap point. Nothing in here is called per
//! frame: the frame loop lives entirely in native code.

mod ffi;

use core::ffi::{c_char, c_void, CStr};
use std::ffi::CString;
use std::sync::atomic::{AtomicU64, Ordering};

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

#[no_mangle]
pub extern "system" fn Java_top_next_strata_NativeBridge_nativeAbiVersion(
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
pub extern "system" fn Java_top_next_strata_NativeBridge_nativeInit(
    env: JniEnv,
    _class: JObject,
    lib_dir: JObject,
    files_dir: JObject,
    cache_dir: JObject,
    api_level: i32,
) -> i32 {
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
pub extern "system" fn Java_top_next_strata_NativeBridge_nativeShutdown(
    _env: JniEnv,
    _class: JObject,
) {
    unsafe {
        let _ = stratum_frame_loop_stop();
        stratum_runtime_shutdown();
    }
}

#[no_mangle]
pub extern "system" fn Java_top_next_strata_NativeBridge_nativeCaps(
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
pub extern "system" fn Java_top_next_strata_NativeBridge_nativeAttachSurface(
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
pub extern "system" fn Java_top_next_strata_NativeBridge_nativeDetachSurface(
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
pub extern "system" fn Java_top_next_strata_NativeBridge_nativePresentOnce(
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

extern "C" {
    // libandroid.so exports these directly.
    fn ANativeWindow_release(window: *mut c_void);
    fn __android_log_write(prio: i32, tag: *const c_char, text: *const c_char) -> i32;
}

static PRESENTER_HANDLE: AtomicU64 = AtomicU64::new(0);

fn log_error(message: &str) {
    let text = to_cstring(message);
    let tag = CString::new("Strata").unwrap();
    unsafe {
        __android_log_write(6 /* ANDROID_LOG_ERROR */, tag.as_ptr(), text.as_ptr());
    }
}
