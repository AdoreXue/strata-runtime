#pragma once

#include <strata/strata.h>

#include <atomic>
#include <cstdint>
#include <thread>

namespace stratum {

/* Drives present targets. One loop per runtime; start binds to a presenter
 * handle, stop joins the thread. The loop never touches Java (ADR-0011) and
 * never swaps by itself: it asks the attached plugin to draw, then presents
 * through the sink if the plugin requested it. */
class FrameLoop {
  public:
    ~FrameLoop();

    stratum_status start(uint64_t presenter_handle, int32_t target_fps);
    void stop();
    bool running() const { return running_.load(std::memory_order_acquire); }

  private:
    void run(uint64_t presenter_handle, int32_t target_fps);

    std::thread thread_;
    std::atomic<bool> stop_requested_{false};
    std::atomic<bool> running_{false};
};

FrameLoop& frame_loop();

}  // namespace stratum
