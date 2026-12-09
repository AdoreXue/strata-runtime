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
#include <time.h>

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
typedef void (*VertexAttrib2svFn)(unsigned int, const short*);
typedef void (*VertexAttrib4NubvFn)(unsigned int, const unsigned char*);
typedef void (*VertexAttribI2iFn)(unsigned int, int, int);
typedef void (*VertexAttribP2uiFn)(unsigned int, unsigned int, unsigned char, unsigned int);
typedef void (*MultiDrawArraysFn)(unsigned int, const int*, const int*, int);
typedef void (*GetBufferSubDataFn)(unsigned int, long, long, void*);
typedef void (*PixelStorefFn)(unsigned int, float);
typedef void (*GetQueryObjectivFn)(unsigned int, unsigned int, int*);
typedef void (*GetVertexAttribdvFn)(unsigned int, unsigned int, double*);
typedef void (*GetActiveUniformNameFn)(unsigned int, unsigned int, int, int*, char*);
typedef void (*FramebufferTexture3DFn)(unsigned int, unsigned int, unsigned int, unsigned int, int,
                                       int);
typedef void (*PrimitiveRestartIndexFn)(unsigned int);
typedef void (*ProvokingVertexFn)(unsigned int);
typedef void (*QueryCounterFn)(unsigned int, unsigned int);
typedef void (*GetQueryObjectI64vFn)(unsigned int, unsigned int, long long*);
typedef void (*SummaryFn)(char*, int);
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
        check(strcmp(class_of("glVertexAttrib1d"), "emulated") == 0,
              "glVertexAttrib1d is emulated");
        check(strcmp(class_of("glLogicOp"), "unsupported") == 0,
              "glLogicOp has no GLES equivalent and is unsupported");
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
    auto logic_op = sym<void (*)(unsigned int)>(gl, "glLogicOp");
    logic_op(0x0BF2 /*GL_COPY*/);
    unsigned int missing_after = 0;
    unsigned int distinct_after = 0;
    missing_stats(&missing_after, &distinct_after);
    check(missing_after == missing_before + 1, "degraded command counted as missing");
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

    printf("== emulated commands reach the driver ==\n");
    auto* fake_attrib = sym<float*>(fake, "fake_attrib");
    auto* fake_attrib_i = sym<int*>(fake, "fake_attrib_i");
    auto* fake_attrib_index = sym<unsigned int*>(fake, "fake_attrib_index");
    auto* fake_draw_calls = sym<int*>(fake, "fake_draw_calls");
    auto* fake_draw_vertices = sym<int*>(fake, "fake_draw_vertices");
    auto* fake_pixel_store = sym<int*>(fake, "fake_pixel_store");
    auto* fake_framebuffer_layer = sym<int*>(fake, "fake_framebuffer_layer");
    auto* fake_query_result = sym<unsigned int*>(fake, "fake_query_result");
    auto* fake_uniform_name = sym<char*>(fake, "fake_uniform_name");
    if (!fake_attrib || !fake_attrib_i || !fake_attrib_index || !fake_draw_calls ||
        !fake_draw_vertices || !fake_pixel_store || !fake_framebuffer_layer || !fake_query_result ||
        !fake_uniform_name) {
        printf("fake provider is missing the emulation accessors\n");
        return 1;
    }

    /* The 69 commands GLES has no entry point for are emulated, not dropped:
     * each one must reach the driver through the GLES spelling with the same
     * state, so a desktop engine that uses them keeps drawing correctly. */
    fake_reset();
    attrib1d(3, 1.5);
    check(*fake_attrib_index == 3 && fake_attrib[0] == 1.5f && fake_attrib[1] == 0.0f &&
              fake_attrib[2] == 0.0f && fake_attrib[3] == 1.0f,
          "glVertexAttrib1d padded to (x, 0, 0, 1)");
    check(fake_calls("glVertexAttrib4f") == 1, "glVertexAttrib1d reached glVertexAttrib4f");

    fake_reset();
    auto attrib2sv = sym<VertexAttrib2svFn>(gl, "glVertexAttrib2sv");
    const short s2[2] = {-2, 7};
    attrib2sv(5, s2);
    check(*fake_attrib_index == 5 && fake_attrib[0] == -2.0f && fake_attrib[1] == 7.0f &&
              fake_attrib[3] == 1.0f,
          "glVertexAttrib2sv widened short to float");

    fake_reset();
    auto attrib4Nubv = sym<VertexAttrib4NubvFn>(gl, "glVertexAttrib4Nubv");
    const unsigned char ub[4] = {0, 255, 51, 102};
    attrib4Nubv(1, ub);
    check(fake_attrib[0] == 0.0f && fake_attrib[1] == 1.0f &&
              fake_attrib[2] > 0.199f && fake_attrib[2] < 0.201f &&
              fake_attrib[3] > 0.399f && fake_attrib[3] < 0.401f,
          "glVertexAttrib4Nubv normalized to [0, 1]");

    fake_reset();
    auto attribI2i = sym<VertexAttribI2iFn>(gl, "glVertexAttribI2i");
    attribI2i(6, -1, 9);
    check(*fake_attrib_index == 6 && fake_attrib_i[0] == -1 && fake_attrib_i[1] == 9 &&
              fake_attrib_i[2] == 0 && fake_attrib_i[3] == 1,
          "glVertexAttribI2i padded to (x, y, 0, 1) through glVertexAttribI4i");
    check(fake_calls("glVertexAttribI4i") == 1, "glVertexAttribI2i used the integer path");

    fake_reset();
    auto attribP2ui = sym<VertexAttribP2uiFn>(gl, "glVertexAttribP2ui");
    /* 2_10_10_10_REV: x = 1, y = 2, z = 0, w = 1, normalized */
    attribP2ui(7, 0x8368u, 1, 1u | (2u << 10));
    check(fake_attrib[0] > 0.0009f && fake_attrib[0] < 0.0011f && fake_attrib[1] > 0.0019f &&
              fake_attrib[1] < 0.0021f && fake_attrib[2] == 0.0f && fake_attrib[3] == 1.0f,
          "glVertexAttribP2ui unpacked and normalized");

    fake_reset();
    auto multi_draw = sym<MultiDrawArraysFn>(gl, "glMultiDrawArrays");
    const int first[3] = {0, 10, 20};
    const int count[3] = {3, 0, 5};
    multi_draw(4 /*GL_TRIANGLES*/, first, count, 3);
    check(*fake_draw_calls == 2, "glMultiDrawArrays expanded to one draw per non-empty slice");
    check(*fake_draw_vertices == 8, "glMultiDrawArrays kept the total vertex count");

    fake_reset();
    auto get_buffer_sub_data = sym<GetBufferSubDataFn>(gl, "glGetBufferSubData");
    unsigned char copied[4] = {0xEE, 0xEE, 0xEE, 0xEE};
    get_buffer_sub_data(0x8892 /*GL_ARRAY_BUFFER*/, 0, 4, copied);
    check((*fake_map_bits & 0x0001u) != 0, "glGetBufferSubData mapped read-only");
    check(fake_calls("glUnmapBuffer") == 1, "glGetBufferSubData unmapped afterwards");
    check(copied[0] == 0x00, "glGetBufferSubData copied the buffer contents");

    fake_reset();
    auto pixel_storef = sym<PixelStorefFn>(gl, "glPixelStoref");
    pixel_storef(0x0D05 /*GL_PACK_ALIGNMENT*/, 3.6f);
    check(*fake_pixel_store == 4, "glPixelStoref rounded to the nearest integer");
    pixel_storef(0x0D05, -2.0f);
    check(*fake_pixel_store == 0, "glPixelStoref clamped a negative alignment");

    fake_reset();
    auto get_query_objectiv = sym<GetQueryObjectivFn>(gl, "glGetQueryObjectiv");
    int signed_result = -1;
    get_query_objectiv(1, 0x8866 /*GL_QUERY_RESULT*/, &signed_result);
    check(signed_result == static_cast<int>(*fake_query_result),
          "glGetQueryObjectiv answered from glGetQueryObjectuiv");

    fake_reset();
    auto get_vertex_attrib_dv = sym<GetVertexAttribdvFn>(gl, "glGetVertexAttribdv");
    double attrib_dv[4] = {0.0, 0.0, 0.0, 0.0};
    get_vertex_attrib_dv(0, 0x8626 /*GL_CURRENT_VERTEX_ATTRIB*/, attrib_dv);
    check(attrib_dv[0] == 1.5 && attrib_dv[3] == 4.5, "glGetVertexAttribdv widened the float form");
    get_vertex_attrib_dv(0, 0x8623 /*GL_VERTEX_ATTRIB_ARRAY_SIZE*/, attrib_dv);
    check(attrib_dv[0] == 4.0, "glGetVertexAttribdv used the integer form for array state");

    fake_reset();
    auto get_active_uniform_name = sym<GetActiveUniformNameFn>(gl, "glGetActiveUniformName");
    char uniform_name[32];
    int name_length = 0;
    get_active_uniform_name(1, 0, static_cast<int>(sizeof(uniform_name)), &name_length, uniform_name);
    check(strcmp(uniform_name, "u_MockUniform[0]") == 0 && name_length == 16,
          "glGetActiveUniformName answered through glGetActiveUniform", uniform_name);

    fake_reset();
    auto framebuffer_texture_3d = sym<FramebufferTexture3DFn>(gl, "glFramebufferTexture3D");
    framebuffer_texture_3d(0x8D40 /*GL_FRAMEBUFFER*/, 0x8CE0 /*GL_COLOR_ATTACHMENT0*/,
                           0x806F /*GL_TEXTURE_3D*/, 1, 0, 5);
    check(*fake_framebuffer_layer == 5, "glFramebufferTexture3D became a texture layer");
    unsigned int missing_before_3d = 0;
    unsigned int distinct_before_3d = 0;
    missing_stats(&missing_before_3d, &distinct_before_3d);
    *fake_framebuffer_layer = -1;
    framebuffer_texture_3d(0x8D40, 0x8CE0, 0x0DE0 /*GL_TEXTURE_1D*/, 1, 0, 5);
    unsigned int missing_after_3d = 0;
    unsigned int distinct_after_3d = 0;
    missing_stats(&missing_after_3d, &distinct_after_3d);
    check(missing_after_3d == missing_before_3d + 1 && *fake_framebuffer_layer == -1,
          "glFramebufferTexture3D on a 1D texture degrades instead of lying");

    /* The two fixed-function leftovers: the GLES convention is a no-op, any
     * other request is reported rather than silently ignored. */
    auto primitive_restart_index = sym<PrimitiveRestartIndexFn>(gl, "glPrimitiveRestartIndex");
    auto provoking_vertex = sym<ProvokingVertexFn>(gl, "glProvokingVertex");
    unsigned int missing_before_ff = 0;
    unsigned int distinct_before_ff = 0;
    missing_stats(&missing_before_ff, &distinct_before_ff);
    primitive_restart_index(0xFFFFFFFFu);
    provoking_vertex(0x8E4F /*GL_LAST_VERTEX_CONVENTION*/);
    unsigned int missing_after_ff = 0;
    unsigned int distinct_after_ff = 0;
    missing_stats(&missing_after_ff, &distinct_after_ff);
    check(missing_after_ff == missing_before_ff,
          "the GLES conventions are accepted without a degrade report");
    primitive_restart_index(0x1234u);
    provoking_vertex(0x8E4C /*GL_FIRST_VERTEX_CONVENTION*/);
    missing_stats(&missing_after_ff, &distinct_after_ff);
    check(missing_after_ff == missing_before_ff + 2,
          "a different restart index and first-vertex convention are reported");

    /* EXT twins the fake provider does not export: the emulation must answer
     * with a safe zero instead of calling through a NULL pointer. */
    auto query_counter = sym<QueryCounterFn>(gl, "glQueryCounter");
    auto get_query_object_i64v = sym<GetQueryObjectI64vFn>(gl, "glGetQueryObjecti64v");
    query_counter(1, 0x8E28 /*GL_TIMESTAMP*/);
    long long i64_result = -1;
    get_query_object_i64v(1, 0x8866, &i64_result);
    check(i64_result == 0, "glGetQueryObjecti64v answered a safe zero without the EXT twin");

    printf("== classification covers every command ==\n");
    auto summary = sym<SummaryFn>(gl, "stratum_gl_summary");
    char summary_text[512];
    summary_text[0] = '\0';
    if (summary != nullptr) {
        summary(summary_text, static_cast<int>(sizeof(summary_text)));
    }
    check(strstr(summary_text, "69 emulated") != nullptr, "summary reports 69 emulated", summary_text);
    check(strstr(summary_text, "16 degraded") != nullptr, "summary reports 16 degraded", summary_text);
    check(strstr(summary_text, "344 commands") != nullptr, "summary still covers all 344 commands",
          summary_text);

    printf("== slow path accounting ==\n");
    unsigned int slow = 0;
    unsigned int total = 0;
    slow_stats(&slow, &total);
    check(slow > 0, "slow path counter advanced");
    check(slow <= total, "slow calls never exceed total calls");

    /* Per-call cost of the four classes, so the emulation work can be judged
     * against the frame budget instead of being taken on faith. Informational:
     * the numbers are printed, never asserted. */
    printf("== per-call cost (informational) ==\n");
    {
        const int iterations = 200000;
        struct timespec t0;
        struct timespec t1;
        auto measure = [](auto&& fn) {
            struct timespec a;
            struct timespec b;
            clock_gettime(CLOCK_MONOTONIC, &a);
            for (int i = 0; i < 200000; ++i) {
                fn(i);
            }
            clock_gettime(CLOCK_MONOTONIC, &b);
            return (double)((b.tv_sec - a.tv_sec) * 1000000000LL + (b.tv_nsec - a.tv_nsec)) /
                   200000.0;
        };
        auto clear = sym<void (*)(unsigned int)>(gl, "glClear");
        auto clear_depth = sym<void (*)(double)>(gl, "glClearDepth");
        auto attrib1d_cost = sym<void (*)(unsigned int, double)>(gl, "glVertexAttrib1d");
        auto logic_op = sym<void (*)(unsigned int)>(gl, "glLogicOp");
        const double direct_ns = measure([&](int i) { clear((unsigned int)(i & 1)); });
        const double shim_ns = measure([&](int i) { clear_depth((double)(i & 1)); });
        const double emul_ns = measure([&](int i) { attrib1d_cost(1, (double)(i & 1)); });
        const double degraded_ns = measure([&](int i) { logic_op((unsigned int)(i & 1)); });
        printf("  direct %.2f ns, shim %.2f ns, emulated %.2f ns, degraded %.2f ns\n", direct_ns,
               shim_ns, emul_ns, degraded_ns);
        (void)t0;
        (void)t1;
        (void)iterations;
    }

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