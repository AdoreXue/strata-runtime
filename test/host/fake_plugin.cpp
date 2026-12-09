/* Host-test plugin: no GL at all, just proves the plugin ABI round trip.
 * Mirrors what a real graphics plugin does on the frame path: draw, then ask
 * the core to present. */
#include <cstdio>
#include <cstring>

#include <strata/plugin.h>
#include <strata/strata.h>

namespace {

struct State {
    const stratum_host_api_v1* host = nullptr;
    uint64_t frames = 0;
    uint32_t last_frame_id = 0;
};

State g_state;

stratum_status plugin_init(void* self, const stratum_host_api_v1* host, const stratum_caps* caps) {
    (void)caps;
    if (self == nullptr || host == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    static_cast<State*>(self)->host = host;
    return STRATUM_OK;
}

stratum_status plugin_resize(void* self, int32_t width, int32_t height) {
    (void)self;
    return (width > 0 && height > 0) ? STRATUM_OK : STRATUM_E_INVALID_ARG;
}

stratum_status plugin_draw_frame(void* self, const stratum_frame_info* info) {
    auto* state = static_cast<State*>(self);
    if (state == nullptr || info == nullptr || state->host == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    ++state->frames;
    state->last_frame_id = static_cast<uint32_t>(info->frame_id);
    return state->host->present_request(state->host->host, info->frame_id, 0);
}

void plugin_shutdown(void* self) {
    auto* state = static_cast<State*>(self);
    if (state != nullptr && state->host != nullptr && state->host->log != nullptr) {
        char message[96] = {};
        std::snprintf(message, sizeof(message), "fake plugin drew %llu frames",
                      static_cast<unsigned long long>(state->frames));
        state->host->log(state->host->host, STRATUM_LOG_INFO, message);
    }
}

const char* const kRequired[] = {"present.egl"};

stratum_status query(uint32_t host_major, uint32_t host_minor,
                     const stratum_plugin_desc** out_desc,
                     const stratum_plugin_api_v1** out_api) {
    (void)host_minor;
    if (host_major != STRATA_PLUGIN_ABI_MAJOR) {
        return STRATUM_E_ABI_MISMATCH;
    }
    static const stratum_plugin_desc desc = {
        sizeof(stratum_plugin_desc),
        "com.strata.core.test.fake",
        "Fake Test Plugin",
        {0, 1, 0},
        {STRATA_PLUGIN_ABI_MAJOR, STRATA_PLUGIN_ABI_MINOR, STRATA_PLUGIN_ABI_PATCH},
        STRATUM_PLUGIN_KIND_GRAPHICS,
        STRATUM_SINK_ANY,
        kRequired,
        1,
        nullptr,
        0,
    };
    static const stratum_plugin_api_v1 api = {
        sizeof(stratum_plugin_api_v1),
        &g_state,
        &plugin_init,
        &plugin_resize,
        &plugin_draw_frame,
        &plugin_shutdown,
    };
    *out_desc = &desc;
    *out_api = &api;
    return STRATUM_OK;
}

}  // namespace

extern "C" __attribute__((visibility("default"))) stratum_status stratum_plugin_query(
    uint32_t host_major, uint32_t host_minor, const stratum_plugin_desc** out_desc,
    const stratum_plugin_api_v1** out_api) {
    return query(host_major, host_minor, out_desc, out_api);
}
