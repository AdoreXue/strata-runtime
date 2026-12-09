#pragma once

/* Internal side of the host-facing C ABI (ADR-0019).
 *
 * The public names in include/strata/strata.h are #[no_mangle] wrappers in the
 * Rust shell (rust/strata/src/host_abi.rs), because rustc links the C++ core as
 * a static archive with --exclude-libs,ALL and no linker flag can re-expose it.
 * C++ keeps the definitions under an _impl suffix so the two sets of symbols
 * never collide, and internal C++ callers use these declarations. */

#include <strata/strata.h>

extern "C" {

stratum_status stratum_runtime_init_impl(const stratum_runtime_config* cfg);
void stratum_runtime_shutdown_impl(void);
stratum_status stratum_runtime_caps_impl(stratum_caps* out_caps);

stratum_status stratum_jvm_boot_impl(const stratum_jvm_config* cfg);
stratum_status stratum_jvm_run_main_impl(const char* main_class);
stratum_status stratum_jvm_run_main_args_impl(const stratum_launch_desc* desc,
                                              int32_t* out_exit_code);
stratum_status stratum_jvm_get_info_impl(stratum_jvm_info* out_info);
stratum_status stratum_jvm_shutdown_impl(void);

}  // extern "C"
