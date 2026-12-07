#include <strata/strata.h>

#include <cstdio>
#include <cstring>
#include <new>

#include "frame_loop.h"
#include "internal.h"
#include "plugin.h"
#include "present_target.h"
#include "sink_egl.h"
#include "stats.h"

using namespace stratum;

namespace {

PresentTarget* target_for(stratum_handle handle) {
    return static_cast<PresentTarget*>(handles().get(handle, STRATA_HANDLE_TYPE_PRESENTER));
}

Plugin* plugin_for(stratum_handle handle) {
    return static_cast<Plugin*>(handles().get(handle, STRATA_HANDLE_TYPE_PLUGIN));
}

/* Detaches whatever plugin currently draws into this target. */
void detach_plugin_from(PresentTarget* target) {
    if (target == nullptr || target->plugin == STRATUM_HANDLE_NULL) {
        return;
    }
    Plugin* plugin = plugin_for(target->plugin);
    if (plugin != nullptr) {
        plugin_stop(plugin);
    }
    target->plugin = STRATUM_HANDLE_NULL;
}

}  // namespace

extern "C" {

stratum_status stratum_presenter_create(void* native_window, stratum_handle* out_presenter) {
    if (out_presenter == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    *out_presenter = STRATUM_HANDLE_NULL;
    if (!rt().initialized) {
        return STRATUM_E_NOT_INITIALIZED;
    }

    auto* target = new (std::nothrow) PresentTarget();
    if (target == nullptr) {
        return STRATUM_E_OUT_OF_MEMORY;
    }
    /* egl_sink_create takes ownership of the ANativeWindow reference. */
    const stratum_status status = egl_sink_create(native_window, &target->sink);
    if (status != STRATUM_OK) {
        delete target;
        return status;
    }
    rt().sink_kind = static_cast<int32_t>(target->sink.kind);

    stratum_caps caps = rt().caps;
    caps.size = sizeof(caps);
    egl_sink_fill_caps(&target->sink, &caps);
    rt().caps = caps;
    rt().caps_valid = true;
    SLOGI("caps: GLES %d.%d renderer=%s vendor=%s", caps.gl_es_major, caps.gl_es_minor,
          caps.renderer, caps.vendor);

    const stratum_handle handle = handles().alloc(target, STRATA_HANDLE_TYPE_PRESENTER);
    if (handle == STRATUM_HANDLE_NULL) {
        present_target_destroy(target);
        return STRATUM_E_OUT_OF_MEMORY;
    }
    *out_presenter = handle;
    rt().current_presenter = handle;
    return STRATUM_OK;
}

stratum_status stratum_presenter_resize_impl(stratum_handle presenter, int32_t width, int32_t height) {
    PresentTarget* target = target_for(presenter);
    if (target == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    if (width <= 0 || height <= 0) {
        return STRATUM_E_INVALID_ARG;
    }
    if (target->sink.resize != nullptr) {
        const stratum_status status = target->sink.resize(target->sink.self, width, height);
        if (status != STRATUM_OK) {
            return status;
        }
    }
    target->width = width;
    target->height = height;

    Plugin* plugin = plugin_for(target->plugin);
    if (plugin != nullptr && plugin->api != nullptr && plugin->api->resize != nullptr) {
        const stratum_status status = plugin->api->resize(plugin->api->self, width, height);
        if (status != STRATUM_OK) {
            /* A plugin that cannot handle the new extent degrades, it does not
             * take the surface down (ADR-0006). */
            SLOGW("plugin '%s' resize(%dx%d) failed: %s", plugin->id.c_str(), width, height,
                  stratum_status_name(status));
        }
    }
    return STRATUM_OK;
}

stratum_status stratum_presenter_set_clear_color(stratum_handle presenter, float r, float g,
                                                 float b, float a) {
    PresentTarget* target = target_for(presenter);
    if (target == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    target->clear[0] = r;
    target->clear[1] = g;
    target->clear[2] = b;
    target->clear[3] = a;
    return STRATUM_OK;
}

stratum_status stratum_presenter_present_impl(stratum_handle presenter) {
    PresentTarget* target = target_for(presenter);
    if (target == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    frame_stats().note_present_request();
    const stratum_status status = present_target_present(target, 0);
    if (status == STRATUM_OK) {
        /* Host-driven loops have no frame loop to advance the id, but plugins
         * still key their present_request on it (ADR-0004). */
        ++target->frame_id;
    }
    return status;
}

stratum_status stratum_presenter_begin_frame_impl(stratum_handle presenter) {
    PresentTarget* target = target_for(presenter);
    if (target == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    if (target->sink.acquire == nullptr) {
        return STRATUM_E_UNSUPPORTED;
    }
    return target->sink.acquire(target->sink.self, target->frame_id);
}

stratum_status stratum_presenter_get_size_impl(stratum_handle presenter, int32_t* out_width,
                                          int32_t* out_height) {
    PresentTarget* target = target_for(presenter);
    if (target == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    if (out_width == nullptr || out_height == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    *out_width = target->width;
    *out_height = target->height;
    return STRATUM_OK;
}

stratum_status stratum_presenter_refresh_hz_impl(stratum_handle presenter, float* out_hz) {
    PresentTarget* target = target_for(presenter);
    if (target == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    if (out_hz == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    if (target->sink.query_refresh_hz != nullptr &&
        target->sink.query_refresh_hz(target->sink.self, out_hz) == STRATUM_OK) {
        target->refresh_hz = *out_hz;
        return STRATUM_OK;
    }
    *out_hz = target->refresh_hz;
    return STRATUM_OK;
}

stratum_status stratum_runtime_current_presenter_impl(stratum_handle* out_presenter) {
    if (out_presenter == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    *out_presenter = STRATUM_HANDLE_NULL;
    if (rt().current_presenter == STRATUM_HANDLE_NULL) {
        return STRATUM_E_NOT_INITIALIZED;
    }
    if (target_for(rt().current_presenter) == nullptr) {
        /* Destroyed behind our back; forget it instead of handing out a corpse. */
        rt().current_presenter = STRATUM_HANDLE_NULL;
        return STRATUM_E_NOT_INITIALIZED;
    }
    *out_presenter = rt().current_presenter;
    return STRATUM_OK;
}

stratum_status stratum_presenter_destroy(stratum_handle presenter) {
    PresentTarget* target = target_for(presenter);
    if (target == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    if (rt().current_presenter == presenter) {
        rt().current_presenter = STRATUM_HANDLE_NULL;
    }
    /* Detach before releasing the handle: the frame loop checks handle validity
     * every iteration and exits on its own (ADR-0003, A3). */
    detach_plugin_from(target);
    handles().release(presenter);
    present_target_destroy(target);
    return STRATUM_OK;
}

stratum_status stratum_frame_loop_start_impl(stratum_handle presenter, int32_t target_fps) {
    if (target_for(presenter) == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    return frame_loop().start(presenter, target_fps);
}

stratum_status stratum_frame_loop_stop_impl(void) {
    frame_loop().stop();
    return STRATUM_OK;
}

stratum_status stratum_frame_loop_stats_impl(stratum_frame_stats* out_stats) {
    if (out_stats == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    if (out_stats->size != 0 && out_stats->size < sizeof(stratum_frame_stats)) {
        return STRATUM_E_INVALID_ARG;
    }
    frame_stats().snapshot(out_stats);
    return STRATUM_OK;
}

stratum_status stratum_plugin_load(const char* library_path, stratum_handle* out_plugin) {
    if (out_plugin == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    *out_plugin = STRATUM_HANDLE_NULL;
    Plugin* plugin = nullptr;
    const stratum_status status = plugin_load(library_path, &plugin);
    if (status != STRATUM_OK) {
        return status;
    }
    const stratum_handle handle = handles().alloc(plugin, STRATA_HANDLE_TYPE_PLUGIN);
    if (handle == STRATUM_HANDLE_NULL) {
        plugin_destroy(plugin);
        return STRATUM_E_OUT_OF_MEMORY;
    }
    plugin->handle = handle;
    *out_plugin = handle;
    return STRATUM_OK;
}

stratum_status stratum_plugin_attach(stratum_handle presenter, stratum_handle plugin_handle) {
    PresentTarget* target = target_for(presenter);
    if (target == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    Plugin* plugin = plugin_for(plugin_handle);
    if (plugin == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    if (target->plugin == plugin_handle) {
        return STRATUM_OK;
    }
    detach_plugin_from(target);

    const stratum_status status = plugin_start(plugin, target);
    if (status != STRATUM_OK) {
        return status;
    }
    target->plugin = plugin_handle;
    return STRATUM_OK;
}

stratum_status stratum_plugin_detach(stratum_handle presenter) {
    PresentTarget* target = target_for(presenter);
    if (target == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    detach_plugin_from(target);
    return STRATUM_OK;
}

stratum_status stratum_plugin_destroy(stratum_handle plugin_handle) {
    Plugin* plugin = plugin_for(plugin_handle);
    if (plugin == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    /* Clear the back-reference first so a destroyed plugin is never referenced by
     * a live target. */
    if (plugin->attached_to != nullptr) {
        plugin->attached_to->plugin = STRATUM_HANDLE_NULL;
    }
    handles().release(plugin_handle);
    plugin_destroy(plugin);
    return STRATUM_OK;
}

stratum_status strata_set_log_file(const char* path) {
    log_set_file(path);
    return STRATUM_OK;
}

stratum_status stratum_plugin_describe(stratum_handle plugin_handle, char* out, uint32_t out_size) {
    if (out == nullptr || out_size == 0) {
        return STRATUM_E_INVALID_ARG;
    }
    Plugin* plugin = plugin_for(plugin_handle);
    if (plugin == nullptr) {
        return STRATUM_E_STALE_HANDLE;
    }
    const stratum_plugin_desc* desc = plugin->desc;
    if (desc == nullptr) {
        return STRATUM_E_PLUGIN_REJECTED;
    }
    const int written =
        std::snprintf(out, out_size, "%s v%u.%u.%u abi=%u.%u.%u kind=%u sink=%u caps=%u/%u",
                      desc->id != nullptr ? desc->id : "?", desc->version[0], desc->version[1],
                      desc->version[2], desc->abi[0], desc->abi[1], desc->abi[2], desc->kind,
                      desc->sink, desc->caps_required_count, desc->caps_optional_count);
    if (written < 0) {
        out[0] = '\0';
        return STRATUM_E_INVALID_ARG;
    }
    if (static_cast<uint32_t>(written) >= out_size) {
        out[out_size - 1] = '\0';
        return STRATUM_E_INVALID_ARG;
    }
    return STRATUM_OK;
}

}  // extern "C"
