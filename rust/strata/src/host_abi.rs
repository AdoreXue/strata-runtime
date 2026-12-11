//! Host-facing C ABI (ADR-0019).
//!
//! A host application that is *not* this module's Java class cannot call
//! `Java_com_strata_core_*`: those symbols are bound to a package name. So the
//! launch surface a launcher APK needs is exported here as plain C functions,
//! which any JNI `dlsym` or `System.load` + `RegisterNatives`-free path can reach.
//!
//! Placement rule: the C++ core defines the bodies with an `_impl` suffix and
//! these wrappers re-export the public name, because rustc links the C++ static
//! archive with `--exclude-libs,ALL` and `-fvisibility=hidden`, which keeps
//! every archive symbol out of libstrata.so's `.dynsym` (see build.rs).
//!
//! Each entry goes through the same panic firewall as the JNI entries
//! (`super::ffi_status` / `super::ffi_void`), so "every extern entry is
//! guarded" holds for the whole crate and not just for lib.rs.

use super::ffi::{Caps, JvmConfig, JvmInfo, LaunchDesc, RuntimeConfig};
use super::{ffi_status, ffi_void};

/// Bootstraps the runtime: directories, api level and the log sink. The host
/// calls this once, before any presenter exists (ADR-0006).
#[no_mangle]
pub extern "C" fn stratum_runtime_init(cfg: *const RuntimeConfig) -> i32 {
    ffi_status("stratum_runtime_init", || unsafe {
        Ok(super::ffi::stratum_runtime_init(cfg))
    })
}

/// Tears the runtime down: frame loop, plugins, presenters, JVM.
#[no_mangle]
pub extern "C" fn stratum_runtime_shutdown() {
    ffi_void("stratum_runtime_shutdown", || unsafe {
        super::ffi::stratum_runtime_shutdown();
        Ok::<(), i32>(())
    })
}

/// Fills the capability struct the host sizes and owns; unknown features stay 0.
#[no_mangle]
pub extern "C" fn stratum_runtime_caps(out_caps: *mut Caps) -> i32 {
    ffi_status("stratum_runtime_caps", || unsafe {
        Ok(super::ffi::stratum_runtime_caps(out_caps))
    })
}

/// Creates the embedded JVM. The class path is fixed here and cannot change
/// afterwards, so the launcher assembles it before boot.
#[no_mangle]
pub extern "C" fn stratum_jvm_boot(cfg: *const JvmConfig) -> i32 {
    ffi_status("stratum_jvm_boot", || unsafe {
        Ok(super::ffi::stratum_jvm_boot(cfg))
    })
}

/// Runs `main(String[])` with no arguments; kept for compatibility.
#[no_mangle]
pub extern "C" fn stratum_jvm_run_main(main_class: *const core::ffi::c_char) -> i32 {
    ffi_status("stratum_jvm_run_main", || unsafe {
        Ok(super::ffi::stratum_jvm_run_main(main_class))
    })
}

/// Runs `main(String[])` with argv and system properties (ADR-0018). The
/// properties are applied before main, so the launcher can pass
/// -Djava.library.path / -Dorg.lwjgl.librarypath / -Dorg.lwjgl.opengl.libname.
#[no_mangle]
pub extern "C" fn stratum_jvm_run_main_args(desc: *const LaunchDesc, out_exit_code: *mut i32) -> i32 {
    ffi_status("stratum_jvm_run_main_args", || unsafe {
        Ok(super::ffi::stratum_jvm_run_main_args(desc, out_exit_code))
    })
}

/// Java version, java.home and the libjvm path actually loaded.
#[no_mangle]
pub extern "C" fn stratum_jvm_get_info(out_info: *mut JvmInfo) -> i32 {
    ffi_status("stratum_jvm_get_info", || unsafe {
        Ok(super::ffi::stratum_jvm_get_info(out_info))
    })
}

/// Destroys the JVM and releases the thread it was created on.
#[no_mangle]
pub extern "C" fn stratum_jvm_shutdown() -> i32 {
    ffi_status("stratum_jvm_shutdown", || unsafe {
        Ok(super::ffi::stratum_jvm_shutdown())
    })
}
