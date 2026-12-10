#include "jvm.h"

#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <dirent.h>
#include <dlfcn.h>
#include <signal.h>
#include <sys/stat.h>

#include <jni.h>

#include "internal.h"

/* The C ABI definitions below sit at namespace scope, so the internals they use
 * are imported here (same layout as runtime.cpp). */
using namespace stratum;

namespace stratum {
namespace {

JvmState g_jvm;
/* JavaVMOption::optionString points at these strings and HotSpot keeps the
 * pointers for the life of the VM, so they must outlive jvm_boot(). */
std::vector<std::string> g_option_storage;

bool is_directory(const std::string& path) {
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool is_regular(const std::string& path) {
    struct stat st {};
    return ::stat(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

std::string path_join(const std::string& a, const std::string& b) { return a + "/" + b; }

/* HotSpot resolves its own DT_NEEDED entries through the dynamic linker, and the
 * JRE libraries are not in the APK's library path once extracted. Prepending the
 * JRE directories is what Pojav does too; it must happen before libjvm is
 * loaded. */
void prepend_library_path(const std::string& dir) {
    const char* existing = ::getenv("LD_LIBRARY_PATH");
    std::string value = dir;
    if (existing != nullptr && *existing != '\0') {
        value += ':';
        value += existing;
    }
    if (::setenv("LD_LIBRARY_PATH", value.c_str(), 1) != 0) {
        SLOGW("setenv(LD_LIBRARY_PATH) failed; JRE libraries may not resolve");
    }
    SLOGD("LD_LIBRARY_PATH=%s", value.c_str());
}

/* HotSpot loads its own libraries (libjava, libnet, libnio, libzip...) with a
 * bare dlopen() once the VM is up, and Android's linker resolves those against
 * the app's linker namespace only -- LD_LIBRARY_PATH is ignored there. The JRE
 * libraries therefore cannot find each other: libnio.so needs libnet.so, which
 * needs libjvm.so, and the chain fails with "library \"libnet.so\" not found".
 * That is what breaks java.util.zip inside the VM. Mapping each library here by
 * absolute path with RTLD_GLOBAL registers its SONAME in the namespace, so the
 * later bare-name lookups by HotSpot bind to the mapping that already exists.
 * Several passes are needed because a library whose own dependencies are not
 * resident yet fails on the first one. Failures are not fatal: a library that
 * still will not load after the passes is simply one HotSpot does not need. */
/* Android hands every app process handlers it installed itself (libsigchain,
 * debuggerd). HotSpot replaces only the signals it owns, so whatever is left over
 * points at a handler that knows nothing about the VM's guard pages and takes the
 * process down silently the first time the VM faults on purpose - which happens
 * on the first implicit null check inside any class initialiser. Clearing the
 * table leaves the VM free to install its own handlers.
 *
 * SIGSEGV is set to SIG_IGN rather than SIG_DFL because bionic refuses to let an
 * app put SIGSEGV back to SIG_DFL; the VM replaces it moments later anyway.
 * Matches the clearing loop in PojavLauncher's jre_launcher.c. */
void reset_signal_handlers() {
    struct sigaction clean;
    std::memset(&clean, 0, sizeof(clean));
    sigemptyset(&clean.sa_mask);
    clean.sa_flags = 0;
    int cleared = 0;
    for (int sig = SIGHUP; sig < NSIG; ++sig) {
        clean.sa_handler = (sig == SIGSEGV) ? SIG_IGN : SIG_DFL;
        if (::sigaction(sig, &clean, nullptr) == 0) {
            ++cleared;
        }
    }
    SLOGI("signal table cleared for the VM: %d dispositions", cleared);
}

void preload_jre_libraries(const std::string& lib_dir, size_t* out_loaded, size_t* out_total) {
    *out_loaded = 0;
    *out_total = 0;
    if (lib_dir.empty() || !is_directory(lib_dir)) {
        return;
    }
    std::vector<std::string> pending;
    DIR* dir = ::opendir(lib_dir.c_str());
    if (dir == nullptr) {
        SLOGW("cannot scan %s for the preload pass", lib_dir.c_str());
        return;
    }
    while (dirent* entry = ::readdir(dir)) {
        if (entry->d_name[0] == '.') {
            continue;
        }
        const std::string name(entry->d_name);
        if (name.size() < 4 || name.compare(name.size() - 3, 3, ".so") != 0) {
            continue;
        }
        const std::string path = path_join(lib_dir, name);
        if (is_regular(path)) {
            pending.push_back(path);
        }
    }
    ::closedir(dir);
    *out_total = pending.size();

    constexpr int kPasses = 4;
    for (int pass = 0; pass < kPasses && !pending.empty(); ++pass) {
        std::vector<std::string> still_failing;
        for (const std::string& path : pending) {
            if (::dlopen(path.c_str(), RTLD_LAZY | RTLD_GLOBAL) != nullptr) {
                ++*out_loaded;
            } else {
                still_failing.push_back(path);
            }
        }
        if (still_failing.size() == pending.size()) {
            /* No progress in this pass: the rest need something that is not
             * here at all. One more pass cannot help. */
            pending.swap(still_failing);
            break;
        }
        pending.swap(still_failing);
    }
    if (!pending.empty()) {
        for (const std::string& path : pending) {
            SLOGD("preload skipped %s", path.c_str());
        }
    }
}

std::string read_property(JNIEnv* env, const char* name) {
    std::string result;
    jclass system_class = env->FindClass("java/lang/System");
    if (system_class == nullptr) {
        env->ExceptionClear();
        return result;
    }
    jmethodID get_property = env->GetStaticMethodID(
        system_class, "getProperty", "(Ljava/lang/String;)Ljava/lang/String;");
    if (get_property == nullptr) {
        env->ExceptionClear();
        env->DeleteLocalRef(system_class);
        return result;
    }
    jstring key = env->NewStringUTF(name);
    jobject value = env->CallStaticObjectMethod(system_class, get_property, key);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
    } else if (value != nullptr) {
        const char* chars = env->GetStringUTFChars(static_cast<jstring>(value), nullptr);
        if (chars != nullptr) {
            result = chars;
            env->ReleaseStringUTFChars(static_cast<jstring>(value), chars);
        }
        env->DeleteLocalRef(value);
    }
    env->DeleteLocalRef(key);
    env->DeleteLocalRef(system_class);
    return result;
}

JNIEnv* current_env(JavaVM* vm, bool* did_attach) {
    *did_attach = false;
    JNIEnv* env = nullptr;
    jint rc = vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
    if (rc == JNI_OK) {
        return env;
    }
    if (rc != JNI_EDETACHED) {
        SLOGE("JavaVM::GetEnv failed: %d", static_cast<int>(rc));
        return nullptr;
    }
    if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK) {
        SLOGE("AttachCurrentThread failed");
        return nullptr;
    }
    *did_attach = true;
    return env;
}

void copy_into(char* dst, size_t cap, const std::string& value) {
    if (cap == 0) {
        return;
    }
    size_t n = value.size();
    if (n >= cap) {
        n = cap - 1;
    }
    std::memcpy(dst, value.data(), n);
    dst[n] = '\0';
}

}  // namespace

JvmState& jvm() { return g_jvm; }

stratum_status jvm_locate(const char* jre_dir, std::string* out_libjre_dir,
                          std::string* out_libjvm) {
    if (jre_dir == nullptr || *jre_dir == '\0' || out_libjre_dir == nullptr ||
        out_libjvm == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    const std::string root(jre_dir);
    if (root[0] != '/') {
        SLOGE("jre_dir must be absolute: %s", jre_dir);
        return STRATUM_E_INVALID_ARG;
    }
    const std::string lib_dir = path_join(root, "lib");
    if (!is_directory(lib_dir)) {
        SLOGE("JRE layout invalid: %s/lib is missing", root.c_str());
        return STRATUM_E_IO;
    }

    static const char* kVariants[2] = {"server", "client"};

    /* Layout A: <jre>/lib/server/libjvm.so (no arch directory). */
    for (const char* variant : kVariants) {
        const std::string candidate = path_join(path_join(lib_dir, variant), "libjvm.so");
        if (is_regular(candidate)) {
            *out_libjre_dir = lib_dir;
            *out_libjvm = candidate;
            return STRATUM_OK;
        }
    }

    /* Layout B: <jre>/lib/<arch>/server/libjvm.so; <arch> is probed, never
     * hardcoded (ADR-0012). */
    DIR* dir = ::opendir(lib_dir.c_str());
    if (dir == nullptr) {
        SLOGE("cannot open %s", lib_dir.c_str());
        return STRATUM_E_IO;
    }
    std::string arch_found;
    std::string jvm_found;
    while (dirent* entry = ::readdir(dir)) {
        if (entry->d_name[0] == '.') {
            continue;
        }
        const std::string arch_dir = path_join(lib_dir, entry->d_name);
        if (!is_directory(arch_dir)) {
            continue;
        }
        for (const char* variant : kVariants) {
            const std::string candidate = path_join(path_join(arch_dir, variant), "libjvm.so");
            if (is_regular(candidate)) {
                arch_found = arch_dir;
                jvm_found = candidate;
                break;
            }
        }
        if (!jvm_found.empty()) {
            break;
        }
    }
    ::closedir(dir);

    if (jvm_found.empty()) {
        SLOGE("no libjvm.so under %s/{server,client} or %s/<arch>/{server,client}",
              lib_dir.c_str(), lib_dir.c_str());
        return STRATUM_E_IO;
    }
    *out_libjre_dir = arch_found;
    *out_libjvm = jvm_found;
    return STRATUM_OK;
}

/* Native-library mode: the JRE's shared objects live in jniLibs and are mapped
 * straight out of the APK, while lib/modules, conf/ and the jars stay in the
 * extracted assets (ADR-0012 §1). Under that layout nothing exists at
 * <jre>/lib/<arch>/server/libjvm.so, so the only way in is a bare-name dlopen
 * that the app linker namespace resolves from the APK itself. A missing result
 * here means neither layout is present, which is a real install error. */
stratum_status jvm_locate_bare(const char* jre_dir, std::string* out_libjre_dir) {
    const std::string lib_dir = path_join(jre_dir, "lib");
    void* probe = ::dlopen("libjvm.so", RTLD_NOW | RTLD_GLOBAL);
    if (probe == nullptr) {
        SLOGW("bare dlopen(\"libjvm.so\") failed: %s", ::dlerror());
        return STRATUM_E_IO;
    }
    /* Already mapped: keep it, jvm_boot reuses the handle instead of dlopening
     * a second time, which would hand HotSpot two copies of its own state. */
    jvm().jvm_lib = probe;
    jvm().libjvm_path = "libjvm.so (jniLibs)";
    *out_libjre_dir = is_directory(lib_dir) ? lib_dir : std::string();
    SLOGI("libjvm resolved from jniLibs, jre dir %s", jre_dir);
    return STRATUM_OK;
}

stratum_status jvm_boot(const stratum_jvm_config* cfg) {
    if (cfg == nullptr || cfg->size < sizeof(stratum_jvm_config)) {
        return STRATUM_E_INVALID_ARG;
    }
    JvmState& state = jvm();
    if (state.booted) {
        SLOGW("JVM already booted, ignoring");
        return STRATUM_E_ALREADY_INITIALIZED;
    }

    std::string libjre_dir;
    std::string libjvm_path;
    stratum_status status = jvm_locate(cfg->jre_dir, &libjre_dir, &libjvm_path);
    if (status == STRATUM_E_IO) {
        status = jvm_locate_bare(cfg->jre_dir, &libjre_dir);
        if (status == STRATUM_OK) {
            libjvm_path = jvm().libjvm_path;
        }
    }
    if (status != STRATUM_OK) {
        return status;
    }
    state.jre_dir = cfg->jre_dir;
    state.libjre_dir = libjre_dir;
    state.libjvm_path = libjvm_path;
    state.class_path = cfg->class_path != nullptr ? cfg->class_path : "";
    SLOGI("JRE %s, libjvm %s", state.jre_dir.c_str(), state.libjvm_path.c_str());

    const bool bare_jvm = state.jvm_lib != nullptr;
    if (!libjre_dir.empty()) {
        prepend_library_path(path_join(libjre_dir, "jli"));
        prepend_library_path(libjre_dir);
    }

    /* No libjsig. Its whole job is to chain HotSpot's signal handlers onto the
     * handlers that are already installed, and on Android the one already
     * installed belongs to ART: a fault the VM declines to handle is then handed
     * to debuggerd, which kills the process with no exception, no exit code and
     * no line in any log of ours. The reference port of this trick (PojavLauncher,
     * jre_launcher.c) loads libjli and libjvm and never loads libjsig for exactly
     * that reason. What the VM needs is not a chain but a blank table, which
     * reset_signal_handlers() installs right before the VM is created. */

    if (!libjre_dir.empty()) {
        const std::string jli_path = path_join(path_join(libjre_dir, "jli"), "libjli.so");
        const char* jli_arg = is_regular(jli_path) ? jli_path.c_str() : "libjli.so";
        if (::dlopen(jli_arg, RTLD_NOW | RTLD_GLOBAL) == nullptr) {
            SLOGW("libjli not loadable from %s: %s", jli_arg, ::dlerror());
        } else {
            SLOGD("libjli loaded");
        }
    }

    if (!bare_jvm) {
        state.jvm_lib = ::dlopen(libjvm_path.c_str(), RTLD_NOW | RTLD_GLOBAL);
        if (state.jvm_lib == nullptr) {
            SLOGE("dlopen(%s) failed: %s", libjvm_path.c_str(), ::dlerror());
            return STRATUM_E_IO;
        }
    }

    /* libjvm.so must be resident before the rest, because several of them list
     * it in DT_NEEDED. */
    if (!libjre_dir.empty()) {
        size_t loaded = 0;
        size_t total = 0;
        preload_jre_libraries(libjre_dir, &loaded, &total);
        SLOGI("preloaded %zu of %zu JRE libraries from %s", loaded, total,
              libjre_dir.c_str());
        const std::string server_dir = path_join(libjre_dir, "server");
        if (is_directory(server_dir)) {
            size_t server_loaded = 0;
            size_t server_total = 0;
            preload_jre_libraries(server_dir, &server_loaded, &server_total);
            SLOGI("preloaded %zu of %zu JVM libraries from %s", server_loaded,
                  server_total, server_dir.c_str());
        }
    }

    using CreateJavaVmFn = jint (*)(JavaVM**, void**, void*);
    auto create_vm = reinterpret_cast<CreateJavaVmFn>(
        ::dlsym(state.jvm_lib, "JNI_CreateJavaVM"));
    if (create_vm == nullptr) {
        SLOGE("libjvm.so does not export JNI_CreateJavaVM");
        return STRATUM_E_PLATFORM;
    }

    g_option_storage.clear();
    const RuntimeState& runtime = rt();
    auto add_option = [](const std::string& option) {
        g_option_storage.push_back(option);
        SLOGD("jvm option: %s", g_option_storage.back().c_str());
    };

    add_option("-Djava.home=" + state.jre_dir);
    if (!state.class_path.empty()) {
        size_t entries = 1;
        for (char c : state.class_path) {
            if (c == ':') {
                ++entries;
            }
        }
        SLOGI("class path from the host: %zu chars, %zu entries", state.class_path.size(), entries);
        add_option("-Djava.class.path=" + state.class_path);
    }
    if (!runtime.cache_dir.empty()) {
        add_option("-Djava.io.tmpdir=" + runtime.cache_dir);
    }
    if (!runtime.files_dir.empty()) {
        add_option("-Duser.home=" + runtime.files_dir);
    }
    add_option("-Dos.name=Linux");
    add_option("-Dos.version=Android-" + std::to_string(runtime.api_level));
    add_option("-Djava.awt.headless=true");
    /* jspawnhelper cannot be exec'd from an app data directory, so ProcessImpl
     * must use fork (docs/jre-bootstrap.md). */
    add_option("-Djdk.lang.Process.launchMechanism=FORK");
    add_option("-XX:-UsePerfData");
    if (cfg->max_heap_mb > 0) {
        add_option("-Xmx" + std::to_string(cfg->max_heap_mb) + "m");
    }
    if (cfg->initial_heap_mb > 0) {
        add_option("-Xms" + std::to_string(cfg->initial_heap_mb) + "m");
    }
    if (cfg->active_processors > 0) {
        add_option("-XX:ActiveProcessorCount=" + std::to_string(cfg->active_processors));
    }
    for (uint32_t i = 0; i < cfg->vm_arg_count; ++i) {
        if (cfg->vm_args != nullptr && cfg->vm_args[i] != nullptr) {
            add_option(cfg->vm_args[i]);
        }
    }

    std::vector<JavaVMOption> options(g_option_storage.size());
    for (size_t i = 0; i < g_option_storage.size(); ++i) {
        options[i].optionString = const_cast<char*>(g_option_storage[i].c_str());
        options[i].extraInfo = nullptr;
    }

    JavaVMInitArgs args{};
    /* Android's <jni.h> stops at JNI_VERSION_1_6; HotSpot accepts it and
     * still reports a 1.8-capable VM. */
    args.version = JNI_VERSION_1_6;
    args.nOptions = static_cast<jint>(options.size());
    args.options = options.empty() ? nullptr : options.data();
    /* Options we add are ours; ones the host adds are its problem, so a bad
     * option must fail loudly instead of being silently dropped. */
    args.ignoreUnrecognized = JNI_FALSE;

    JavaVM* vm = nullptr;
    JNIEnv* env = nullptr;
    reset_signal_handlers();
    SLOGI("JNI_CreateJavaVM: %zu options", options.size());
    jint rc = create_vm(&vm, reinterpret_cast<void**>(&env), &args);
    if (rc != JNI_OK || vm == nullptr) {
        SLOGE("JNI_CreateJavaVM failed: %d", static_cast<int>(rc));
        state.jvm_lib = nullptr;
        return STRATUM_E_PLATFORM;
    }
    state.vm = vm;
    state.booted = true;
    state.jni_version = JNI_VERSION_1_6;

    bool attached = false;
    if (env == nullptr) {
        env = current_env(vm, &attached);
    }
    if (env != nullptr) {
        state.java_version = read_property(env, "java.version");
        state.java_home = read_property(env, "java.home");
        if (attached) {
            vm->DetachCurrentThread();
        }
    }
    SLOGI("JVM up: java.version=%s java.home=%s", state.java_version.c_str(),
          state.java_home.c_str());
    return STRATUM_OK;
}

namespace {

/* Applies one system property before main runs, so -D-style options
 * (-Djava.library.path, -Dorg.lwjgl.*, -Duser.home) reach the JVM without
 * going through vm_args (which are fixed once the VM is created). */
stratum_status apply_property(JNIEnv* env, const char* key, const char* value) {
    jclass system_class = env->FindClass("java/lang/System");
    if (system_class == nullptr) {
        env->ExceptionClear();
        SLOGE("System class unavailable; property %s not set", key);
        return STRATUM_E_PLATFORM;
    }
    jmethodID set_property = env->GetStaticMethodID(
        system_class, "setProperty", "(Ljava/lang/String;Ljava/lang/String;)Ljava/lang/String;");
    if (set_property == nullptr) {
        env->ExceptionClear();
        env->DeleteLocalRef(system_class);
        return STRATUM_E_PLATFORM;
    }
    jstring jkey = env->NewStringUTF(key);
    jstring jvalue = env->NewStringUTF(value == nullptr ? "" : value);
    jobject previous = env->CallStaticObjectMethod(system_class, set_property, jkey, jvalue);
    bool failed = env->ExceptionCheck() != JNI_FALSE;
    if (failed) {
        env->ExceptionClear();
    }
    if (previous != nullptr) {
        env->DeleteLocalRef(previous);
    }
    if (jvalue != nullptr) {
        env->DeleteLocalRef(jvalue);
    }
    if (jkey != nullptr) {
        env->DeleteLocalRef(jkey);
    }
    env->DeleteLocalRef(system_class);
    if (failed) {
        SLOGE("System.setProperty(%s) failed", key);
        return STRATUM_E_PLATFORM;
    }
    return STRATUM_OK;
}

/* Turns a pending exception into a one-line message and clears it, so a
 * failure reaches the launcher trace instead of only the JVM's stderr. */
std::string take_exception(JNIEnv* env) {
    jthrowable thrown = env->ExceptionOccurred();
    if (thrown == nullptr) {
        return std::string("(no exception)");
    }
    env->ExceptionClear();
    std::string text("(unprintable throwable)");
    jclass throwable_class = env->FindClass("java/lang/Throwable");
    if (throwable_class != nullptr) {
        jmethodID to_string = env->GetMethodID(throwable_class, "toString", "()Ljava/lang/String;");
        if (to_string != nullptr) {
            jstring rendered = static_cast<jstring>(env->CallObjectMethod(thrown, to_string));
            if (env->ExceptionCheck()) {
                env->ExceptionClear();
            } else if (rendered != nullptr) {
                const char* chars = env->GetStringUTFChars(rendered, nullptr);
                if (chars != nullptr) {
                    text = chars;
                    env->ReleaseStringUTFChars(rendered, chars);
                }
            }
        }
    }
    return text;
}

/* Trace lines are read on a phone: a value longer than a screen width gets cut
 * with an ellipsis, and control characters are flattened so one argument can
 * never split the log line it belongs to. */
std::string brief_value(const std::string& value, size_t limit = 96) {
    std::string out;
    const size_t cap = value.size() < limit ? value.size() : limit;
    out.reserve(cap + 4);
    for (size_t i = 0; i < cap; ++i) {
        const char c = value[i];
        out.push_back((c >= 0x20 && c != 0x7f) ? c : ' ');
    }
    if (value.size() > cap) {
        out += "...";
    }
    return out;
}

/* The class path the VM really sees. The option log is truncated, so a missing
 * tail entry looks exactly like a complete one; both ends are printed here. */
void log_effective_class_path(JNIEnv* env) {
    std::string class_path = read_property(env, "java.class.path");
    size_t entries = class_path.empty() ? 0 : 1;
    for (char c : class_path) {
        if (c == ':') {
            ++entries;
        }
    }
    std::string head = class_path.substr(0, class_path.size() < 90 ? class_path.size() : 90);
    std::string tail = class_path.size() <= 150 ? class_path : class_path.substr(class_path.size() - 150);
    SLOGI("effective class path: %zu chars, %zu entries", class_path.size(), entries);
    SLOGI("class path head: %s", head.c_str());
    SLOGI("class path tail: %s", tail.c_str());
}

/* Resolves the main class through the system loader first. FindClass from a
 * native (ART-driven) thread uses whatever loader the calling frame implies, so
 * a jar that only lives on -Djava.class.path can be invisible to it. */
jclass load_main_class(JNIEnv* env, const std::string& dotted, const std::string& slashed) {
    jclass loader_class = env->FindClass("java/lang/ClassLoader");
    if (loader_class != nullptr) {
        jmethodID get_system = env->GetStaticMethodID(
            loader_class, "getSystemClassLoader", "()Ljava/lang/ClassLoader;");
        jmethodID load_class = env->GetMethodID(
            loader_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");
        jobject loader = get_system != nullptr
                             ? env->CallStaticObjectMethod(loader_class, get_system)
                             : nullptr;
        if (loader != nullptr && load_class != nullptr) {
            jstring jname = env->NewStringUTF(dotted.c_str());
            jobject loaded = env->CallObjectMethod(loader, load_class, jname);
            if (env->ExceptionCheck()) {
                SLOGW("system class loader could not load %s: %s", dotted.c_str(),
                      take_exception(env).c_str());
            } else if (loaded != nullptr) {
                SLOGI("main class %s came from the system class loader", dotted.c_str());
                return static_cast<jclass>(loaded);
            }
        }
    }
    jclass found = env->FindClass(slashed.c_str());
    if (found == nullptr) {
        SLOGE("class not found: %s (%s)", slashed.c_str(), take_exception(env).c_str());
    }
    return found;
}

/* One code path for both callers: the plain C ABI (char**) and the JNI edge
 * (jobjectArray) first normalise into std::string vectors and land here. */

}  // namespace

stratum_status run_main(JNIEnv* env, const char* main_class, const std::vector<std::string>& argv,
                        const std::vector<std::string>& prop_keys,
                        const std::vector<std::string>& prop_values, int32_t* out_exit_code) {
    if (out_exit_code != nullptr) {
        *out_exit_code = 1;
    }
    if (main_class == nullptr || *main_class == '\0') {
        return STRATUM_E_INVALID_ARG;
    }
    if (prop_keys.size() != prop_values.size()) {
        return STRATUM_E_INVALID_ARG;
    }
    for (size_t k = 0; k < prop_keys.size(); ++k) {
        stratum_status status = apply_property(env, prop_keys[k].c_str(), prop_values[k].c_str());
        if (status != STRATUM_OK) {
            return status;
        }
        SLOGI("property %s=%s", prop_keys[k].c_str(), prop_values[k].c_str());
    }

    std::string class_name(main_class);
    for (char& c : class_name) {
        if (c == '.') {
            c = '/';
        }
    }

    stratum_status result = STRATUM_OK;
    log_effective_class_path(env);
    jclass cls = load_main_class(env, std::string(main_class), class_name);
    if (cls == nullptr) {
        return STRATUM_E_PLATFORM;
    }
    /* Every step from here to the call itself gets its own line: when the process
     * dies between two of them the trace still says which JNI call was in flight
     * (a silent SIGSEGV leaves no exception for the VM to report). */
    SLOGI("main class resolved, reading the static main method");
    /* GetStaticMethodID also initialises the class, so a failing <clinit> shows up
     * here as a pending exception and must be reported, not cleared away. */
    jmethodID main_method = env->GetStaticMethodID(cls, "main", "([Ljava/lang/String;)V");
    if (env->ExceptionCheck()) {
        SLOGE("class initialisation failed while resolving main: %s", take_exception(env).c_str());
        env->DeleteLocalRef(cls);
        return STRATUM_E_PLATFORM;
    }
    if (main_method == nullptr) {
        SLOGE("%s has no static main(String[])", class_name.c_str());
        env->DeleteLocalRef(cls);
        return STRATUM_E_PLATFORM;
    }
    SLOGI("main method id resolved");

    jclass string_class = env->FindClass("java/lang/String");
    if (string_class == nullptr) {
        SLOGE("java/lang/String unavailable: %s", take_exception(env).c_str());
        env->DeleteLocalRef(cls);
        return STRATUM_E_PLATFORM;
    }
    jobjectArray jargv = env->NewObjectArray(static_cast<jsize>(argv.size()), string_class, nullptr);
    if (jargv == nullptr) {
        SLOGE("argument array of %zu entries could not be allocated: %s", argv.size(),
              take_exception(env).c_str());
        env->DeleteLocalRef(string_class);
        env->DeleteLocalRef(cls);
        return STRATUM_E_PLATFORM;
    }
    SLOGI("argument array of %zu entries allocated", argv.size());
    for (size_t a = 0; a < argv.size(); ++a) {
        SLOGD("argument %zu: %s", a, brief_value(argv[a]).c_str());
        jstring item = env->NewStringUTF(argv[a].c_str());
        if (item == nullptr) {
            SLOGE("argument %zu is not convertible to a Java string: %s", a,
                  take_exception(env).c_str());
        } else {
            env->SetObjectArrayElement(jargv, static_cast<jsize>(a), item);
            env->DeleteLocalRef(item);
        }
    }
    SLOGI("all %zu arguments converted, invoking %s", argv.size(), class_name.c_str());
    SLOGI("invoking %s.main(String[%zu])", class_name.c_str(), argv.size());
    env->CallStaticVoidMethod(cls, main_method, jargv);
    if (env->ExceptionCheck()) {
        SLOGE("main threw");
        env->ExceptionDescribe();
        env->ExceptionClear();
        result = STRATUM_E_PLATFORM;
    } else {
        SLOGI("main returned normally");
        if (out_exit_code != nullptr) {
            *out_exit_code = 0;
        }
    }
    env->DeleteLocalRef(jargv);
    env->DeleteLocalRef(string_class);
    env->DeleteLocalRef(cls);
    return result;
}

stratum_status jvm_run_main_args(const stratum_launch_desc* desc, int32_t* out_exit_code) {
    if (desc == nullptr || desc->desc_version != STRATUM_LAUNCH_DESC_VERSION ||
        desc->size < sizeof(stratum_launch_desc) || desc->flags != 0 || desc->reserved0 != 0) {
        return STRATUM_E_INVALID_ARG;
    }
    if (desc->argc > 0 && desc->argv == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    if (desc->prop_count > 0 && (desc->prop_keys == nullptr || desc->prop_values == nullptr)) {
        return STRATUM_E_INVALID_ARG;
    }
    JvmState& state = jvm();
    if (!state.booted || state.vm == nullptr) {
        return STRATUM_E_NOT_INITIALIZED;
    }
    if (desc->main_class == nullptr || *desc->main_class == '\0') {
        return STRATUM_E_INVALID_ARG;
    }

    bool attached = false;
    JNIEnv* env = current_env(static_cast<JavaVM*>(state.vm), &attached);
    if (env == nullptr) {
        return STRATUM_E_PLATFORM;
    }

    std::vector<std::string> argv;
    argv.reserve(desc->argc);
    for (uint32_t a = 0; a < desc->argc; ++a) {
        argv.emplace_back(desc->argv[a] == nullptr ? "" : desc->argv[a]);
    }
    std::vector<std::string> keys;
    std::vector<std::string> values;
    keys.reserve(desc->prop_count);
    values.reserve(desc->prop_count);
    for (uint32_t k = 0; k < desc->prop_count; ++k) {
        keys.emplace_back(desc->prop_keys[k]);
        values.emplace_back(desc->prop_values[k]);
    }

    stratum_status status = run_main(env, desc->main_class, argv, keys, values, out_exit_code);

    if (attached) {
        static_cast<JavaVM*>(state.vm)->DetachCurrentThread();
    }
    return status;
}

stratum_status jvm_run_main(const char* main_class) {
    stratum_launch_desc desc{};
    desc.size = sizeof(stratum_launch_desc);
    desc.desc_version = STRATUM_LAUNCH_DESC_VERSION;
    desc.main_class = main_class;
    desc.argv = nullptr;
    desc.argc = 0;
    desc.flags = 0;
    desc.prop_keys = nullptr;
    desc.prop_values = nullptr;
    desc.prop_count = 0;
    desc.reserved0 = 0;
    return jvm_run_main_args(&desc, nullptr);
}

stratum_status jvm_fill_info(stratum_jvm_info* out) {
    if (out == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    if (out->size < sizeof(stratum_jvm_info)) {
        return STRATUM_E_INVALID_ARG;
    }
    JvmState& state = jvm();
    if (!state.booted) {
        return STRATUM_E_NOT_INITIALIZED;
    }
    out->jni_version = state.jni_version;
    copy_into(out->java_version, sizeof(out->java_version), state.java_version);
    copy_into(out->java_home, sizeof(out->java_home), state.java_home);
    copy_into(out->libjvm_path, sizeof(out->libjvm_path), state.libjvm_path);
    return STRATUM_OK;
}

stratum_status jvm_shutdown() {
    JvmState& state = jvm();
    if (!state.booted || state.vm == nullptr) {
        return STRATUM_OK;
    }
    JavaVM* vm = static_cast<JavaVM*>(state.vm);
    jint rc = vm->DestroyJavaVM();
    if (rc != JNI_OK) {
        SLOGW("DestroyJavaVM returned %d", static_cast<int>(rc));
    }
    state.booted = false;
    state.vm = nullptr;
    /* libjvm/libjli stay mapped: unloading HotSpot after shutdown is not a
     * supported sequence and crashes in practice. */
    SLOGI("JVM destroyed");
    return STRATUM_OK;
}

namespace {

/* JNI edge helpers: normalise jobjectArray/String arguments into plain strings
 * before they reach the shared run_main path. */
bool read_string(JNIEnv* env, jstring value, std::string* out) {
    out->clear();
    if (env == nullptr || value == nullptr) {
        return true;
    }
    const char* chars = env->GetStringUTFChars(value, nullptr);
    if (chars == nullptr) {
        env->ExceptionClear();
        return false;
    }
    out->assign(chars);
    env->ReleaseStringUTFChars(value, chars);
    return true;
}

bool read_string_array(JNIEnv* env, jobjectArray array, std::vector<std::string>* out) {
    out->clear();
    if (env == nullptr || array == nullptr) {
        return true;
    }
    jsize count = env->GetArrayLength(array);
    out->reserve(static_cast<size_t>(count));
    for (jsize i = 0; i < count; ++i) {
        std::string item;
        if (!read_string(env, static_cast<jstring>(env->GetObjectArrayElement(array, i)), &item)) {
            return false;
        }
        out->push_back(item);
    }
    return true;
}

}  // namespace

}  // namespace stratum

extern "C" {

stratum_status stratum_jvm_boot_impl(const stratum_jvm_config* cfg) { return stratum::jvm_boot(cfg); }

stratum_status stratum_jvm_run_main_args_impl(const stratum_launch_desc* desc,
                                            int32_t* out_exit_code) {
    return stratum::jvm_run_main_args(desc, out_exit_code);
}

stratum_status stratum_jvm_run_main_impl(const char* main_class) {
    return stratum::jvm_run_main(main_class);
}

/* JNI edge: the Rust shell has no port of the JNIEnv function table, so array
 * arguments are marshalled here and land on the same path as the C ABI. */
stratum_status stratum_jvm_run_main_arrays(JNIEnv* env, jobject main_class, jobjectArray argv,
                                          jobjectArray prop_keys, jobjectArray prop_values,
                                          int32_t* out_exit_code) {
    if (env == nullptr || main_class == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    if (out_exit_code != nullptr) {
        *out_exit_code = 1;
    }
    std::string class_name;
    if (!stratum::read_string(env, static_cast<jstring>(main_class), &class_name)) {
        return STRATUM_E_INVALID_ARG;
    }
    std::vector<std::string> args;
    std::vector<std::string> keys;
    std::vector<std::string> values;
    if (!stratum::read_string_array(env, argv, &args) ||
        !stratum::read_string_array(env, prop_keys, &keys) ||
        !stratum::read_string_array(env, prop_values, &values)) {
        return STRATUM_E_INVALID_ARG;
    }
    if (keys.size() != values.size()) {
        return STRATUM_E_INVALID_ARG;
    }
    stratum::JvmState& state = stratum::jvm();
    if (!state.booted || state.vm == nullptr) {
        return STRATUM_E_NOT_INITIALIZED;
    }
    bool attached = false;
    JNIEnv* caller = env; /* already attached: the Rust shell runs on the JNI thread */
    if (caller == nullptr) {
        return STRATUM_E_PLATFORM;
    }
    (void)attached;
    return stratum::run_main(caller, class_name.c_str(), args, keys, values, out_exit_code);
}

stratum_status stratum_jvm_get_info_impl(stratum_jvm_info* out_info) {
    return stratum::jvm_fill_info(out_info);
}

stratum_status stratum_jvm_shutdown_impl(void) { return stratum::jvm_shutdown(); }

}  // extern "C"
