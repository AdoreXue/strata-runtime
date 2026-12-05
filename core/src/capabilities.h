#pragma once

#include <cstdint>

namespace stratum {

/* Capability query, ADR-0006. Returns:
 *   1  supported
 *   0  not supported (safe value: the caller must degrade, never fail)
 *  -1  unknown name (treated as unsupported, but logged as a plugin bug)
 *
 * There is no error code on purpose: querying a capability must never be able
 * to fail in a way that forces a plugin to crash. */
int32_t capability_supported(const char* name);

}  // namespace stratum
