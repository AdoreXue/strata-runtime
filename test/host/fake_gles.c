/* A stand-in GLES 3.2 provider for the host tests. It exports a realistic
 * subset of the real entry points and records what the path-A layer asked it to
 * do, so the tests can assert the shims rewrote arguments instead of trusting
 * the layer's own logs. */
#include <stddef.h>
#include <string.h>

typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef unsigned int GLbitfield;
typedef int GLint;
typedef unsigned int GLuint;
typedef int GLsizei;
typedef float GLfloat;
typedef char GLchar;
typedef long GLintptr;
typedef long GLsizeiptr;

#define FAKE_MAX 32
typedef struct FakeCall {
    const char* name;
    int count;
} FakeCall;
static FakeCall g_calls[FAKE_MAX];
static int g_call_kinds;

/* last arguments of interest */
float fake_clear_depth = -1.0f;
/* generic vertex attribute state the emulations write */
float fake_attrib[4] = {0.0f, 0.0f, 0.0f, 0.0f};
int fake_attrib_i[4] = {0, 0, 0, 0};
unsigned int fake_attrib_index = 0xFFFFFFFFu;
int fake_attrib_calls = 0;
/* draw aggregation, so the multi-draw loop is observable as a command count */
int fake_draw_calls = 0;
int fake_draw_vertices = 0;
/* the remaining widened calls */
int fake_pixel_store = -1;
int fake_framebuffer_layer = -1;
unsigned int fake_query_result = 7u;
char fake_uniform_name[64] = "";
float fake_line_width = -1.0f;
GLint fake_tex_internal = -1;
GLenum fake_tex_format = 0;
GLbitfield fake_map_bits = 0;
static unsigned char g_pixel[4] = {0, 255, 0, 255};

static void rec(const char* name) {
    for (int i = 0; i < g_call_kinds; ++i) {
        if (g_calls[i].name == name) {
            ++g_calls[i].count;
            return;
        }
    }
    if (g_call_kinds < FAKE_MAX) {
        g_calls[g_call_kinds].name = name;
        g_calls[g_call_kinds].count = 1;
        ++g_call_kinds;
    }
}

int fake_call_count(const char* name) {
    for (int i = 0; i < g_call_kinds; ++i) {
        if (strcmp(g_calls[i].name, name) == 0) {
            return g_calls[i].count;
        }
    }
    return 0;
}

int fake_call_kinds(void) { return g_call_kinds; }

void fake_reset(void) {
    g_call_kinds = 0;
    memset(g_calls, 0, sizeof(g_calls));
    fake_clear_depth = -1.0f;
    fake_line_width = -1.0f;
    fake_tex_internal = -1;
    fake_tex_format = 0;
    fake_map_bits = 0;
    fake_attrib[0] = fake_attrib[1] = fake_attrib[2] = fake_attrib[3] = 0.0f;
    fake_attrib_i[0] = fake_attrib_i[1] = fake_attrib_i[2] = fake_attrib_i[3] = 0;
    fake_attrib_index = 0xFFFFFFFFu;
    fake_attrib_calls = 0;
    fake_draw_calls = 0;
    fake_draw_vertices = 0;
    fake_pixel_store = -1;
    fake_framebuffer_layer = -1;
    fake_query_result = 7u;
    fake_uniform_name[0] = '\0';
}

const char* fake_version_string(void) { return "OpenGL ES 3.2 FAKE (build 1)"; }

/* ---- the subset ------------------------------------------------------- */

const unsigned char* glGetString(GLenum name) {
    rec("glGetString");
    switch (name) {
    case 0x1F02:
        return (const unsigned char*)fake_version_string();
    case 0x1F01:
        return (const unsigned char*)"FakeGPU 9000";
    case 0x1F00:
        return (const unsigned char*)"Fake Vendor";
    case 0x8B8C:
        return (const unsigned char*)"OpenGL ES GLSL ES 3.20 FAKE";
    default:
        return (const unsigned char*)"GL_EXT_fake";
    }
}

