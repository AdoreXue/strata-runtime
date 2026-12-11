//! RAII guards for the FFI edge (ADR-0002).
//!
//! The shell hands handles and JNI resources to the C++ core across a C ABI, so
//! "release what you created" cannot rely on the C++ side getting a matching
//! call after an early return or a caught panic. Each resource that must be
//! released exactly once is wrapped here; the guard releases on drop, and the
//! success path explicitly gives ownership away with `into_raw`.
//!
//! What is deliberately *not* wrapped: JNI local references. A local ref is
//! freed by the JVM when the native method returns, even on an early return or
//! a panic, so the only local ref this shell creates (the string returned by
//! `strata_jni_new_utf`) is Java's from the moment it is returned and cannot
//! leak. A `LocalRef` guard here would be decoration. The modified-UTF-8 copy
//! *is* heap-owned and is not frame-scoped, which is why `UtfChars` exists.

use core::ffi::{c_char, CStr, c_void};
use core::marker::PhantomData;

use crate::ffi::{self, JniEnv, JObject};

extern "C" {
    // libandroid.so exports this directly; declared here because only the
    // OwnedWindow guard calls it now.
    fn ANativeWindow_release(window: *mut c_void);
}

/// An ANativeWindow taken from a Surface. Releases the window on drop unless
/// ownership was handed to the presenter with [`OwnedWindow::into_raw`].
pub struct OwnedWindow(*mut c_void);

impl OwnedWindow {
    /// Wraps a window the caller already owns. A null pointer is kept and simply
    /// not released, so the guard is always safe to construct.
    pub fn new(window: *mut c_void) -> Self {
        Self(window)
    }

    /// The raw pointer, for the call that takes ownership.
    pub fn as_ptr(&self) -> *mut c_void {
        self.0
    }

    pub fn is_null(&self) -> bool {
        self.0.is_null()
    }

    /// Gives the pointer away: the caller now owns it and no release happens.
    pub fn into_raw(self) -> *mut c_void {
        let raw = self.0;
        core::mem::forget(self);
        raw
    }
}

impl Drop for OwnedWindow {
    fn drop(&mut self) {
        if !self.0.is_null() {
            unsafe { ANativeWindow_release(self.0) };
        }
    }
}

/// A presenter handle. Destroys it on drop unless it was handed to the global
/// slot with [`Presenter::into_raw`].
pub struct Presenter(u64);

impl Presenter {
    pub fn new(handle: u64) -> Self {
        Self(handle)
    }

    pub fn into_raw(self) -> u64 {
        let handle = self.0;
        core::mem::forget(self);
        handle
    }
}

impl Drop for Presenter {
    fn drop(&mut self) {
        if self.0 != 0 {
            unsafe {
                let _ = ffi::stratum_presenter_destroy(self.0);
            }
        }
    }
}

/// A loaded plugin handle. Destroyed on drop unless ownership was handed over.
pub struct Plugin(u64);

impl Plugin {
    pub fn new(handle: u64) -> Self {
        Self(handle)
    }

    pub fn into_raw(self) -> u64 {
        let handle = self.0;
        core::mem::forget(self);
        handle
    }
}

impl Drop for Plugin {
    fn drop(&mut self) {
        if self.0 != 0 {
            unsafe {
                let _ = ffi::stratum_plugin_destroy(self.0);
            }
        }
    }
}

/// The modified-UTF-8 bytes of a Java string. Releases them with JNI on drop, so
/// an early return or a caught panic cannot leak the copy.
pub struct UtfChars {
    env: JniEnv,
    jstr: JObject,
    ptr: *const c_char,
    // Keeps the guard tied to the JNIEnv lifetime in spirit; raw pointers carry
    // no lifetime, so this marker documents the intent without adding one.
    _marker: PhantomData<()>,
}

impl UtfChars {
    /// # Safety
    /// `env` must be a valid JNIEnv and `jstr` a valid jstring (or null).
    /// Returns `None` for a null string or a failed conversion, in which case
    /// there is nothing to release.
    pub unsafe fn new(env: JniEnv, jstr: JObject) -> Option<Self> {
        if jstr.is_null() {
            return None;
        }
        let ptr = ffi::strata_jni_utf_chars(env, jstr, core::ptr::null_mut());
        if ptr.is_null() {
            None
        } else {
            Some(Self {
                env,
                jstr,
                ptr,
                _marker: PhantomData,
            })
        }
    }

    pub fn as_str(&self) -> std::borrow::Cow<'_, str> {
        unsafe { CStr::from_ptr(self.ptr) }.to_string_lossy()
    }
}

impl Drop for UtfChars {
    fn drop(&mut self) {
        unsafe { ffi::strata_jni_release_utf(self.env, self.jstr, self.ptr) };
    }
}
