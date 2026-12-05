#pragma once

#include <strata/strata.h>

#include <cstdint>
#include <mutex>

namespace stratum {

/* Frame timing statistics. Fixed-size ring, no allocation on the hot path, no
 * locks taken by the frame loop (the loop owns the writers' side through the
 * atomics below; percentiles are computed under the lock only when read). */
class FrameStats {
  public:
    static constexpr uint32_t kCapacity = 512;

    void reset();
    void record(double frame_ms);
    void note_present_request();
    void note_present_ok();
    void note_present_error();
    void note_draw_error();
    void note_skipped();
    void note_jni_call_in_frame();
    void set_target_fps(int32_t fps);
    void set_refresh_hz(float hz);

    void snapshot(stratum_frame_stats* out) const;

  private:
    mutable std::mutex mu_;
    double samples_[kCapacity] = {};
    uint32_t count_ = 0;
    uint32_t head_ = 0;
    uint64_t frames_ = 0;
    uint64_t present_requests_ = 0;
    uint64_t presents_ = 0;
    uint64_t skipped_ = 0;
    uint64_t present_errors_ = 0;
    uint64_t draw_errors_ = 0;
    uint64_t jni_in_frame_ = 0;
    int32_t target_fps_ = 60;
    float refresh_hz_ = 60.0f;
};

FrameStats& frame_stats();

}  // namespace stratum