void glGetIntegerv(GLenum pname, GLint* out) {
    rec("glGetIntegerv");
    if (out == NULL) {
        return;
    }
    switch (pname) {
    case 0x0D33:
        out[0] = 4096;
        return;
    case 0x0BA2:
        out[0] = 0;
        out[1] = 0;
        out[2] = 1080;
        out[3] = 2400;
        return;
    case 0x0D55:
    case 0x0D56:
    case 0x0D57:
        out[0] = 24; /* deliberately "wrong" so a shim rewriting it is visible */
        return;
    default:
        out[0] = 0;
        return;
    }
}

void glGetFloatv(GLenum pname, GLfloat* out) {
    rec("glGetFloatv");
    if (out == NULL) {
        return;
    }
    if (pname == 0x0B22) { /* GL_ALIASED_LINE_WIDTH_RANGE */
        out[0] = 1.0f;
        out[1] = 1.0f;
        return;
    }
    out[0] = 0.0f;
}

void glClearDepthf(GLfloat depth) {
    rec("glClearDepthf");
    fake_clear_depth = depth;
}

void glDepthRangef(GLfloat a, GLfloat b) {
    rec("glDepthRangef");
    (void)a;
    (void)b;
}

void glLineWidth(GLfloat width) {
    rec("glLineWidth");
    fake_line_width = width;
}

void glGetTexLevelParameteriv(GLenum target, GLint level, GLenum pname, GLint* out) {
    rec("glGetTexLevelParameteriv");
    (void)target;
    (void)level;
    if (out == NULL) {
        return;
    }
    out[0] = pname == 0x1000 ? 4 : (pname == 0x1001 ? 4 : 8);
}

void glGetBufferParameteriv(GLenum target, GLenum pname, GLint* out) {
    rec("glGetBufferParameteriv");
    (void)target;
    (void)pname;
    if (out != NULL) {
        out[0] = 256;
    }
}

void* glMapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access) {
    static unsigned char scratch[256];
    rec("glMapBufferRange");
    (void)target;
    (void)offset;
    (void)length;
    fake_map_bits = access;
    return scratch;
}

void glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei w, GLsizei h, GLint border,
                  GLenum format, GLenum type, const void* pixels) {
    rec("glTexImage2D");
    (void)target;
    (void)level;
    (void)w;
    (void)h;
    (void)border;
    (void)type;
    (void)pixels;
    fake_tex_internal = internalformat;
    fake_tex_format = format;
}

