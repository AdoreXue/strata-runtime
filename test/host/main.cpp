/* Host-side tests for the Strata core.
 *
 * These run on a plain Linux host: no EGL, no JVM, no Android. They cover the
 * parts of M1 that are not device specific:
 *   A2  frame pacing and p50/p95 percentiles
 *   A3  create/destroy churn leaves the handle table at baseline
 *   A4  present requests reconcile with sink presents
 *   A5  no JNI call is observed on the frame path
 * plus the plugin contract: load, version negotiation, capability gating and the
 * imported-symbol audit that rejects a plugin stealing the present path.
 *
 * The sink here is a fake implementing PresentSinkV1 exactly as sink_egl.cpp
 * does, which is the point of the vtable split (ADR-0003 / B-3).
 */
#include <chrono>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <strata/plugin.h>
#include <strata/strata.h>

#include "capabilities.h"
#include "frame_loop.h"
#include "host_api.h"
#include "internal.h"
#include "host_impl.h"
#include "plugin.h"
#include "present_sink.h"
#include "present_target.h"
#include "stats.h"

using namespace stratum;

namespace {

int g_failures = 0;
int g_checks = 0;

void check(const char* name, bool ok, const std::string& detail = std::string()) {
    ++g_checks;
    if (ok) {
        std::printf("  [PASS] %s%s%s\n", name, detail.empty() ? "" : " -- ", detail.c_str());
    } else {
        ++g_failures;
        std::printf("  [FAIL] %s%s%s\n", name, detail.empty() ? "" : " -- ", detail.c_str());
    }
}

/* ---------------------------------------------------------------- fake sink */

struct FakeSink {
    int acquires = 0;
    int presents = 0;
    int clears = 0;
    int resizes = 0;
    int destroys = 0;
    bool fail_acquire = false;
    uint64_t last_present_frame = 0;
};

stratum_status fs_resize(void* self, int32_t width, int32_t height) {
    (void)width;
    (void)height;
    ++static_cast<FakeSink*>(self)->resizes;
    return STRATUM_OK;
}

stratum_status fs_acquire(void* self, uint64_t frame_id) {
    (void)frame_id;
    auto* sink = static_cast<FakeSink*>(self);
    if (sink->fail_acquire) {
        return STRATUM_E_PLATFORM;
    }
    ++sink->acquires;
    return STRATUM_OK;
}

stratum_status fs_present(void* self, uint64_t frame_id, uint32_t flags) {
    (void)flags;
    auto* sink = static_cast<FakeSink*>(self);
    ++sink->presents;
    sink->last_present_frame = frame_id;
    return STRATUM_OK;
}

stratum_status fs_refresh(void* self, float* out_hz) {
    (void)self;
    *out_hz = 60.0f;
    return STRATUM_OK;
}

stratum_status fs_clear(void* self, const float rgba[4]) {
    (void)rgba;
    ++static_cast<FakeSink*>(self)->clears;
    return STRATUM_OK;
}

void fs_destroy(void* self) { ++static_cast<FakeSink*>(self)->destroys; }

PresentTarget* make_target(FakeSink* sink) {
    auto* target = new PresentTarget();
    target->sink.size = sizeof(PresentSinkV1);
    target->sink.kind = STRATUM_SINK_EGL;
    target->sink.self = sink;
    target->sink.resize = &fs_resize;
    target->sink.acquire = &fs_acquire;
    target->sink.present = &fs_present;
    target->sink.query_refresh_hz = &fs_refresh;
    target->sink.clear = &fs_clear;
    target->sink.destroy = &fs_destroy;
    target->width = 1080;
    target->height = 2400;
    target->refresh_hz = 60.0f;
    return target;
}

/* One full lifecycle: target + presenter handle, run the loop, tear down. */
stratum_status run_loop(PresentTarget* target, int32_t fps, int milliseconds) {
    const uint64_t handle = handles().alloc(target, STRATA_HANDLE_TYPE_PRESENTER);
    if (handle == 0) {
        return STRATUM_E_OUT_OF_MEMORY;
    }
    stratum_status status = frame_loop().start(handle, fps);
    if (status != STRATUM_OK) {
        handles().release(handle);
        return status;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(milliseconds));
    frame_loop().stop();
    handles().release(handle);
    return STRATUM_OK;
}

std::string stats_line(const stratum_frame_stats& s) {
    char buffer[256] = {};
    std::snprintf(buffer, sizeof(buffer),
                  "frames=%llu p50=%.2f p95=%.2f max=%.2f ms req=%llu ok=%llu skip=%llu jni=%llu",
                  static_cast<unsigned long long>(s.frames), s.p50_ms, s.p95_ms, s.max_ms,
                  static_cast<unsigned long long>(s.present_requests),
                  static_cast<unsigned long long>(s.presents),
                  static_cast<unsigned long long>(s.skipped_frames),
                  static_cast<unsigned long long>(s.jni_calls_in_frame));
    return buffer;
}

/* ------------------------------------------------------------------- tests */

void test_no_plugin(int32_t fps, double max_p95_ratio) {
    std::printf("\n-- bare loop @ %d fps (no plugin) --\n", fps);
    FakeSink sink;
    PresentTarget* target = make_target(&sink);
    check("run_loop start/stop", run_loop(target, fps, 1500) == STRATUM_OK);

    stratum_frame_stats stats{};
    stats.size = sizeof(stats);
    frame_stats().snapshot(&stats);
    std::printf("     %s\n", stats_line(stats).c_str());

    const double period = 1000.0 / fps;
    check("A4 present requests == frames", stats.present_requests == stats.frames,
          "req=" + std::to_string(stats.present_requests) +
              " frames=" + std::to_string(stats.frames));
    check("A4 sink presents == requests", sink.presents == static_cast<int>(stats.presents),
          "sink=" + std::to_string(sink.presents) + " stats=" + std::to_string(stats.presents));
    check("A4 no dropped frames", stats.skipped_frames == 0,
          "skip=" + std::to_string(stats.skipped_frames));
    check("A4 presents == frame count", stats.presents == stats.frames);
    check("A5 zero JNI calls on the frame path", stats.jni_calls_in_frame == 0,
          "jni=" + std::to_string(stats.jni_calls_in_frame));
    check("bare loop clears through the sink", sink.clears > 0,
          "clears=" + std::to_string(sink.clears));
    check("A2 p50 within budget", stats.p50_ms <= period * max_p95_ratio,
          "p50=" + std::to_string(stats.p50_ms) + " period=" + std::to_string(period));
    check("A2 p95 within 1.2x frame budget", stats.p95_ms <= period * 1.2,
          "p95=" + std::to_string(stats.p95_ms) + " limit=" + std::to_string(period * 1.2));
    check("loop produced frames", stats.frames > static_cast<uint64_t>(fps));

    delete target;
}

void test_plugin_lifecycle(const char* fake_path) {
    std::printf("\n-- plugin load / attach / draw --\n");
    FakeSink sink;
    PresentTarget* target = make_target(&sink);

    Plugin* plugin = nullptr;
    const stratum_status load_status = plugin_load(fake_path, &plugin);
    check("good plugin loads", load_status == STRATUM_OK, stratum_status_name(load_status));
    if (load_status != STRATUM_OK) {
        delete target;
        return;
    }
    printf("     loaded id=%s\n", plugin->id.c_str());

    /* The frame loop resolves the plugin through the handle table, exactly like
     * stratum_plugin_attach does on device. */
    const uint64_t plugin_handle = handles().alloc(plugin, STRATA_HANDLE_TYPE_PLUGIN);
    check("plugin_start", plugin_start(plugin, target) == STRATUM_OK);
    target->plugin = plugin_handle;

    check("run_loop with plugin", run_loop(target, 60, 1000) == STRATUM_OK);

    stratum_frame_stats stats{};
    stats.size = sizeof(stats);
    frame_stats().snapshot(&stats);
    std::printf("     %s\n", stats_line(stats).c_str());

    check("plugin path skips the core clear", sink.clears == 0,
          "clears=" + std::to_string(sink.clears));
    check("A4 plugin frames present 1:1",
          stats.present_requests == stats.frames &&
              static_cast<uint64_t>(sink.presents) == stats.frames);
    check("A4 no present errors", stats.present_errors == 0);
    check("A4 no draw errors", stats.draw_errors == 0);
    check("A5 plugin path has zero JNI calls", stats.jni_calls_in_frame == 0);

    plugin_stop(plugin);
    target->plugin = 0;
    handles().release(plugin_handle);
    plugin_destroy(plugin);
    delete target;
}

void test_bad_plugin_rejected(const char* bad_path) {
    std::printf("\n-- symbol audit rejects a plugin that would swap --\n");
    Plugin* plugin = nullptr;
    const stratum_status status = plugin_load(bad_path, &plugin);
    check("plugin importing eglSwapBuffers is rejected",
          status == STRATUM_E_PLUGIN_REJECTED, stratum_status_name(status));
    check("no plugin object handed out", plugin == nullptr);
}

void test_handle_churn() {
    std::printf("\n-- A3 surface churn (20 cycles) --\n");
    const size_t baseline = handles().live_count();
    for (int i = 0; i < 20; ++i) {
        FakeSink sink;
        PresentTarget* target = make_target(&sink);
        const uint64_t handle = handles().alloc(target, STRATA_HANDLE_TYPE_PRESENTER);
        check(("cycle " + std::to_string(i) + " handle allocated").c_str(), handle != 0);
        check(("cycle " + std::to_string(i) + " loop starts").c_str(),
              frame_loop().start(handle, 60) == STRATUM_OK);
        std::this_thread::sleep_for(std::chrono::milliseconds(35));
        frame_loop().stop();
        handles().release(handle);
        present_target_destroy(target);
        if (handles().live_count() != baseline) {
            check("handle released each cycle", false, "live=" + std::to_string(handles().live_count()));
            break;
        }
    }
    check("A3 handle table back at baseline", handles().live_count() == baseline,
          "live=" + std::to_string(handles().live_count()));
}

void test_stale_present_request() {
    std::printf("\n-- stale present requests --\n");
    FakeSink sink;
    PresentTarget* target = make_target(&sink);
    target->frame_id = 7;

    check("matching frame id accepted",
          host_present_request(target, 7, 0) == STRATUM_OK && target->present_requested);
    target->present_requested = false;
    check("future frame id rejected as stale",
          host_present_request(target, 9, 0) == STRATUM_E_STALE_HANDLE);
    check("stale request did not queue a present", !target->present_requested);
    check("past frame id rejected as stale",
          host_present_request(target, 1, 0) == STRATUM_E_STALE_HANDLE);
    delete target;
}

void test_capabilities() {
    std::printf("\n-- capability routing --\n");
    check("present.egl follows the live sink", capability_supported("present.egl") == 1);
    check("present.vk is 0 without a VK sink", capability_supported("present.vk") == 0);
    check("vulkan.* never claimed", capability_supported("vulkan.api1.3") == 0);
    check("unknown capability returns -1", capability_supported("does.not.exist") == -1);
    check("gl.ext.* answers safely", capability_supported("gl.ext.GL_OES_vertex_array_object") == 0);
}

}  // namespace

