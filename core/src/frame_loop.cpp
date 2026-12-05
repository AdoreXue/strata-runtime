#include "frame_loop.h"

#include <chrono>
#include <thread>

#include "internal.h"
#include "plugin.h"
#include "present_target.h"
#include "stats.h"

namespace stratum {
namespace {

using Clock = std::chrono::steady_clock;

constexpr int32_t kLogEveryFrames = 120;
constexpr auto kAcquireBackoff = std::chrono::milliseconds(50);

}  // namespace

FrameLoop& frame_loop() {
    static FrameLoop loop;
    return loop;
}

FrameLoop::~FrameLoop() { stop(); }

stratum_status FrameLoop::start(uint64_t presenter_handle, int32_t target_fps) {
    if (presenter_handle == 0) {
        return STRATUM_E_INVALID_ARG;
    }
    if (target_fps <= 0 || target_fps > 1000) {
        SLOGE("frame loop: refusing target_fps=%d (valid range 1..1000)", target_fps);
        return STRATUM_E_INVALID_ARG;
    }
    if (running_.load(std::memory_order_acquire)) {
        SLOGW("frame loop: already running");
        return STRATUM_E_ALREADY_INITIALIZED;
    }
    if (handles().get(presenter_handle, STRATA_HANDLE_TYPE_PRESENTER) == nullptr) {
        SLOGE("frame loop: presenter handle 0x%llx is not live",
              static_cast<unsigned long long>(presenter_handle));
        return STRATUM_E_INVALID_HANDLE;
    }

    stop_requested_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);
    frame_stats().reset();
    frame_stats().set_target_fps(target_fps);
    thread_ = std::thread(&FrameLoop::run, this, presenter_handle, target_fps);
    SLOGI("frame loop started: %d fps (%.2f ms budget)", target_fps, 1000.0 / target_fps);
    return STRATUM_OK;
}

void FrameLoop::stop() {
    stop_requested_.store(true, std::memory_order_release);
    if (!thread_.joinable()) {
        running_.store(false, std::memory_order_release);
        return;
    }
    if (thread_.get_id() == std::this_thread::get_id()) {
        /* stop() from inside a plugin callback: detach, the loop exits on its
         * own next iteration. */
        SLOGW("frame loop: stop() called from the loop thread; detaching");
        thread_.detach();
        running_.store(false, std::memory_order_release);
        return;
    }
    thread_.join();
    running_.store(false, std::memory_order_release);
    SLOGI("frame loop stopped");
}

