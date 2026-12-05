#pragma once

#include <strata/strata.h>

#include <atomic>
#include <thread>

namespace stratum {

class FrameLoop {
  public:
    FrameLoop() = default;
    ~FrameLoop();

    stratum_status start(stratum_handle presenter, int32_t target_fps);
    void stop();
    uint64_t frames() const { return frames_.load(); }

  private:
    void run();

    std::thread thread_;
    std::atomic<bool> running_{false};
    std::atomic<uint64_t> frames_{0};
    stratum_handle presenter_ = STRATUM_HANDLE_NULL;
    int32_t target_fps_ = 60;
};

FrameLoop& frame_loop();

}  // namespace stratum