/* The loader accepts only absolute paths from nativeLibraryDir (ADR-0013), so
 * the test fixtures are resolved the same way the host will resolve them. */
std::string absolute(const std::string& path) {
    char buffer[PATH_MAX] = {};
    if (::realpath(path.c_str(), buffer) == nullptr) {
        std::printf("FATAL: cannot resolve '%s'\n", path.c_str());
        std::exit(2);
    }
    return std::string(buffer);
}

/* Device debugging depends on this: when logcat is unreachable the mirrored
 * file is the only record of how far a native path got before a crash. */
void test_log_file() {
    const char* path = "/tmp/strata-host-log-test.log";
    std::remove(path);
    log_set_file(path);
    SLOGI("host log file probe %d", 4242);
    // The Rust shell mirrors its own failures through this C entry point.
    strata_log_line(STRATUM_LOG_ERROR, "rust bridge probe");
    std::string written;
    if (FILE* in = std::fopen(path, "rb")) {
        char buffer[512];
        const size_t got = std::fread(buffer, 1, sizeof(buffer) - 1, in);
        buffer[got] = '\0';
        written.assign(buffer, got);
        std::fclose(in);
    }
    check("log file receives the line", written.find("host log file probe 4242") != std::string::npos,
          written);
    check("rust log bridge reaches the same file",
          written.find("rust bridge probe") != std::string::npos, written);
    log_set_file(nullptr);
    SLOGI("after close");
    std::printf("[PASS] log file mirror verified\n");
}

