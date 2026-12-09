/* Host tests for the path-A GL compat layer (ADR-0009).
 *
 * The layer is loaded the way a Java caller loads it (dlopen + dlsym on the
 * public gl* names), pointed at a fake GLES provider, and then asked to do the
 * things that actually break on Android: double-precision calls, legacy internal
 * formats, version-string probing, desktop-only commands, buffer mapping.
 */
#include <dlfcn.h>
#include <stdio.h>
#include <string.h>

#include <strata/strata.h>

/* stub_strata.cpp defines this at global scope; keep the declaration out of the
 * anonymous namespace so the symbol matches. */
struct StubState {
    uint64_t live;
    int acquires;
    int presents;
    int resizes;
    int32_t width;
    int32_t height;
    float hz;
    bool loop_running;
    int32_t loop_fps;
    uint64_t frames;
    uint64_t presents_total;
};
StubState* stub_state();

namespace {

int g_checks = 0;
int g_failures = 0;

void check(bool ok, const char* what, const char* detail = nullptr) {
    ++g_checks;
    if (ok) {
        printf("  ok   %s\n", what);
        return;
    }
    ++g_failures;
    printf("  FAIL %s%s%s\n", what, detail != nullptr ? ": " : "", detail != nullptr ? detail : "");
}

template <typename T>
T sym(void* handle, const char* name) {
    return reinterpret_cast<T>(dlsym(handle, name));
}

/* Desktop GL prototypes: the layer must present these exact signatures. */
typedef void (*ClearDepthFn)(double);
typedef void (*DrawBufferFn)(unsigned int);
typedef void (*GetDoublevFn)(unsigned int, double*);
typedef void (*GetTexImageFn)(unsigned int, int, unsigned int, unsigned int, void*);
typedef void* (*MapBufferFn)(unsigned int, unsigned int);
typedef void (*PointSizeFn)(float);
typedef void (*PolygonModeFn)(unsigned int, unsigned int);
typedef const unsigned char* (*GetStringFn)(unsigned int);
typedef void (*GetIntegervFn)(unsigned int, int*);
typedef void (*LineWidthFn)(float);
typedef void (*TexImage2DFn)(unsigned int, int, int, int, int, int, unsigned int, unsigned int,
                             const void*);
typedef void (*VertexAttrib1dFn)(unsigned int, double);
typedef const char* (*ClassOfFn)(const char*);
typedef void (*SlowStatsFn)(unsigned int*, unsigned int*);
typedef void (*MissingStatsFn)(unsigned int*, unsigned int*);
typedef int (*SelftestFn)(char*, int);

}  // namespace

