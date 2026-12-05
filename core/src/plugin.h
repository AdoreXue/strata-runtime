#pragma once

#include <strata/plugin.h>
#include <strata/strata.h>

#include <string>

namespace stratum {

struct PresentTarget;

struct Plugin {
    std::string path;
    std::string id;
    void* library = nullptr;
    const stratum_plugin_desc* desc = nullptr;
    const stratum_plugin_api_v1* api = nullptr;
    stratum_host_api_v1 host{};
    PresentTarget* attached_to = nullptr;
    uint64_t handle = STRATUM_HANDLE_NULL;
};

/* Loads, audits and negotiates a plugin. Returns a heap object the caller owns
 * (destroy through plugin_destroy). On rejection the reason is logged with the
 * violated contract, never a bare "failed". */
stratum_status plugin_load(const char* path, Plugin** out_plugin);
void plugin_destroy(Plugin* plugin);

/* Binds the plugin to a present target and calls plugin->init/resize. */
stratum_status plugin_start(Plugin* plugin, PresentTarget* target);
void plugin_stop(Plugin* plugin);

/* Used by runtime shutdown: unloads everything still loaded. */
void plugin_unload_all();

}  // namespace stratum
