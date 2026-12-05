#include "capabilities.h"

#include <cstring>

#include "internal.h"

namespace stratum {
namespace {

bool parse_version(const char* text, int32_t* major, int32_t* minor) {
    if (text == nullptr || *text == '\0') {
        return false;
    }
    int32_t a = 0;
    int32_t b = 0;
    int consumed = 0;
    if (sscanf(text, "%d.%d%n", &a, &b, &consumed) != 2) {
        return false;
    }
    if (text[consumed] != '\0') {
        return false;
    }
    *major = a;
    *minor = b;
    return true;
}

}  // namespace

int32_t capability_supported(const char* name) {
    if (name == nullptr || *name == '\0') {
        return -1;
    }
    const RuntimeState& state = rt();

    if (std::strcmp(name, "present.egl") == 0) {
        return state.sink_kind == STRATUM_SINK_EGL ? 1 : 0;
    }
    if (std::strcmp(name, "present.vk") == 0) {
        return state.sink_kind == STRATUM_SINK_VK ? 1 : 0;
    }
    if (std::strcmp(name, "adpf") == 0) {
        return state.adpf_available ? 1 : 0;
    }
    if (std::strncmp(name, "gl.es", 5) == 0) {
        int32_t major = 0;
        int32_t minor = 0;
        if (!parse_version(name + 5, &major, &minor)) {
            return -1;
        }
        if (!state.caps_valid) {
            return 0;
        }
        if (state.caps.gl_es_major > major) {
            return 1;
        }
        if (state.caps.gl_es_major == major && state.caps.gl_es_minor >= minor) {
            return 1;
        }
        return 0;
    }
    if (std::strncmp(name, "vulkan.", 7) == 0) {
        /* Path B (ADR-0010) is not loaded in this build; never claim Vulkan. */
        return 0;
    }
    if (std::strncmp(name, "gl.ext.", 7) == 0) {
        /* Extension probing arrives with the libGL plugin (M3). Until then the
         * safe answer is "no", and asking is not an error. */
        return 0;
    }
    SLOGD("capability query for unknown name '%s'", name);
    return -1;
}

}  // namespace stratum