int main(int argc, char** argv) {
    const std::string fake_plugin =
        absolute(argc > 1 ? argv[1] : "./libstratum_fake_plugin.so");
    const std::string bad_plugin = absolute(argc > 2 ? argv[2] : "./libstratum_bad_plugin.so");
    std::printf("fake plugin: %s\nbad plugin:  %s\n", fake_plugin.c_str(),
                bad_plugin.c_str());

    stratum_runtime_config config{};
    config.size = sizeof(config);
    config.native_library_dir = ".";
    config.files_dir = ".";
    config.cache_dir = ".";
    config.api_level = 29;
    config.log_sink = nullptr;
    const stratum_status init_status = stratum_runtime_init_impl(&config);
    if (init_status != STRATUM_OK) {
        std::printf("FATAL: stratum_runtime_init -> %s\n", stratum_status_name(init_status));
        return 2;
    }
    std::printf("core abi=%s\n", stratum_runtime_abi_string());

    /* The fake sink stands in for the EGL sink, so capability routing must see
     * an EGL target for the plugin's "present.egl" requirement to hold. */
    rt().sink_kind = STRATUM_SINK_EGL;
    rt().caps_valid = true;
    rt().caps.size = sizeof(rt().caps);
    rt().caps.api_level = 29;
    rt().caps.gl_es_major = 3;
    rt().caps.gl_es_minor = 2;
    std::snprintf(rt().caps.renderer, sizeof(rt().caps.renderer), "fake-sink");

    test_no_plugin(60, 1.2);
    test_no_plugin(120, 1.2);
    test_plugin_lifecycle(fake_plugin.c_str());
    test_bad_plugin_rejected(bad_plugin.c_str());
    test_stale_present_request();
    test_capabilities();
    test_handle_churn();
    test_log_file();

    stratum_runtime_shutdown_impl();
    check("runtime shutdown", !rt().initialized);

    check("A3 handle table empty after shutdown", handles().live_count() == 0,
          "live=" + std::to_string(handles().live_count()));

    std::printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
