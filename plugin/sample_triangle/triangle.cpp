/* Sample Strata plugin: draws a triangle through the core's present path.
 *
 * This file is the reference for what a plugin may and may not do (ADR-0003,
 * ADR-0004, ADR-0013):
 *   - it exports exactly one symbol, stratum_plugin_query
 *   - it never creates a surface and never swaps; it asks the core to present
 *   - it draws with GLES 3.0, matching what the core's EGL sink binds
 *   - every failure path returns a stratum_status and logs, never aborts
 */
#include <GLES3/gl3.h>

#include <cstdio>
#include <cstring>

#include <strata/plugin.h>
#include <strata/strata.h>

namespace {

const char* kVertexShader = R"(#version 300 es
layout(location = 0) in vec2 a_position;
layout(location = 1) in vec3 a_color;
out vec3 v_color;
void main() {
    v_color = a_color;
    gl_Position = vec4(a_position, 0.0, 1.0);
}
)";

const char* kFragmentShader = R"(#version 300 es
precision mediump float;
in vec3 v_color;
out vec4 o_color;
void main() {
    o_color = vec4(v_color, 1.0);
}
)";

struct TriangleState {
    const stratum_host_api_v1* host = nullptr;
    GLuint program = 0;
    GLuint vao = 0;
    GLuint vbo = 0;
    int32_t width = 0;
    int32_t height = 0;
    uint64_t frames_drawn = 0;
    bool gl_ready = false;
};

TriangleState g_state;

void log_line(const char* message) {
    if (g_state.host != nullptr && g_state.host->log != nullptr) {
        g_state.host->log(g_state.host->host, STRATUM_LOG_INFO, message);
    }
}

GLuint compile(GLenum type, const char* source) {
    const GLuint shader = glCreateShader(type);
    if (shader == 0) {
        log_line("glCreateShader failed");
        return 0;
    }
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled != GL_TRUE) {
        char info[512] = {};
        glGetShaderInfoLog(shader, static_cast<GLsizei>(sizeof(info) - 1), nullptr, info);
        char message[640] = {};
        std::snprintf(message, sizeof(message), "shader compile failed: %s", info);
        log_line(message);
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

stratum_status plugin_init(void* self, const stratum_host_api_v1* host, const stratum_caps* caps) {
    auto* state = static_cast<TriangleState*>(self);
    if (state == nullptr || host == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    state->host = host;
    if (caps != nullptr) {
        char message[256] = {};
        std::snprintf(message, sizeof(message), "sample_triangle init: GLES %d.%d renderer=%s",
                      caps->gl_es_major, caps->gl_es_minor, caps->renderer);
        log_line(message);
        if (caps->gl_es_major < 3) {
            log_line("GLES 3.0 is required; degrading to nothing");
            return STRATUM_E_UNSUPPORTED;
        }
    }
    /* init runs on the host's calling thread, which has no EGL context current
     * (the core only binds one for draw_frame). Creating GL objects here would
     * crash the process, so every GL call waits for the first frame. */
    log_line("sample_triangle init: GL setup deferred to the first frame");
    return STRATUM_OK;
}

/* Creates the program and geometry once, on a thread that has the core's EGL
 * context current. Called from draw_frame only. */
stratum_status ensure_gl(TriangleState* state) {
    if (state->gl_ready) {
        return STRATUM_OK;
    }

    const GLuint vertex = compile(GL_VERTEX_SHADER, kVertexShader);
    if (vertex == 0) {
        return STRATUM_E_PLATFORM;
    }
    const GLuint fragment = compile(GL_FRAGMENT_SHADER, kFragmentShader);
    if (fragment == 0) {
        glDeleteShader(vertex);
        return STRATUM_E_PLATFORM;
    }
    state->program = glCreateProgram();
    if (state->program == 0) {
        log_line("glCreateProgram failed");
        glDeleteShader(vertex);
        glDeleteShader(fragment);
        return STRATUM_E_PLATFORM;
    }
    glAttachShader(state->program, vertex);
    glAttachShader(state->program, fragment);
    glLinkProgram(state->program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);

    GLint linked = GL_FALSE;
    glGetProgramiv(state->program, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE) {
        char info[512] = {};
        glGetProgramInfoLog(state->program, static_cast<GLsizei>(sizeof(info) - 1), nullptr, info);
        char message[640] = {};
        std::snprintf(message, sizeof(message), "program link failed: %s", info);
        log_line(message);
        glDeleteProgram(state->program);
        state->program = 0;
        return STRATUM_E_PLATFORM;
    }

    const GLfloat vertices[] = {
        0.0f,  0.7f,  1.0f, 0.35f, 0.25f,
        -0.6f, -0.6f, 0.25f, 0.85f, 0.45f,
        0.6f,  -0.6f, 0.35f, 0.45f, 1.0f,
    };
    glGenVertexArrays(1, &state->vao);
    glGenBuffers(1, &state->vbo);
    glBindVertexArray(state->vao);
    glBindBuffer(GL_ARRAY_BUFFER, state->vbo);
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(sizeof(vertices)), vertices,
                 GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat), nullptr);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 5 * sizeof(GLfloat),
                          reinterpret_cast<const void*>(2 * sizeof(GLfloat)));
    glBindVertexArray(0);
    state->gl_ready = true;
    return STRATUM_OK;
}

