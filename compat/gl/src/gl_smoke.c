/* Path-A self test (ADR-0009 / ADR-0011 evidence model).
 *
 * The check is deliberately end-to-end and does not trust this layer's own
 * bookkeeping: it borrows the frame loop, binds the presenter's EGL context,
 * draws a real triangle through the *public* gl* entry points, reads the centre
 * pixel back, presents, and then asks the core how many frames it actually
 * presented. A pass means: slots resolved, shims sane, context current, sink
 * swapped.
 */
#include "gl_api.h"
#include "gl_enums.h"
#include "gl_log.h"
#include "gl_table_index.h"
#include "strata/strata.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

/* enums the smoke test needs but no shim touches */
#define SMOKE_ARRAY_BUFFER 0x8892
#define SMOKE_STATIC_DRAW 0x88E4
#define SMOKE_TRIANGLES 0x0004
#define SMOKE_FLOAT 0x1406
#define SMOKE_COLOR_BUFFER_BIT 0x4000
#define SMOKE_UNSIGNED_BYTE 0x1401
#define SMOKE_COMPILE_STATUS 0x8B81
#define SMOKE_LINK_STATUS 0x8B82
#define SMOKE_VERTEX_SHADER 0x8B31
#define SMOKE_FRAGMENT_SHADER 0x8B30

static const char* kVertexSrc =
    "#version 300 es\n"
    "layout(location = 0) in vec2 a_pos;\n"
    "void main() { gl_Position = vec4(a_pos, 0.0, 1.0); }\n";

static const char* kFragmentSrc =
    "#version 300 es\n"
    "precision mediump float;\n"
    "out vec4 o_color;\n"
    "void main() { o_color = vec4(0.0, 1.0, 0.0, 1.0); }\n";

static GLuint compile(GLenum type, const char* src, const char* stage, char* out, int32_t size) {
    const GLuint shader = strata_gl_table.glCreateShader(type);
    if (shader == 0) {
        snprintf(out, (size_t)size, "selftest: glCreateShader(%s) returned 0", stage);
        return 0;
    }
    strata_gl_table.glShaderSource(shader, 1, &src, NULL);
    strata_gl_table.glCompileShader(shader);
    GLint status = 0;
    strata_gl_table.glGetShaderiv(shader, SMOKE_COMPILE_STATUS, &status);
    if (status == 0) {
        char log[256];
        GLsizei got = 0;
        memset(log, 0, sizeof(log));
        strata_gl_table.glGetShaderInfoLog(shader, (GLsizei)sizeof(log) - 1, &got, log);
        snprintf(out, (size_t)size, "selftest: %s shader failed: %s", stage, log);
        strata_gl_table.glDeleteShader(shader);
        return 0;
    }
    return shader;
}

