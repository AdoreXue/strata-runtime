#include "internal.h"

#include <cstdlib>
#include <cstring>

#include <dlfcn.h>

#include "frame_loop.h"
#include "plugin.h"

/* The C ABI definitions below sit at namespace scope (extern "C" cannot live
 * inside a named namespace), so the internals they use are imported here. */
using namespace stratum;

namespace stratum {
namespace {

RuntimeState g_state;

std::string copy_string(const char* value) {
    if (value == nullptr) {
        return std::string();
    }
    return std::string(value);
}

}  // namespace

RuntimeState& rt() { return g_state; }

HandleTable& handles() {
    static HandleTable table;
    return table;
}

uint64_t HandleTable::alloc(void* ptr, uint32_t type) {
    std::lock_guard<std::mutex> lock(mu_);
    uint32_t index = 0;
    if (!free_.empty()) {
        index = free_.back();
        free_.pop_back();
    } else {
        slots_.push_back(Slot{});
        index = static_cast<uint32_t>(slots_.size() - 1);
    }
    Slot& slot = slots_[index];
    if (slot.gen == 0) {
        slot.gen = 1;
    }
    slot.used = true;
    slot.ptr = ptr;
    slot.type = type;
    return (static_cast<uint64_t>(slot.gen) << 32) | (static_cast<uint64_t>(index) + 1ULL);
}

void* HandleTable::get(uint64_t handle, uint32_t type) {
    std::lock_guard<std::mutex> lock(mu_);
    if (handle == STRATUM_HANDLE_NULL) {
        return nullptr;
    }
    uint32_t gen = static_cast<uint32_t>(handle >> 32);
    uint32_t index = static_cast<uint32_t>(handle & 0xFFFFFFFFULL);
    if (index == 0 || index > slots_.size()) {
        return nullptr;
    }
    Slot& slot = slots_[index - 1];
    if (!slot.used || slot.gen != gen || slot.type != type) {
        return nullptr;
    }
    return slot.ptr;
}

void HandleTable::release(uint64_t handle) {
    std::lock_guard<std::mutex> lock(mu_);
    if (handle == STRATUM_HANDLE_NULL) {
        return;
    }
    uint32_t gen = static_cast<uint32_t>(handle >> 32);
    uint32_t index = static_cast<uint32_t>(handle & 0xFFFFFFFFULL);
    if (index == 0 || index > slots_.size()) {
        return;
    }
    Slot& slot = slots_[index - 1];
    if (!slot.used || slot.gen != gen) {
        return;
    }
    slot.used = false;
    slot.ptr = nullptr;
    slot.type = 0;
    slot.gen += 1;
    if (slot.gen == 0) {
        slot.gen = 1;
    }
    free_.push_back(index - 1);
}

size_t HandleTable::live_count() {
    std::lock_guard<std::mutex> lock(mu_);
    size_t count = 0;
    for (const Slot& slot : slots_) {
        if (slot.used) {
            ++count;
        }
    }
    return count;
}

namespace {

bool probe_adpf() {
    void* library = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
    if (library == nullptr) {
        return false;
    }
    bool ok = dlsym(library, "APerformanceHint_getManager") != nullptr &&
              dlsym(library, "APerformanceHint_createSession") != nullptr &&
              dlsym(library, "APerformanceHint_reportActualWorkDuration") != nullptr;
    dlclose(library);
    return ok;
}

}  // namespace

}  // namespace stratum

/* The public C ABI. These definitions need C language linkage so the Rust shell
 * (rust/strata/src/ffi.rs) and any host linking libstrata.so resolve unmangled
 * names; declaring them inside namespace stratum would mangle them. */
