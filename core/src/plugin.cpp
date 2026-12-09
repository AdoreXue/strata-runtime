#include "plugin.h"

#include <dlfcn.h>

#include <cstdio>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <vector>

#include "capabilities.h"
#include "elf_scan.h"
#include "host_api.h"
#include "internal.h"
#include "host_impl.h"
#include "present_target.h"

namespace stratum {
namespace {

std::mutex g_plugins_mu;
std::vector<Plugin*> g_plugins;

/* Symbols a plugin must not import (ADR-0003, ADR-0013).
 *
 * These are banned unconditionally, not per sink. A plugin that declares
 * STRATUM_SINK_ANY is saying "I work with whatever sink is live", which makes
 * the ban stricter rather than looser: it must never swap, create a surface or
 * take the window, because in either sink mode those are the core's. Gating the
 * EGL list on sink == EGL would let a plugin declaring ANY slip past with
 * eglSwapBuffers imported. */
const char* const kForbiddenSymbols[] = {
    /* Window ownership. */
    "ANativeWindow_fromSurface",
    "ANativeWindow_acquire",
    "ANativeWindow_release",
    "ANativeWindow_setBuffersGeometry",
    /* Core lifecycle. */
    "stratum_runtime_shutdown",
    "stratum_presenter_create",
    "stratum_presenter_present",
    "stratum_presenter_destroy",
    /* EGL present path and surface ownership. */
    "eglSwapBuffers",
    "eglSwapBuffersWithDamageKHR",
    "eglCreateWindowSurface",
    "eglDestroySurface",
    "eglCreatePlatformWindowSurface",
    "eglCreatePlatformWindowSurfaceEXT",
    /* Vulkan present path and surface ownership (path B). */
    "vkQueuePresentKHR",
    "vkAcquireNextImageKHR",
    "vkCreateAndroidSurfaceKHR",
    "vkDestroySurfaceKHR",
};

const char* sink_name(uint32_t sink) {
    switch (sink) {
        case STRATUM_SINK_EGL:
            return "egl";
        case STRATUM_SINK_VK:
            return "vk";
        default:
            return "any";
    }
}

bool in_list(const char* name, const char* const* list, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (std::strcmp(name, list[i]) == 0) {
            return true;
        }
    }
    return false;
}

/* Owns its strings: the symbol list that produced them is a local vector. */
struct AuditHit {
    std::string symbol;
    const char* contract = nullptr;
    const char* suggestion = nullptr;
};

bool audit_symbols(void* query_symbol, AuditHit* hit) {
    std::vector<std::string> imported;
    std::string reason;
    if (!imported_symbols(query_symbol, &imported, &reason)) {
        SLOGW("symbol audit: cannot read the plugin dynamic section (%s); skipping audit",
              reason.empty() ? "unknown reason" : reason.c_str());
        return true; /* cannot read => cannot judge; ADR-0013 documents the limit */
    }
    SLOGI("symbol audit: %zu imported symbol(s) checked", imported.size());

    for (const std::string& name : imported) {
        if (!in_list(name.c_str(), kForbiddenSymbols,
                     sizeof(kForbiddenSymbols) / sizeof(kForbiddenSymbols[0]))) {
            continue;
        }
        hit->symbol = name;
        hit->contract = "ADR-0003 present/window ownership";
        if (std::strncmp(name.c_str(), "egl", 3) == 0 ||
            std::strncmp(name.c_str(), "vk", 2) == 0) {
            hit->suggestion = "host->present_request";
        } else if (std::strncmp(name.c_str(), "ANativeWindow", 13) == 0) {
            hit->suggestion = "the core's window ownership";
        } else {
            hit->suggestion = "the host function table";
        }
        return false;
    }
    return true;
}

}  // namespace

