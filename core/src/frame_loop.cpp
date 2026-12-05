#include "frame_loop.h"

#include "internal.h"
#include "presenter.h"

#include <chrono>

namespace stratum {

FrameLoop::~FrameLoop() { stop(); }

FrameLoop& frame_loop() {
    static FrameLoop loop;
    return loop;
}

stratum_status FrameLoop::start(stratum_handle presenter, int32_t target_fps) {
    if (running_.load()) {
        return STRATUM_E_ALREADY_INITIALIZED;
    }
    if (presenter == STRATUM_HANDLE_NULL) {
        return STRATUM_E_INVALID_ARG;
    }
    presenter_ = presenter;
    target_fps_ = target_fps > 0 ? target_fps : 60;
    running_.store(true);
    thread_ = std::thread(&FrameLoop::run, this);
    SLOGI("frame loop started at %d fps", static_cast<int>(target_fps_));
    return STRATUM_OK;
}

void FrameLoop::stop() {
    if (!running_.exchange(false)) {
        if (thread_.joinable()) {
            thread_.join();
        }
        return;
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    SLOGI("frame loop stopped after %llu frames",
          static_cast<unsigned long long>(frames_.load()));
}

void FrameLoop::run() {
    using clock = std::chrono::steady_clock;
    const auto period = std::chrono::nanoseconds(1000000000LL / target_fps_);
    auto next = clock::now();

    while (running_.load()) {
        Presenter* presenter =
            static_cast<Presenter*>(handles().get(presenter_, STRATA_HANDLE_TYPE_PRESENTER));
        if (presenter == nullptr) {
            SLOGW("frame loop: presenter handle went stale, stopping");
            running_.store(false);
            break;
        }
        stratum_status status = presenter_present(presenter);
        if (status != STRATUM_OK) {
            SLOGE("frame loop: present failed (%s), backing off", stratum_status_name(status));
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            continue;
        }
        frames_.fetch_add(1);

        next += period;
        auto now = clock::now();
        if (next > now) {
            std::this_thread::sleep_for(next - now);
        } else {
            next = now;
        }
    }
}

}  // namespace stratum