stratum_status plugin_resize(void* self, int32_t width, int32_t height) {
    auto* state = static_cast<TriangleState*>(self);
    if (state == nullptr || width <= 0 || height <= 0) {
        return STRATUM_E_INVALID_ARG;
    }
    state->width = width;
    state->height = height;
    return STRATUM_OK;
}

stratum_status plugin_draw_frame(void* self, const stratum_frame_info* info) {
    auto* state = static_cast<TriangleState*>(self);
    if (state == nullptr || info == nullptr || state->host == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    if (!state->gl_ready) {
        const stratum_status setup = ensure_gl(state);
        if (setup != STRATUM_OK) {
            return setup;
        }
    }

    glViewport(0, 0, info->width, info->height);
    glClearColor(0.06f, 0.13f, 0.22f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);

    glUseProgram(state->program);
    glBindVertexArray(state->vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);

    ++state->frames_drawn;

    /* The only way a plugin may get a frame on screen. The core swaps; a plugin
     * that swapped here would be rejected at load (ADR-0003). */
    const stratum_status status = state->host->present_request(state->host->host, info->frame_id, 0);
    if (status != STRATUM_OK && status != STRATUM_E_UNSUPPORTED) {
        char message[160] = {};
        std::snprintf(message, sizeof(message), "present_request(frame %llu) -> %d",
                      static_cast<unsigned long long>(info->frame_id), static_cast<int>(status));
        log_line(message);
    }
    return STRATUM_OK;
}

void plugin_shutdown(void* self) {
    auto* state = static_cast<TriangleState*>(self);
    if (state == nullptr) {
        return;
    }
    /* shutdown also runs without an EGL context current, so the GL objects are
     * released with the context itself instead of being deleted here. */
    state->vbo = 0;
    state->vao = 0;
    state->program = 0;
    state->gl_ready = false;
    char message[128] = {};
    std::snprintf(message, sizeof(message), "sample_triangle shutdown after %llu frames",
                  static_cast<unsigned long long>(state->frames_drawn));
    log_line(message);
    state->host = nullptr;
}

const char* const kCapsRequired[] = {"present.egl", "gl.es3.0"};
const char* const kCapsOptional[] = {"gl.ext.GL_OES_vertex_array_object", "adpf"};

stratum_status query(uint32_t host_major, uint32_t host_minor,
                     const stratum_plugin_desc** out_desc,
                     const stratum_plugin_api_v1** out_api) {
    if (out_desc == nullptr || out_api == nullptr) {
        return STRATUM_E_INVALID_ARG;
    }
    (void)host_minor;
    if (host_major != STRATA_PLUGIN_ABI_MAJOR) {
        return STRATUM_E_ABI_MISMATCH;
    }

    static const stratum_plugin_desc desc = {
        sizeof(stratum_plugin_desc),
        "com.strata.core.sample.triangle",
        "Sample Triangle",
        {1, 0, 0},
        {STRATA_PLUGIN_ABI_MAJOR, STRATA_PLUGIN_ABI_MINOR, STRATA_PLUGIN_ABI_PATCH},
        STRATUM_PLUGIN_KIND_GRAPHICS,
        STRATUM_SINK_EGL,
        kCapsRequired,
        static_cast<uint32_t>(sizeof(kCapsRequired) / sizeof(kCapsRequired[0])),
        kCapsOptional,
        static_cast<uint32_t>(sizeof(kCapsOptional) / sizeof(kCapsOptional[0])),
    };
    static const stratum_plugin_api_v1 api = {
        sizeof(stratum_plugin_api_v1),
        &g_state,
        &plugin_init,
        &plugin_resize,
        &plugin_draw_frame,
        &plugin_shutdown,
    };
    *out_desc = &desc;
    *out_api = &api;
    return STRATUM_OK;
}

}  // namespace

extern "C" __attribute__((visibility("default"))) stratum_status stratum_plugin_query(
    uint32_t host_major, uint32_t host_minor, const stratum_plugin_desc** out_desc,
    const stratum_plugin_api_v1** out_api) {
    return query(host_major, host_minor, out_desc, out_api);
}
