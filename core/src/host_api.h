#pragma once

#include <strata/plugin.h>
#include <strata/strata.h>

namespace stratum {

/* The host function table handed to plugins (ADR-0004). ctx is the present
 * target a plugin is attached to. These are the only core entry points a plugin
 * may call per frame, and none of them crosses into Java (ADR-0011). */
stratum_status host_present_request(void* ctx, uint64_t frame_id, uint32_t flags);
stratum_status host_get_caps(void* ctx, stratum_caps* out_caps);
int32_t host_has_capability(void* ctx, const char* name);
void host_log(void* ctx, int32_t level, const char* message);

}  // namespace stratum
