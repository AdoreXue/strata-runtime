#include "present_target.h"

#include "internal.h"
#include "stats.h"

namespace stratum {

stratum_status present_target_present(PresentTarget* target, uint32_t flags) {
    if (!sink_valid(target != nullptr ? &target->sink : nullptr)) {
        return STRATUM_E_INVALID_ARG;
    }
    const stratum_status status =
        target->sink.present(target->sink.self, target->frame_id, flags);
    if (status == STRATUM_OK) {
        frame_stats().note_present_ok();
    } else {
        frame_stats().note_present_error();
    }
    return status;
}

void present_target_destroy(PresentTarget* target) {
    if (target == nullptr) {
        return;
    }
    if (target->sink.destroy != nullptr) {
        target->sink.destroy(target->sink.self);
    }
    target->sink = PresentSinkV1{};
    delete target;
}

}  // namespace stratum
