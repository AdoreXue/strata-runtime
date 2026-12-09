#pragma once

#include <strata/strata.h>

#include <jni.h>

#include <string>
#include <vector>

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

// Full launch path (ADR-0018): applies desc->prop_keys/prop_values as system
// properties, then runs main with desc->argv. *out_exit_code (may be NULL) gets
// 0 when main returned normally and non-zero otherwise.
stratum_status jvm_run_main_args(const stratum_launch_desc* desc, int32_t* out_exit_code);

// run_main() without the descriptor: used by the JNI edge
// (stratum_jvm_run_main_arrays) and by the descriptor path alike.
stratum_status run_main(JNIEnv* env, const char* main_class, const std::vector<std::string>& argv,
                        const std::vector<std::string>& prop_keys,
                        const std::vector<std::string>& prop_values, int32_t* out_exit_code);

stratum_status jvm_fill_info(stratum_jvm_info* out);

// Destroys the VM. The libraries stay mapped on purpose: dlclosing HotSpot after
// shutdown is not supported.
stratum_status jvm_shutdown();

}  // namespace stratum