/* shader / program plumbing: always succeeds so the smoke test can run */
GLuint glCreateShader(GLenum type) {
    rec("glCreateShader");
    return type == 0x8B31 ? 1u : 2u;
}
void glShaderSource(GLuint shader, GLsizei count, const GLchar* const* src, const GLint* len) {
    rec("glShaderSource");
    (void)shader;
    (void)count;
    (void)src;
    (void)len;
}
void glCompileShader(GLuint shader) {
    rec("glCompileShader");
    (void)shader;
}
void glGetShaderiv(GLuint shader, GLenum pname, GLint* out) {
    rec("glGetShaderiv");
    (void)shader;
    (void)pname;
    if (out != NULL) {
        out[0] = 1;
    }
}
void glGetShaderInfoLog(GLuint shader, GLsizei max_len, GLsizei* len, GLchar* log) {
    rec("glGetShaderInfoLog");
    (void)shader;
    if (len != NULL) {
        *len = 0;
    }
    if (log != NULL && max_len > 0) {
        log[0] = '\0';
    }
}
void glDeleteShader(GLuint shader) {
    rec("glDeleteShader");
    (void)shader;
}
GLuint glCreateProgram(void) {
    rec("glCreateProgram");
    return 3u;
}
void glAttachShader(GLuint program, GLuint shader) {
    rec("glAttachShader");
    (void)program;
    (void)shader;
}
void glBindAttribLocation(GLuint program, GLuint index, const GLchar* name) {
    rec("glBindAttribLocation");
    (void)program;
    (void)index;
    (void)name;
}
void glLinkProgram(GLuint program) {
    rec("glLinkProgram");
    (void)program;
}
void glGetProgramiv(GLuint program, GLenum pname, GLint* out) {
    rec("glGetProgramiv");
    (void)program;
    (void)pname;
    if (out != NULL) {
        out[0] = 1;
    }
}
void glGetProgramInfoLog(GLuint program, GLsizei max_len, GLsizei* len, GLchar* log) {
    rec("glGetProgramInfoLog");
    (void)program;
    if (len != NULL) {
        *len = 0;
    }
    if (log != NULL && max_len > 0) {
        log[0] = '\0';
    }
}
void glUseProgram(GLuint program) {
    rec("glUseProgram");
    (void)program;
}
void glGenVertexArrays(GLsizei n, GLuint* out) {
    rec("glGenVertexArrays");
    for (GLsizei i = 0; i < n; ++i) {
        out[i] = 10u + (GLuint)i;
    }
}
void glBindVertexArray(GLuint vao) {
    rec("glBindVertexArray");
    (void)vao;
}
void glGenBuffers(GLsizei n, GLuint* out) {
    rec("glGenBuffers");
    for (GLsizei i = 0; i < n; ++i) {
        out[i] = 20u + (GLuint)i;
    }
}
void glBindBuffer(GLenum target, GLuint buffer) {
    rec("glBindBuffer");
    (void)target;
    (void)buffer;
}
void glBufferData(GLenum target, GLsizeiptr size, const void* data, GLenum usage) {
    rec("glBufferData");
    (void)target;
    (void)size;
    (void)data;
    (void)usage;
}
void glEnableVertexAttribArray(GLuint index) {
    rec("glEnableVertexAttribArray");
    (void)index;
}
void glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride,
                           const void* pointer) {
    rec("glVertexAttribPointer");
    (void)index;
    (void)size;
    (void)type;
    (void)normalized;
    (void)stride;
    (void)pointer;
}
void glViewport(GLint x, GLint y, GLsizei w, GLsizei h) {
    rec("glViewport");
    (void)x;
    (void)y;
    (void)w;
    (void)h;
}
void glClearColor(GLfloat r, GLfloat g, GLfloat b, GLfloat a) {
    rec("glClearColor");
    (void)r;
    (void)g;
    (void)b;
    (void)a;
}
void glClear(GLbitfield mask) {
    rec("glClear");
    (void)mask;
}
void glDrawArrays(GLenum mode, GLint first, GLsizei count) {
    rec("glDrawArrays");
    (void)mode;
    (void)first;
    ++fake_draw_calls;
    fake_draw_vertices += count;
}

/* ---- entry points the emulations in gl_emul.c forward to ----------------- */

void glVertexAttrib4f(GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w) {
    rec("glVertexAttrib4f");
    fake_attrib_index = index;
    fake_attrib[0] = x;
    fake_attrib[1] = y;
    fake_attrib[2] = z;
    fake_attrib[3] = w;
    ++fake_attrib_calls;
}

void glVertexAttrib4fv(GLuint index, const GLfloat* v) {
    rec("glVertexAttrib4fv");
    if (v == NULL) {
        return;
    }
    glVertexAttrib4f(index, v[0], v[1], v[2], v[3]);
}

void glVertexAttribI4i(GLuint index, GLint x, GLint y, GLint z, GLint w) {
    rec("glVertexAttribI4i");
    fake_attrib_index = index;
    fake_attrib_i[0] = x;
    fake_attrib_i[1] = y;
    fake_attrib_i[2] = z;
    fake_attrib_i[3] = w;
    ++fake_attrib_calls;
}

void glVertexAttribI4ui(GLuint index, GLuint x, GLuint y, GLuint z, GLuint w) {
    rec("glVertexAttribI4ui");
    fake_attrib_index = index;
    fake_attrib_i[0] = (int)x;
    fake_attrib_i[1] = (int)y;
    fake_attrib_i[2] = (int)z;
    fake_attrib_i[3] = (int)w;
    ++fake_attrib_calls;
}