int main(int argc, char** argv) {
    const char* lib_path = argc > 1 ? argv[1] : "./libGL.so";
    void* gl = dlopen(lib_path, RTLD_NOW | RTLD_LOCAL);
    if (gl == nullptr) {
        printf("cannot dlopen %s: %s\n", lib_path, dlerror());
        return 1;
    }

    printf("== exports ==\n");
    /* A desktop caller resolves the whole GL 3.3 surface by name. */
    const char* must_export[] = {"glCullFace",   "glDrawArrays",   "glGetString",  "glGetIntegerv",
                                 "glClearDepth",  "glDepthRange",   "glMapBuffer",  "glTexImage2D",
                                 "glVertexAttrib1d", "glBindVertexArray", "glBindSampler"};
    for (const char* name : must_export) {
        const bool found = dlsym(gl, name) != nullptr;
        check(found, name, found ? nullptr : "not exported");
    }
    check(dlsym(gl, "stratum_gl_selftest") != nullptr, "stratum_gl_selftest exported");

    auto class_of = sym<ClassOfFn>(gl, "strata_gl_class_of");
    auto slow_stats = sym<SlowStatsFn>(gl, "strata_gl_slow_path_stats");
    auto missing_stats = sym<MissingStatsFn>(gl, "strata_gl_missing_stats");
    auto selftest = sym<SelftestFn>(gl, "stratum_gl_selftest");
    auto set_provider = sym<void (*)(const char*)>(gl, "strata_gl_set_provider");
    auto provider = sym<const char* (*)(void)>(gl, "strata_gl_provider");

    printf("== classification ==\n");
    if (class_of != nullptr) {
        check(strcmp(class_of("glCullFace"), "direct") == 0, "glCullFace is direct");
        check(strcmp(class_of("glClearDepth"), "shim") == 0, "glClearDepth is a shim");
        check(strcmp(class_of("glVertexAttrib1d"), "unsupported") == 0,
              "glVertexAttrib1d is unsupported");
        check(strcmp(class_of("glNotACommand"), "unknown") == 0, "unknown name reported as such");
    } else {
        check(false, "strata_gl_class_of exported");
    }

    printf("== bind the fake provider ==\n");
    if (set_provider == nullptr || provider == nullptr) {
        printf("provider API missing\n");
        return 1;
    }
    set_provider("libfakegles.so");
    check(strcmp(provider(), "libfakegles.so") == 0, "provider switched");

    void* fake = dlopen("libfakegles.so", RTLD_NOW | RTLD_LOCAL);
    if (fake == nullptr) {
        printf("cannot dlopen libfakegles.so: %s\n", dlerror());
        return 1;
    }
    auto fake_reset = sym<void (*)(void)>(fake, "fake_reset");
    auto fake_calls = sym<int (*)(const char*)>(fake, "fake_call_count");
    auto fake_version = sym<const char* (*)(void)>(fake, "fake_version_string");
    auto* fake_clear_depth = sym<float*>(fake, "fake_clear_depth");
    auto* fake_line_width = sym<float*>(fake, "fake_line_width");
    auto* fake_tex_internal = sym<int*>(fake, "fake_tex_internal");
    auto* fake_map_bits = sym<unsigned int*>(fake, "fake_map_bits");
    if (!fake_reset || !fake_calls || !fake_version || !fake_clear_depth || !fake_line_width ||
        !fake_tex_internal || !fake_map_bits) {
        printf("fake provider is missing its accessors\n");
        return 1;
    }

    printf("== shims rewrite arguments ==\n");
    fake_reset();
    auto clear_depth = sym<ClearDepthFn>(gl, "glClearDepth");
    clear_depth(0.25);
    check(*fake_clear_depth == 0.25f, "glClearDepth widened to glClearDepthf");
    check(fake_calls("glClearDepthf") == 1, "provider saw exactly one glClearDepthf");
    clear_depth(-3.0);
    check(*fake_clear_depth == 0.0f, "out-of-range depth clamped to 0");
    clear_depth(7.0);
    check(*fake_clear_depth == 1.0f, "out-of-range depth clamped to 1");

    auto depth_range = sym<void (*)(double, double)>(gl, "glDepthRange");
    depth_range(0.1, 0.9);
    check(fake_calls("glDepthRangef") == 1, "glDepthRange forwarded to glDepthRangef");

    printf("== version strings ==\n");
    auto get_string = sym<GetStringFn>(gl, "glGetString");
    const char* version = reinterpret_cast<const char*>(get_string(0x1F02));
    check(version != nullptr && strstr(version, "3.3.0 Strata path A") != nullptr,
          "GL_VERSION reports a GL 3.3 context", version);
    check(version != nullptr && strstr(version, fake_version()) != nullptr,
          "GL_VERSION keeps the driver string for diagnostics", version);
    const char* renderer = reinterpret_cast<const char*>(get_string(0x1F01));
    check(renderer != nullptr && strcmp(renderer, "FakeGPU 9000") == 0, "GL_RENDERER passes through");
    const char* shading = reinterpret_cast<const char*>(get_string(0x8B8C));
    check(shading != nullptr && strstr(shading, "3.30 Strata path A") != nullptr,
          "GL_SHADING_LANGUAGE_VERSION rewritten", shading);

    printf("== enums GLES rejects ==\n");
    auto get_integerv = sym<GetIntegervFn>(gl, "glGetIntegerv");
    int value = -1;
    get_integerv(0x0D55 /* GL_ALPHA_BITS */, &value);
    check(value == 8, "GL_ALPHA_BITS answered without asking the driver");
    value = -1;
    get_integerv(0x0D33 /* GL_MAX_TEXTURE_SIZE */, &value);
    check(value == 4096, "GL_MAX_TEXTURE_SIZE forwarded to the driver");

    printf("== unavailable commands degrade ==\n");
    unsigned int missing_before = 0;
    unsigned int distinct_before = 0;
    missing_stats(&missing_before, &distinct_before);
    auto attrib1d = sym<VertexAttrib1dFn>(gl, "glVertexAttrib1d");
    attrib1d(3, 1.5);
    unsigned int missing_after = 0;
    unsigned int distinct_after = 0;
    missing_stats(&missing_after, &distinct_after);
    check(missing_after == missing_before + 1, "desktop-only command counted as missing");
    check(distinct_after >= distinct_before, "missing names are tracked separately");

    auto point_size = sym<PointSizeFn>(gl, "glPointSize");
    point_size(4.0f);
    auto polygon_mode = sym<PolygonModeFn>(gl, "glPolygonMode");
    polygon_mode(0x0408, 0x1B01);
    check(true, "glPointSize and glPolygonMode return without crashing");

    auto draw_buffer = sym<DrawBufferFn>(gl, "glDrawBuffer");
    draw_buffer(0x0405 /* GL_BACK */);
    draw_buffer(0x0408 /* GL_FRONT_AND_BACK, reported */);
    check(true, "glDrawBuffer tolerated both operands");

    printf("== mapping and formats ==\n");
    auto map_buffer = sym<MapBufferFn>(gl, "glMapBuffer");
    fake_reset();
    void* mapped = map_buffer(0x8892 /* GL_ARRAY_BUFFER */, 0x88BA /* GL_READ_WRITE */);
    check(mapped != nullptr, "glMapBuffer returned a pointer");
    check((*fake_map_bits & 0x0001u) != 0 && (*fake_map_bits & 0x0002u) != 0,
          "read+write mapped as GL_MAP_READ_BIT|GL_MAP_WRITE_BIT");
    check((*fake_map_bits & 0x0008u) != 0, "buffer invalidated");
    map_buffer(0x8892, 0x88B8 /* GL_READ_ONLY */);
    check((*fake_map_bits & 0x0002u) == 0, "read-only mapping dropped the write bit");

    auto line_width = sym<LineWidthFn>(gl, "glLineWidth");
    fake_reset();
    line_width(8.0f);
    check(*fake_line_width == 1.0f, "line width clamped to the driver maximum");

    auto tex_image2d = sym<TexImage2DFn>(gl, "glTexImage2D");
    fake_reset();
    tex_image2d(0x0DE1, 0, 0x1909 /* GL_LUMINANCE */, 4, 4, 0, 0x1909, 0x1401, nullptr);
    check(*fake_tex_internal == 0x1907, "GL_LUMINANCE internal format rewritten to GL_RGB");
    fake_reset();
    tex_image2d(0x0DE1, 0, 0x8058 /* GL_RGBA8 */, 4, 4, 0, 0x1908, 0x1401, nullptr);
    check(*fake_tex_internal == 0x8058, "sized formats pass through untouched");

    auto get_tex_image = sym<GetTexImageFn>(gl, "glGetTexImage");
    unsigned char texels[4 * 4 * 4];
    memset(texels, 0xAB, sizeof(texels));
    get_tex_image(0x0DE1, 0, 0x1908, 0x1401, texels);
    check(texels[0] == 0, "glGetTexImage zeroes the destination instead of leaving garbage");

    printf("== slow path accounting ==\n");
    unsigned int slow = 0;
    unsigned int total = 0;
    slow_stats(&slow, &total);
    check(slow > 0, "slow path counter advanced");
    check(slow <= total, "slow calls never exceed total calls");

    printf("== end-to-end selftest against the stub presenter ==\n");
    StubState* stub = stub_state();
    stub->live = 0x0000000a11223344ull;
    stub->presents_total = 0;
    fake_reset();
    char text[1024];
    text[0] = '\0';
    const int rc = selftest(text, static_cast<int>(sizeof(text)));
    check(rc == 0, "stratum_gl_selftest returns 0", text);
    check(strstr(text, "selftest ok") != nullptr, "selftest reports ok", text);
    check(stub->presents_total == 1, "the presenter really presented once");
    check(stub->loop_running, "frame loop restarted after the borrow");
    check(fake_calls("glDrawArrays") == 1, "one triangle reached the driver");
    check(fake_calls("glReadPixels") == 1, "the centre pixel was read back");

    fake_reset();
    stub->live = 0;
    text[0] = '\0';
    check(selftest(text, static_cast<int>(sizeof(text))) == -2, "selftest refuses without a presenter");

    printf("\n%d checks, %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}