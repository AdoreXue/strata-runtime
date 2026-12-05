#pragma once

#include <strata/strata.h>

#include <string>

namespace stratum {

// Embedded HotSpot state (ADR-0012). The JRE arrives with the APK and is
// extracted to a writable directory; the core dlopens libjli/libjvm from there
// and creates the VM once per process.
struct JvmState {
    bool booted = false;
    void* jli = nullptr;
    void* jvm_lib = nullptr;
    void* vm = nullptr; /* JavaVM* */
    std::string jre_dir;
    std::string libjre_dir; /* <jre>/lib/<arch>, where <arch> is probed */
    std::string libjvm_path;
    std::string class_path;
    int32_t jni_version = 0;
    std::string java_version;
    std::string java_home;
};

JvmState& jvm();

// Locates <jre>/lib/<arch> by looking for server|client/libjvm.so. Returns
// STRATUM_E_IO when the layout is not a JRE.
stratum_status jvm_locate(const char* jre_dir, std::string* out_libjre_dir,
                          std::string* out_libjvm);

// Creates the VM. Extra options come from cfg->vm_args plus the fixed set that
// HotSpot needs on Android (see docs/jre-bootstrap.md).
stratum_status jvm_boot(const stratum_jvm_config* cfg);

// Runs <main_class>.main(String[]) on the calling thread. Blocks until main
// returns. Any pending Java exception is described to the log and reported as
// STRATUM_E_PLATFORM.
stratum_status jvm_run_main(const char* main_class);

stratum_status jvm_fill_info(stratum_jvm_info* out);

// Destroys the VM. The libraries stay mapped on purpose: dlclosing HotSpot after
// shutdown is not supported.
stratum_status jvm_shutdown();

}  // namespace stratum
