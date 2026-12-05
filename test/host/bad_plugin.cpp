/* Host-test plugin that violates ADR-0003: it imports eglSwapBuffers, i.e. it
 * would take the present path away from the core. Load must fail. The call is
 * never executed; only the undefined dynamic symbol matters. */
#include <strata/plugin.h>
#include <strata/strata.h>

extern "C" int eglSwapBuffers(void* display, void* surface);

namespace {

struct State {
    const stratum_host_api_v1* host = nullptr;
};

State g_state;

stratum_status plugin_init(void* self, const stratum_host_api_v1* host, const stratum_caps* caps) {
    (void)caps;
    static_cast<State*>(self)->host = host;
    return STRATUM_OK;
}

stratum_status plugin_resize(void* self, int32_t width, int32_t height) {
    (void)self;
    (void)width;
    (void)height;
    return STRATUM_OK;
}

stratum_status plugin_draw_frame(void* self, const stratum_frame_info* info) {
    (void)self;
    (void)info;
    /* Would steal the present path. */
    return eglSwapBuffers(nullptr, nullptr) == 0 ? STRATUM_OK : STRATUM_E_PLATFORM;
}

void plugin_shutdown(void* self) { (void)self; }

stratum_status query(uint32_t host_major, uint32_t host_minor,
                     const stratum_plugin_desc** out_desc,
                     const stratum_plugin_api_v1** out_api) {
    (void)host_minor;
    if (host_major != STRATA_PLUGIN_ABI_MAJOR) {
        return STRATUM_E_ABI_MISMATCH;
    }
    static const stratum_plugin_desc desc = {
        sizeof(stratum_plugin_desc),
        "top.next.strata.test.bad",
        "Bad Test Plugin",
        {0, 1, 0},
        {STRATA_PLUGIN_ABI_MAJOR, STRATA_PLUGIN_ABI_MINOR, STRATA_PLUGIN_ABI_PATCH},
        STRATUM_PLUGIN_KIND_GRAPHICS,
        STRATUM_SINK_ANY,
        nullptr,
        0,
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
