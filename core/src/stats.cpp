#include "stats.h"

#include <algorithm>
#include <cstring>

namespace stratum {

FrameStats& frame_stats() {
    static FrameStats instance;
    return instance;
}

void FrameStats::reset() {
    std::lock_guard<std::mutex> lock(mu_);
    count_ = 0;
    head_ = 0;
    frames_ = 0;
    present_requests_ = 0;
    presents_ = 0;
    skipped_ = 0;
    present_errors_ = 0;
    draw_errors_ = 0;
    jni_in_frame_ = 0;
    std::memset(samples_, 0, sizeof(samples_));
}

void FrameStats::record(double frame_ms) {
    std::lock_guard<std::mutex> lock(mu_);
    samples_[head_] = frame_ms;
    head_ = (head_ + 1) % kCapacity;
    if (count_ < kCapacity) {
        ++count_;
    }
    ++frames_;
}

void FrameStats::note_present_request() {
    std::lock_guard<std::mutex> lock(mu_);
    ++present_requests_;
}

void FrameStats::note_present_ok() {
    std::lock_guard<std::mutex> lock(mu_);
    ++presents_;
}

void FrameStats::note_present_error() {
    std::lock_guard<std::mutex> lock(mu_);
    ++present_errors_;
}

void FrameStats::note_draw_error() {
    std::lock_guard<std::mutex> lock(mu_);
    ++draw_errors_;
}

void FrameStats::note_skipped() {
    std::lock_guard<std::mutex> lock(mu_);
    ++skipped_;
}

void FrameStats::note_jni_call_in_frame() {
    std::lock_guard<std::mutex> lock(mu_);
    ++jni_in_frame_;
}

void FrameStats::set_target_fps(int32_t fps) {
    std::lock_guard<std::mutex> lock(mu_);
    target_fps_ = fps;
}

void FrameStats::set_refresh_hz(float hz) {
    std::lock_guard<std::mutex> lock(mu_);
    refresh_hz_ = hz;
}

void FrameStats::snapshot(stratum_frame_stats* out) const {
    if (out == nullptr) {
        return;
    }
    std::lock_guard<std::mutex> lock(mu_);
    double sorted[kCapacity];
    uint32_t n = count_;
    for (uint32_t i = 0; i < n; ++i) {
        sorted[i] = samples_[i];
    }
    std::sort(sorted, sorted + n);

    double sum = 0.0;
    for (uint32_t i = 0; i < n; ++i) {
        sum += sorted[i];
    }
    auto percentile = [&](double p) -> double {
        if (n == 0) {
            return 0.0;
        }
        double rank = p * static_cast<double>(n - 1);
        uint32_t low = static_cast<uint32_t>(rank);
        uint32_t high = low + 1 < n ? low + 1 : low;
        double frac = rank - static_cast<double>(low);
        return sorted[low] * (1.0 - frac) + sorted[high] * frac;
    };

    const uint32_t size_field = out->size;
    std::memset(out, 0, sizeof(*out));
    out->size = size_field != 0 ? size_field : static_cast<uint32_t>(sizeof(*out));
    out->target_fps = target_fps_;
    out->samples = n;
    out->frames = frames_;
    out->present_requests = present_requests_;
    out->presents = presents_;
    out->skipped_frames = skipped_;
    out->present_errors = present_errors_;
    out->draw_errors = draw_errors_;
    out->jni_calls_in_frame = jni_in_frame_;
    out->refresh_hz = static_cast<double>(refresh_hz_);
    out->avg_ms = n != 0 ? sum / static_cast<double>(n) : 0.0;
    out->p50_ms = percentile(0.50);
    out->p95_ms = percentile(0.95);
    out->max_ms = n != 0 ? sorted[n - 1] : 0.0;
}

}  // namespace stratum
