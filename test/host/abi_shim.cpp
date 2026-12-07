// Host-test shim (ADR-0016). In the shipped cdylib the public stratum_* C ABI
// is provided by #[no_mangle] Rust wrappers in lib.rs; the C++ core defines the
// *_impl implementations. The host tests link the C++ core directly (no Rust),
// so they need these thin forwards to satisfy main.cpp.
#include <strata/strata.h>

extern "C" const char* stratum_runtime_abi_string_impl(void);

extern "C" const char* stratum_runtime_abi_string(void) {
    return stratum_runtime_abi_string_impl();
}