extern "C" {

const char* stratum_status_name(stratum_status status) {
    switch (status) {
        case STRATUM_OK:
            return "OK";
        case STRATUM_E_INVALID_ARG:
            return "E_INVALID_ARG";
        case STRATUM_E_NOT_INITIALIZED:
            return "E_NOT_INITIALIZED";
        case STRATUM_E_ALREADY_INITIALIZED:
            return "E_ALREADY_INITIALIZED";
        case STRATUM_E_UNSUPPORTED:
            return "E_UNSUPPORTED";
        case STRATUM_E_IO:
            return "E_IO";
        case STRATUM_E_OUT_OF_MEMORY:
            return "E_OUT_OF_MEMORY";
        case STRATUM_E_ABI_MISMATCH:
            return "E_ABI_MISMATCH";
        case STRATUM_E_STALE_HANDLE:
            return "E_STALE_HANDLE";
        case STRATUM_E_PLATFORM:
            return "E_PLATFORM";
        case STRATUM_E_PLUGIN_REJECTED:
            return "E_PLUGIN_REJECTED";
        case STRATUM_E_TIMEOUT:
            return "E_TIMEOUT";
        case STRATUM_E_INVALID_HANDLE:
            return "E_INVALID_HANDLE";
        default:
            return "E_UNKNOWN";
    }
}

const char* stratum_runtime_abi_string_impl(void) { return STRATA_ABI_STRING; }

}  // extern "C"

namespace stratum {

namespace {

/* Thread-local on purpose: the frame loop compares its own thread's count before
 * and after a frame, so a host thread calling into JNI cannot mask a violation
 * that happened on the loop thread. */
thread_local uint64_t t_jni_calls = 0;

}  // namespace

void note_jni_call() { ++t_jni_calls; }

uint64_t jni_call_count() { return t_jni_calls; }

}  // namespace stratum

extern "C" {

stratum_status stratum_runtime_init_impl(const stratum_runtime_config* cfg) {
    if (cfg == nullptr || cfg->size < sizeof(stratum_runtime_config)) {
        return STRATUM_E_INVALID_ARG;
    }
    RuntimeState& state = rt();
    if (state.initialized) {
        SLOGW("runtime already initialized, ignoring");
        return STRATUM_E_ALREADY_INITIALIZED;
    }

    state.lib_dir = copy_string(cfg->native_library_dir);
    state.files_dir = copy_string(cfg->files_dir);
    state.cache_dir = copy_string(cfg->cache_dir);
    state.api_level = cfg->api_level;
    state.sink = cfg->log_sink;
    state.adpf_available = probe_adpf();

    state.caps.size = sizeof(stratum_caps);
    state.caps.api_level = state.api_level;
    state.caps.has_adpf = state.adpf_available ? 1 : 0;
    state.caps.gl_es_major = 0;
    state.caps.gl_es_minor = 0;
    state.caps.renderer[0] = '\0';
    state.caps.vendor[0] = '\0';
    state.caps.gl_version[0] = '\0';
    state.caps_valid = false;
    /* No sink exists until a presenter is created; capability routing reports
     * "not EGL, not VK" until then (ADR-0006). */
    state.sink_kind = STRATUM_SINK_ANY;

    state.initialized = true;

    SLOGI("Strata runtime %s init: api=%d libdir=%s adpf=%s", stratum_runtime_abi_string_impl(),
          state.api_level, state.lib_dir.c_str(), state.adpf_available ? "yes" : "no");
    return STRATUM_OK;
}

void stratum_runtime_shutdown_impl(void) {
    RuntimeState& state = rt();
    if (!state.initialized) {
        return;
    }
    /* Order matters: the loop must be gone before plugins unload, or a plugin
     * would be calling into a library that is about to be dlclose'd. */
    frame_loop().stop();
    plugin_unload_all();
    SLOGI("Strata runtime shutdown, live handles=%zu", handles().live_count());
    state.initialized = false;
    state.caps_valid = false;
    state.sink_kind = STRATUM_SINK_ANY;
}

stratum_status stratum_runtime_caps_impl(stratum_caps* out_caps) {
    if (out_caps == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    RuntimeState& state = rt();
    if (!state.initialized) {
        return STRATUM_E_NOT_INITIALIZED;
    }
    if (out_caps->size < sizeof(stratum_caps)) {
        return STRATUM_E_INVALID_ARG;
    }
    *out_caps = state.caps;
    return STRATUM_OK;
}

}  // extern "C"
