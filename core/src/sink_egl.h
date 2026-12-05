#pragma once

#include <strata/strata.h>

#include "present_sink.h"

namespace stratum {

/* Creates the EGL implementation of the present sink. native_window is an
 * ANativeWindow*; the sink takes ownership of the caller's reference and
 * releases it in destroy. slot is filled in place (the sink state itself is
 * heap allocated and owned by the vtable). */
stratum_status egl_sink_create(void* native_window, PresentSinkV1* slot);

/* Reads GL strings and version into the capability snapshot. */
void egl_sink_fill_caps(PresentSinkV1* sink, stratum_caps* caps);

}  // namespace stratum