void glVertexAttribI4iv(GLuint index, const GLint* v) {
    rec("glVertexAttribI4iv");
    if (v == NULL) {
        return;
    }
    glVertexAttribI4i(index, v[0], v[1], v[2], v[3]);
}

void glVertexAttribI4uiv(GLuint index, const GLuint* v) {
    rec("glVertexAttribI4uiv");
    if (v == NULL) {
        return;
    }
    glVertexAttribI4ui(index, v[0], v[1], v[2], v[3]);
}

void glDrawElements(GLenum mode, GLsizei count, GLenum type, const void* indices) {
    rec("glDrawElements");
    (void)mode;
    (void)type;
    (void)indices;
    ++fake_draw_calls;
    fake_draw_vertices += count;
}

void glDrawElementsBaseVertex(GLenum mode, GLsizei count, GLenum type, const void* indices,
                             GLint basevertex) {
    rec("glDrawElementsBaseVertex");
    (void)mode;
    (void)type;
    (void)indices;
    (void)basevertex;
    ++fake_draw_calls;
    fake_draw_vertices += count;
}

GLboolean glUnmapBuffer(GLenum target) {
    rec("glUnmapBuffer");
    (void)target;
    return 1;
}

void glGetVertexAttribfv(GLuint index, GLenum pname, GLfloat* out) {
    rec("glGetVertexAttribfv");
    (void)index;
    if (out == NULL) {
        return;
    }
    /* GL_CURRENT_VERTEX_ATTRIB (0x8626) is the four-component one */
    if (pname == 0x8626) {
        out[0] = 1.5f;
        out[1] = 2.5f;
        out[2] = 3.5f;
        out[3] = 4.5f;
        return;
    }
    out[0] = 0.0f;
}

void glGetVertexAttribiv(GLuint index, GLenum pname, GLint* out) {
    rec("glGetVertexAttribiv");
    (void)index;
    if (out != NULL) {
        out[0] = pname == 0x8623 ? 4 : 0;
    }
}

void glPixelStorei(GLenum pname, GLint param) {
    rec("glPixelStorei");
    (void)pname;
    fake_pixel_store = param;
}

void glGetQueryObjectuiv(GLuint id, GLenum pname, GLuint* out) {
    rec("glGetQueryObjectuiv");
    (void)id;
    (void)pname;
    if (out != NULL) {
        *out = fake_query_result;
    }
}

void glGetActiveUniform(GLuint program, GLuint index, GLsizei bufSize, GLsizei* length,
                        GLint* size, GLenum* type, GLchar* name) {
    rec("glGetActiveUniform");
    (void)program;
    (void)index;
    if (size != NULL) {
        *size = 1;
    }
    if (type != NULL) {
        *type = 0x8B50; /* GL_FLOAT_VEC4 */
    }
    if (name != NULL && bufSize > 0) {
        const char* full = "u_MockUniform[0]";
        GLsizei n = 0;
        while (full[n] != '\0' && n + 1 < bufSize) {
            name[n] = (GLchar)full[n];
            ++n;
        }
        name[n] = '\0';
        if (length != NULL) {
            *length = n;
        }
    }
}

void glFramebufferTextureLayer(GLenum target, GLenum attachment, GLuint texture, GLint level,
                              GLint layer) {
    rec("glFramebufferTextureLayer");
    (void)target;
    (void)attachment;
    (void)texture;
    (void)level;
    fake_framebuffer_layer = layer;
}
void glFinish(void) { rec("glFinish"); }
void glReadPixels(GLint x, GLint y, GLsizei w, GLsizei h, GLenum format, GLenum type, void* pixels) {
    rec("glReadPixels");
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    (void)format;
    (void)type;
    if (pixels != NULL) {
        memcpy(pixels, g_pixel, sizeof(g_pixel));
    }
}
void fake_set_pixel(unsigned char r, unsigned char g, unsigned char b, unsigned char a) {
    g_pixel[0] = r;
    g_pixel[1] = g;
    g_pixel[2] = b;
    g_pixel[3] = a;
}