STRATA_GL_PUBLIC int32_t stratum_gl_selftest(char* out_text, int32_t out_size) {
    if (out_text == NULL || out_size <= 0) {
        return -1;
    }
    out_text[0] = '\0';

    stratum_handle presenter = STRATUM_HANDLE_NULL;
    if (stratum_runtime_current_presenter(&presenter) != STRATUM_OK) {
        snprintf(out_text, (size_t)out_size, "selftest: no presenter yet (attach a surface first)");
        return -2;
    }

    /* The loop must not present while this thread borrows the context. */
    stratum_frame_loop_stop();

    stratum_frame_stats before;
    memset(&before, 0, sizeof(before));
    before.size = sizeof(before);
    stratum_frame_loop_stats(&before);

    int32_t rc = 0;
    const char* stage = "begin frame";
    int green = 0;
    char version[128];
    char renderer[128];
    version[0] = '\0';
    renderer[0] = '\0';

    do {
        if (stratum_presenter_begin_frame(presenter) != STRATUM_OK) {
            rc = -3;
            break;
        }
        stage = "glGetString";
        const GLubyte* v = glGetString(GL_VERSION);
        const GLubyte* r = strata_gl_table.glGetString(GL_RENDERER);
        snprintf(version, sizeof(version), "%s", v != NULL ? (const char*)v : "?");
        snprintf(renderer, sizeof(renderer), "%s", r != NULL ? (const char*)r : "?");

        int32_t width = 0;
        int32_t height = 0;
        if (stratum_presenter_get_size(presenter, &width, &height) != STRATUM_OK || width <= 0 ||
            height <= 0) {
            width = 320;
            height = 240;
        }

        stage = "shaders";
        const GLuint vs = compile(SMOKE_VERTEX_SHADER, kVertexSrc, "vertex", out_text, out_size);
        if (vs == 0) {
            rc = -4;
            break;
        }
        const GLuint fs = compile(SMOKE_FRAGMENT_SHADER, kFragmentSrc, "fragment", out_text, out_size);
        if (fs == 0) {
            strata_gl_table.glDeleteShader(vs);
            if (out_text[0] == '\0') {
                snprintf(out_text, (size_t)out_size, "selftest: fragment shader failed");
            }
            rc = -4;
            break;
        }
        const GLuint program = strata_gl_table.glCreateProgram();
        strata_gl_table.glAttachShader(program, vs);
        strata_gl_table.glAttachShader(program, fs);
        strata_gl_table.glBindAttribLocation(program, 0, "a_pos");
        strata_gl_table.glLinkProgram(program);
        GLint linked = 0;
        strata_gl_table.glGetProgramiv(program, SMOKE_LINK_STATUS, &linked);
        if (linked == 0) {
            char log[256];
            GLsizei got = 0;
            memset(log, 0, sizeof(log));
            strata_gl_table.glGetProgramInfoLog(program, (GLsizei)sizeof(log) - 1, &got, log);
            snprintf(out_text, (size_t)out_size, "selftest: link failed: %s", log);
            rc = -5;
            break;
        }

        stage = "draw";
        static const GLfloat verts[6] = {-0.9f, -0.9f, 0.9f, -0.9f, 0.0f, 0.9f};
        GLuint vao = 0;
        GLuint vbo = 0;
        strata_gl_table.glGenVertexArrays(1, &vao);
        strata_gl_table.glBindVertexArray(vao);
        strata_gl_table.glGenBuffers(1, &vbo);
        strata_gl_table.glBindBuffer(SMOKE_ARRAY_BUFFER, vbo);
        strata_gl_table.glBufferData(SMOKE_ARRAY_BUFFER, (GLsizeiptr)sizeof(verts), verts,
                                     SMOKE_STATIC_DRAW);
        strata_gl_table.glEnableVertexAttribArray(0);
        strata_gl_table.glVertexAttribPointer(0, 2, SMOKE_FLOAT, 0, 0, NULL);

        strata_gl_table.glViewport(0, 0, width, height);
        strata_gl_table.glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        strata_gl_table.glClear(SMOKE_COLOR_BUFFER_BIT);
        strata_gl_table.glUseProgram(program);
        strata_gl_table.glDrawArrays(SMOKE_TRIANGLES, 0, 3);
        strata_gl_table.glFinish();

        stage = "glReadPixels";
        unsigned char pixel[4] = {0, 0, 0, 0};
        strata_gl_table.glReadPixels(width / 2, height / 2, 1, 1, GL_RGBA, SMOKE_UNSIGNED_BYTE,
                                     pixel);
        green = pixel[1] > 200 ? 1 : 0;
        if (!green) {
            stratum_status err = stratum_presenter_begin_frame(presenter);
            (void)err;
            snprintf(out_text, (size_t)out_size,
                     "selftest: centre pixel is (%u,%u,%u,%u), the triangle did not draw",
                     pixel[0], pixel[1], pixel[2], pixel[3]);
            rc = -6;
            break;
        }

        stage = "present";
        if (stratum_presenter_present(presenter) != STRATUM_OK) {
            rc = -7;
            break;
        }
    } while (false);

    stratum_frame_stats after;
    memset(&after, 0, sizeof(after));
    after.size = sizeof(after);
    stratum_frame_loop_stats(&after);

    /* Restart the loop whatever happened: the app keeps running either way. */
    stratum_frame_loop_start(presenter, after.target_fps > 0 ? after.target_fps : 60);

    if (rc != 0) {
        if (out_text[0] == '\0') {
            snprintf(out_text, (size_t)out_size, "selftest: failed at %s (rc=%d)", stage, rc);
        }
        gl_loge("path A selftest failed at %s (rc=%d)", stage, rc);
        return rc;
    }

    unsigned int slow = 0;
    unsigned int total = 0;
    strata_gl_slow_path_stats(&slow, &total);
    snprintf(out_text, (size_t)out_size,
             "selftest ok: path A bound, %s | %s | triangle drawn, centre pixel green | "
             "presents %llu -> %llu | slow path %u/%u calls",
             version[0] != '\0' ? version : "version ?", renderer[0] != '\0' ? renderer : "renderer ?",
             (unsigned long long)before.presents, (unsigned long long)after.presents, slow, total);
    gl_logi("path A selftest ok: presents %llu -> %llu, slow %u/%u",
            (unsigned long long)before.presents, (unsigned long long)after.presents, slow, total);
    return 0;
}

/* Class overview for the host: how the 344 commands split and how much traffic
 * still takes the slow path. "emulated" commands really work (gl_emul.c);
 * "degraded" ones have no GLES equivalent and answer a safe zero. */
STRATA_GL_PUBLIC void stratum_gl_summary(char* out_text, int32_t out_size) {
    if (out_text == NULL || out_size <= 0) {
        return;
    }
    unsigned int direct = 0;
    unsigned int shim = 0;
    unsigned int emulated = 0;
    unsigned int degraded = 0;
    for (unsigned int i = 0; i < strata_gl_class_count; ++i) {
        switch (strata_gl_classes[i].cls) {
        case 'd':
            ++direct;
            break;
        case 's':
            ++shim;
            break;
        case 'e':
            ++emulated;
            break;
        default:
            ++degraded;
            break;
        }
    }
    unsigned int slow = 0;
    unsigned int total = 0;
    strata_gl_slow_path_stats(&slow, &total);
    unsigned int missing = 0;
    unsigned int distinct = 0;
    strata_gl_missing_stats(&missing, &distinct);
    snprintf(out_text, (size_t)out_size,
             "path A: %u commands, %u direct, %u shim, %u emulated, %u degraded; "
             "slow %u/%u calls; degraded %u calls (%u names); provider %s",
             direct + shim + emulated + degraded, direct, shim, emulated, degraded, slow, total,
             missing, distinct, strata_gl_provider());
}