void FrameLoop::run(uint64_t presenter_handle, int32_t target_fps) {
    const std::chrono::duration<double, std::milli> period(1000.0 / target_fps);
    auto next_deadline = Clock::now();
    int32_t frames_since_log = 0;
    bool warned_acquire = false;

    while (!stop_requested_.load(std::memory_order_acquire)) {
        auto* target = static_cast<PresentTarget*>(
            handles().get(presenter_handle, STRATA_HANDLE_TYPE_PRESENTER));
        if (target == nullptr) {
            /* The presenter was destroyed under us; a stale frame loop must not
             * keep a dead surface alive. */
            SLOGI("frame loop: presenter 0x%llx destroyed, exiting",
                  static_cast<unsigned long long>(presenter_handle));
            break;
        }

        const uint64_t jni_before = jni_call_count();
        const uint64_t frame_id = target->frame_id;
        const auto frame_begin = Clock::now();

        stratum_status status = target->sink.acquire(target->sink.self, frame_id);
        if (status != STRATUM_OK) {
            /* Surface lost (backgrounded, or the window went away). Do not
             * present, do not spin: back off and retry. */
            frame_stats().note_skipped();
            if (!warned_acquire) {
                SLOGW("frame loop: acquire failed (%s), retrying every %lld ms",
                      stratum_status_name(status),
                      static_cast<long long>(kAcquireBackoff.count()));
                warned_acquire = true;
            }
            std::this_thread::sleep_for(kAcquireBackoff);
            next_deadline = Clock::now();
            continue;
        }
        warned_acquire = false;

        target->present_requested = false;
        target->request_flags = 0;

        auto* plugin = static_cast<Plugin*>(
            target->plugin != 0 ? handles().get(target->plugin, STRATA_HANDLE_TYPE_PLUGIN) : nullptr);
        bool drew = false;
        if (plugin != nullptr && plugin->api != nullptr && plugin->api->draw_frame != nullptr) {
            stratum_frame_info info{};
            info.size = sizeof(info);
            info.frame_id = frame_id;
            info.width = target->width;
            info.height = target->height;
            info.refresh_hz = target->refresh_hz;
            info.target_ns = static_cast<int64_t>(1000000000.0 / target_fps);
            status = plugin->api->draw_frame(plugin->api->self, &info);
            if (status != STRATUM_OK) {
                /* A plugin that fails to draw is a plugin bug, not a core
                 * crash: record it and present whatever the plugin left. */
                frame_stats().note_draw_error();
                SLOGW("frame %llu: plugin '%s' draw_frame failed: %s",
                      static_cast<unsigned long long>(frame_id), plugin->id.c_str(),
                      stratum_status_name(status));
            }
            drew = true;
        }

        if (!drew) {
            /* No plugin attached: the core owns a clear colour and presents it
             * so the surface is never garbage. */
            if (target->sink.clear != nullptr) {
                target->sink.clear(target->sink.self, target->clear);
            }
            target->present_requested = true;
            target->request_flags = 0;
        }

        if (target->present_requested) {
            frame_stats().note_present_request();
            status = present_target_present(target, target->request_flags);
            if (status != STRATUM_OK) {
                SLOGW("frame %llu: present failed: %s", static_cast<unsigned long long>(frame_id),
                      stratum_status_name(status));
            }
        } else {
            /* The plugin asked for the frame to be dropped (ALLOW_SKIP). */
            frame_stats().note_skipped();
        }

        target->frame_id = frame_id + 1;
        frame_stats().record(
            std::chrono::duration<double, std::milli>(Clock::now() - frame_begin).count());

        /* A5: nothing on the frame path may cross into Java. */
        const uint64_t jni_after = jni_call_count();
        if (jni_after != jni_before) {
            frame_stats().note_jni_call_in_frame();
            SLOGE("frame %llu: %llu JNI call(s) on the frame path (ADR-0011 violation)",
                  static_cast<unsigned long long>(frame_id),
                  static_cast<unsigned long long>(jni_after - jni_before));
        }

        if (++frames_since_log >= kLogEveryFrames) {
            frames_since_log = 0;
            stratum_frame_stats stats{};
            stats.size = sizeof(stats);
            frame_stats().snapshot(&stats);
            SLOGI("frames=%llu avg=%.2f p50=%.2f p95=%.2f max=%.2f ms | present req=%llu ok=%llu "
                  "skip=%llu err=%llu draw_err=%llu jni=%llu",
                  static_cast<unsigned long long>(stats.frames), stats.avg_ms, stats.p50_ms,
                  stats.p95_ms, stats.max_ms,
                  static_cast<unsigned long long>(stats.present_requests),
                  static_cast<unsigned long long>(stats.presents),
                  static_cast<unsigned long long>(stats.skipped_frames),
                  static_cast<unsigned long long>(stats.present_errors),
                  static_cast<unsigned long long>(stats.draw_errors),
                  static_cast<unsigned long long>(stats.jni_calls_in_frame));
        }

        /* Fixed-rate pacing: sleep to the next deadline, and if we already
         * missed it, resynchronise instead of accumulating debt. */
        next_deadline += std::chrono::duration_cast<Clock::duration>(period);
        const auto now = Clock::now();
        if (now > next_deadline) {
            next_deadline = now;
        } else {
            std::this_thread::sleep_until(next_deadline);
        }
    }

    running_.store(false, std::memory_order_release);
}

}  // namespace stratum