stratum_status plugin_load(const char* path, Plugin** out_plugin) {
    if (path == nullptr || out_plugin == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    *out_plugin = nullptr;
    if (!rt().initialized) {
        return STRATUM_E_NOT_INITIALIZED;
    }
    if (path[0] != '/') {
        SLOGE("plugin rejected: path must be absolute ('%s'); data-dir loading is forbidden "
              "(ADR-0013)",
              path);
        return STRATUM_E_INVALID_ARG;
    }
    const size_t len = std::strlen(path);
    if (len < 4 || std::strcmp(path + len - 3, ".so") != 0) {
        SLOGE("plugin rejected: '%s' is not a .so", path);
        return STRATUM_E_INVALID_ARG;
    }

    /* Two layouts, one rule (ADR-0012 §1, ADR-0013): with extractNativeLibs=false
     * the app's libraries are mapped straight out of the APK and never appear in
     * nativeLibraryDir, so the absolute path handed to us does not exist on disk.
     * Try it first (extracted layout), then fall back to the bare soname, which
     * the app linker namespace resolves from the APK itself. */
    /* Breadcrumb trail: each step logs before it runs, so a native crash inside a
     * plugin still leaves the last reached step in the mirrored log file. */
    SLOGI("plugin_load: start path=%s", path);
    void* library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    bool loaded_by_bare_name = false;
    if (library == nullptr) {
        const char* error = dlerror();
        SLOGW("dlopen('%s') failed: %s; retrying by bare soname", path,
              error != nullptr ? error : "?");
        const char* slash = std::strrchr(path, '/');
        const char* base = slash != nullptr ? slash + 1 : path;
        library = dlopen(base, RTLD_NOW | RTLD_LOCAL);
        loaded_by_bare_name = library != nullptr;
        if (library != nullptr) {
            SLOGI("plugin dlopen fell back to bare soname '%s' (jniLibs layout)", base);
        }
    }
    if (library == nullptr) {
        const char* error = dlerror();
        SLOGE("plugin rejected: dlopen('%s') failed: %s", path, error != nullptr ? error : "?");
        return STRATUM_E_IO;
    }
    (void)loaded_by_bare_name;
    SLOGI("plugin_load: dlopen ok (%s)", loaded_by_bare_name ? "bare soname" : "absolute path");

    auto* query = reinterpret_cast<stratum_plugin_query_fn>(
        dlsym(library, STRATA_PLUGIN_QUERY_SYMBOL));
    if (query == nullptr) {
        SLOGE("plugin rejected: '%s' does not export %s (ADR-0004)", path,
              STRATA_PLUGIN_QUERY_SYMBOL);
        dlclose(library);
        return STRATUM_E_PLUGIN_REJECTED;
    }

    const stratum_plugin_desc* desc = nullptr;
    const stratum_plugin_api_v1* api = nullptr;
    stratum_status status =
        query(STRATA_PLUGIN_ABI_MAJOR, STRATA_PLUGIN_ABI_MINOR, &desc, &api);
    if (status != STRATUM_OK) {
        SLOGE("plugin rejected: %s returned %s", STRATA_PLUGIN_QUERY_SYMBOL,
              stratum_status_name(status));
        dlclose(library);
        return status;
    }
    if (desc == nullptr || api == nullptr || desc->size < sizeof(stratum_plugin_desc) ||
        api->size < sizeof(stratum_plugin_api_v1)) {
        SLOGE("plugin rejected: descriptor/table smaller than ABI v1 (size negotiation failed)");
        dlclose(library);
        return STRATUM_E_ABI_MISMATCH;
    }
    if (api->init == nullptr || api->draw_frame == nullptr || api->shutdown == nullptr) {
        SLOGE("plugin rejected: required function table entries are null");
        dlclose(library);
        return STRATUM_E_PLUGIN_REJECTED;
    }
    if (desc->id == nullptr || desc->id[0] == '\0') {
        SLOGE("plugin rejected: descriptor has no id");
        dlclose(library);
        return STRATUM_E_PLUGIN_REJECTED;
    }
    SLOGI("plugin_load: %s ok, id=%s abi=%u.%u.%u", STRATA_PLUGIN_QUERY_SYMBOL, desc->id,
          desc->abi[0], desc->abi[1], desc->abi[2]);
    if (desc->abi[0] != STRATA_PLUGIN_ABI_MAJOR || desc->abi[1] > STRATA_PLUGIN_ABI_MINOR) {
        SLOGE("plugin rejected: '%s' built for ABI %u.%u, core is %u.%u (ADR-0004)", desc->id,
              desc->abi[0], desc->abi[1], (unsigned)STRATA_PLUGIN_ABI_MAJOR,
              (unsigned)STRATA_PLUGIN_ABI_MINOR);
        dlclose(library);
        return STRATUM_E_ABI_MISMATCH;
    }
    if (desc->sink != STRATUM_SINK_ANY &&
        desc->sink != static_cast<uint32_t>(rt().sink_kind)) {
        SLOGE("plugin rejected: '%s' targets sink '%s' but the live sink is '%s' (ADR-0003)",
              desc->id, sink_name(desc->sink), sink_name(rt().sink_kind));
        dlclose(library);
        return STRATUM_E_PLUGIN_REJECTED;
    }

    /* Required capabilities are a hard promise: missing one means the plugin
     * would misbehave, so it is rejected instead of silently degrading. */
    for (uint32_t i = 0; i < desc->caps_required_count; ++i) {
        const char* name = desc->caps_required[i];
        const int32_t supported = capability_supported(name);
        if (supported != 1) {
            SLOGE("plugin rejected: '%s' requires capability '%s' which is not available "
                  "(state=%d, ADR-0006)",
                  desc->id, name != nullptr ? name : "?", supported);
            dlclose(library);
            return STRATUM_E_PLUGIN_REJECTED;
        }
    }

    SLOGI("plugin_load: sink and capabilities ok, auditing imports");
    AuditHit hit;
    if (!audit_symbols(reinterpret_cast<void*>(query), &hit)) {
        SLOGE("plugin rejected: '%s' imports %s, which violates %s; use %s instead", desc->id,
              hit.symbol.empty() ? "?" : hit.symbol.c_str(), hit.contract, hit.suggestion);
        dlclose(library);
        return STRATUM_E_PLUGIN_REJECTED;
    }

    Plugin* plugin = new (std::nothrow) Plugin();
    if (plugin == nullptr) {
        dlclose(library);
        return STRATUM_E_OUT_OF_MEMORY;
    }
    plugin->path = path;
    plugin->id = desc->id;
    plugin->library = library;
    plugin->desc = desc;
    plugin->api = api;
    plugin->host.size = sizeof(stratum_host_api_v1);
    plugin->host.host = nullptr;
    plugin->host.present_request = &host_present_request;
    plugin->host.get_caps = &host_get_caps;
    plugin->host.has_capability = &host_has_capability;
    plugin->host.log = &host_log;

    {
        std::lock_guard<std::mutex> lock(g_plugins_mu);
        g_plugins.push_back(plugin);
    }

    SLOGI("plugin loaded: %s v%u.%u.%u abi=%u.%u.%u sink=%s path=%s", desc->id, desc->version[0],
          desc->version[1], desc->version[2], desc->abi[0], desc->abi[1], desc->abi[2],
          sink_name(desc->sink), path);
    *out_plugin = plugin;
    return STRATUM_OK;
}

stratum_status plugin_start(Plugin* plugin, PresentTarget* target) {
    if (plugin == nullptr || target == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    plugin->host.host = target;
    stratum_caps caps{};
    caps.size = sizeof(caps);
    stratum_status status = stratum_runtime_caps_impl(&caps);
    if (status != STRATUM_OK) {
        SLOGW("plugin_start: caps snapshot unavailable (%s), passing live EGL state",
              stratum_status_name(status));
        caps = rt().caps;
        caps.size = sizeof(caps);
    }
    SLOGI("plugin_start: calling init for '%s'", plugin->id.c_str());
    status = plugin->api->init(plugin->api->self, &plugin->host, &caps);
    if (status != STRATUM_OK) {
        SLOGE("plugin '%s' init failed: %s", plugin->id.c_str(), stratum_status_name(status));
        plugin->host.host = nullptr;
        return status;
    }
    SLOGI("plugin_start: init ok, calling resize(%dx%d)", target->width, target->height);
    if (plugin->api->resize != nullptr) {
        status = plugin->api->resize(plugin->api->self, target->width, target->height);
        if (status != STRATUM_OK) {
            SLOGW("plugin '%s' resize(%dx%d) failed: %s", plugin->id.c_str(), target->width,
                  target->height, stratum_status_name(status));
        }
    }
    plugin->attached_to = target;
    SLOGI("plugin attached: %s -> presenter at %dx%d", plugin->id.c_str(), target->width,
          target->height);
    return STRATUM_OK;
}

void plugin_stop(Plugin* plugin) {
    if (plugin == nullptr || plugin->attached_to == nullptr) {
        return;
    }
    if (plugin->api != nullptr && plugin->api->shutdown != nullptr) {
        plugin->api->shutdown(plugin->api->self);
    }
    plugin->attached_to = nullptr;
    plugin->host.host = nullptr;
    SLOGI("plugin detached: %s", plugin->id.c_str());
}

void plugin_destroy(Plugin* plugin) {
    if (plugin == nullptr) {
        return;
    }
    plugin_stop(plugin);
    {
        std::lock_guard<std::mutex> lock(g_plugins_mu);
        for (auto it = g_plugins.begin(); it != g_plugins.end(); ++it) {
            if (*it == plugin) {
                g_plugins.erase(it);
                break;
            }
        }
    }
    if (plugin->library != nullptr) {
        if (dlclose(plugin->library) != 0) {
            SLOGW("dlclose failed for plugin '%s'", plugin->id.c_str());
        }
    }
    SLOGI("plugin unloaded: %s", plugin->id.c_str());
    delete plugin;
}

void plugin_unload_all() {
    std::vector<Plugin*> snapshot;
    {
        std::lock_guard<std::mutex> lock(g_plugins_mu);
        snapshot = g_plugins;
    }
    for (Plugin* plugin : snapshot) {
        plugin_destroy(plugin);
    }
}

}  // namespace stratum
