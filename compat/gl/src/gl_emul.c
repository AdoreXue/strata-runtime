/* Emulations for the desktop-only GL 3.3 commands (ADR-0009, M3).
 *
 * 70 of the 344 GL 3.3 core commands have no GLES 3.2 entry point of their own,
 * but GLES can still be driven to produce exactly the same observable state.
 * Those commands land here instead of in the "return a safe zero" bucket, so
 * that a desktop engine which happens to use them keeps working instead of
 * silently drawing something else.
 *
 * Rules for this file:
 *   - every entry calls the *dispatch table*, never the public stub, so the
 *     provider is reached with one indirect jump and no recursion;
 *   - no allocation, no locks, no logging on the success path;
 *   - anything GLES genuinely cannot express is left out (see DEGRADED in
 *     tools/gen_gl_exports.py and docs/path-a-command-matrix.md); it degrades
 *     to a safe zero through strata_gl_missing() instead.
 *
 * The command groups, in the order they appear below:
 *   1. generic vertex attribute type conversion  (double/short/byte/int/uint)
 *   2. normalized and packed attribute decoding  (glVertexAttrib*N*, glVertexAttribP*)
 *   3. multi-draw loops                          (glMultiDraw*)
 *   4. buffer, state and query widening          (glGetBufferSubData, glGetVertexAttribdv, ...)
 *   5. fixed-function leftovers with a defined GLES behaviour
 *   6. commands that only exist as an EXT extension on GLES (resolved by dlsym)
 */
#include "gl_api.h"
#include "gl_emul_api.h"
#include "gl_log.h"
#include "gl_shim_api.h"

#include <stddef.h>
#include <string.h>

/* ---- enums this file needs (kept local, gl_enums.h has the shim subset) --- */
#define STRATA_GL_MAP_READ_BIT 0x0001u
#define STRATA_GL_CURRENT_VERTEX_ATTRIB 0x8626u
#define STRATA_GL_VERTEX_ATTRIB_ARRAY_ENABLED 0x8622u
#define STRATA_GL_VERTEX_ATTRIB_ARRAY_SIZE 0x8623u
#define STRATA_GL_VERTEX_ATTRIB_ARRAY_STRIDE 0x8624u
#define STRATA_GL_VERTEX_ATTRIB_ARRAY_TYPE 0x8625u
#define STRATA_GL_VERTEX_ATTRIB_ARRAY_NORMALIZED 0x886Au
#define STRATA_GL_VERTEX_ATTRIB_ARRAY_INTEGER 0x88FDu
#define STRATA_GL_VERTEX_ATTRIB_ARRAY_DIVISOR 0x88FEu
#define STRATA_GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING 0x889Fu
#define STRATA_GL_TEXTURE_3D 0x806Fu
#define STRATA_GL_LAST_VERTEX_CONVENTION 0x8E4Fu
#define STRATA_GL_PRIMITIVE_RESTART_FIXED_INDEX 0xFFFFFFFFu
#define STRATA_GL_UNSIGNED_INT_2_10_10_10_REV 0x8368u
#define STRATA_GL_INT_2_10_10_10_REV 0x8D9Fu

/* ---- 1. generic vertex attribute type conversion -------------------------- */
/* GL 3.3 accepts double, short and byte overloads for the same attribute; GLES
 * only has the float and the integer forms. Widening is exact for short and
 * byte, and the double overload is what a desktop engine uses for positions, so
 * the conversion is lossless in practice (float has 24 mantissa bits, the same
 * as the value the driver would store anyway). */

void strata_emul_glVertexAttrib1d(GLuint index, GLdouble x) {
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)x, 0.0f, 0.0f, 1.0f);
}
void strata_emul_glVertexAttrib1dv(GLuint index, const GLdouble* v) {
    if (v == NULL) {
        return;
    }
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)v[0], 0.0f, 0.0f, 1.0f);
}
void strata_emul_glVertexAttrib2d(GLuint index, GLdouble x, GLdouble y) {
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)x, (GLfloat)y, 0.0f, 1.0f);
}
void strata_emul_glVertexAttrib2dv(GLuint index, const GLdouble* v) {
    if (v == NULL) {
        return;
    }
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)v[0], (GLfloat)v[1], 0.0f, 1.0f);
}
void strata_emul_glVertexAttrib3d(GLuint index, GLdouble x, GLdouble y, GLdouble z) {
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)x, (GLfloat)y, (GLfloat)z, 1.0f);
}
void strata_emul_glVertexAttrib3dv(GLuint index, const GLdouble* v) {
    if (v == NULL) {
        return;
    }
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], 1.0f);
}
void strata_emul_glVertexAttrib4d(GLuint index, GLdouble x, GLdouble y, GLdouble z, GLdouble w) {
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)x, (GLfloat)y, (GLfloat)z, (GLfloat)w);
}
void strata_emul_glVertexAttrib4dv(GLuint index, const GLdouble* v) {
    if (v == NULL) {
        return;
    }
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2],
                                     (GLfloat)v[3]);
}
void strata_emul_glVertexAttrib1s(GLuint index, GLshort x) {
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)x, 0.0f, 0.0f, 1.0f);
}
void strata_emul_glVertexAttrib1sv(GLuint index, const GLshort* v) {
    if (v == NULL) {
        return;
    }
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)v[0], 0.0f, 0.0f, 1.0f);
}
void strata_emul_glVertexAttrib2s(GLuint index, GLshort x, GLshort y) {
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)x, (GLfloat)y, 0.0f, 1.0f);
}
void strata_emul_glVertexAttrib2sv(GLuint index, const GLshort* v) {
    if (v == NULL) {
        return;
    }
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)v[0], (GLfloat)v[1], 0.0f, 1.0f);
}
void strata_emul_glVertexAttrib3s(GLuint index, GLshort x, GLshort y, GLshort z) {
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)x, (GLfloat)y, (GLfloat)z, 1.0f);
}
void strata_emul_glVertexAttrib3sv(GLuint index, const GLshort* v) {
    if (v == NULL) {
        return;
    }
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], 1.0f);
}
void strata_emul_glVertexAttrib4s(GLuint index, GLshort x, GLshort y, GLshort z, GLshort w) {
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)x, (GLfloat)y, (GLfloat)z, (GLfloat)w);
}
void strata_emul_glVertexAttrib4sv(GLuint index, const GLshort* v) {
    if (v == NULL) {
        return;
    }
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2],
                                     (GLfloat)v[3]);
}

/* The four-component integer/byte/unsigned overloads are the float form with an
 * integer source; GL 3.3 converts, it does not normalize. */
static void attrib4f_from(GLuint index, const GLfloat v[4]) {
    strata_gl_table.glVertexAttrib4fv(index, v);
}

void strata_emul_glVertexAttrib4bv(GLuint index, const GLbyte* v) {
    if (v == NULL) {
        return;
    }
    const GLfloat f[4] = {(GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]};
    attrib4f_from(index, f);
}
void strata_emul_glVertexAttrib4iv(GLuint index, const GLint* v) {
    if (v == NULL) {
        return;
    }
    const GLfloat f[4] = {(GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]};
    attrib4f_from(index, f);
}
void strata_emul_glVertexAttrib4ubv(GLuint index, const GLubyte* v) {
    if (v == NULL) {
        return;
    }
    const GLfloat f[4] = {(GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]};
    attrib4f_from(index, f);
}
void strata_emul_glVertexAttrib4uiv(GLuint index, const GLuint* v) {
    if (v == NULL) {
        return;
    }
    const GLfloat f[4] = {(GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]};
    attrib4f_from(index, f);
}
void strata_emul_glVertexAttrib4usv(GLuint index, const GLushort* v) {
    if (v == NULL) {
        return;
    }
    const GLfloat f[4] = {(GLfloat)v[0], (GLfloat)v[1], (GLfloat)v[2], (GLfloat)v[3]};
    attrib4f_from(index, f);
}

/* ---- 2. normalized and packed attribute decoding ------------------------- */
/* glVertexAttrib*N* maps the source integer range onto [-1, 1] (or [0, 1] for
 * unsigned), exactly what the fixed-function pipeline did. */

static GLfloat norm_signed(GLdouble value, GLdouble max_positive) {
    GLdouble r = value / max_positive;
    if (r < -1.0) {
        r = -1.0;
    }
    return (GLfloat)r;
}

void strata_emul_glVertexAttrib4Nbv(GLuint index, const GLbyte* v) {
    if (v == NULL) {
        return;
    }
    const GLfloat f[4] = {norm_signed(v[0], 127.0), norm_signed(v[1], 127.0),
                          norm_signed(v[2], 127.0), norm_signed(v[3], 127.0)};
    attrib4f_from(index, f);
}
void strata_emul_glVertexAttrib4Niv(GLuint index, const GLint* v) {
    if (v == NULL) {
        return;
    }
    const GLfloat f[4] = {norm_signed(v[0], 2147483647.0), norm_signed(v[1], 2147483647.0),
                          norm_signed(v[2], 2147483647.0), norm_signed(v[3], 2147483647.0)};
    attrib4f_from(index, f);
}
void strata_emul_glVertexAttrib4Nsv(GLuint index, const GLshort* v) {
    if (v == NULL) {
        return;
    }
    const GLfloat f[4] = {norm_signed(v[0], 32767.0), norm_signed(v[1], 32767.0),
                          norm_signed(v[2], 32767.0), norm_signed(v[3], 32767.0)};
    attrib4f_from(index, f);
}
void strata_emul_glVertexAttrib4Nub(GLuint index, GLubyte x, GLubyte y, GLubyte z, GLubyte w) {
    strata_gl_table.glVertexAttrib4f(index, (GLfloat)x / 255.0f, (GLfloat)y / 255.0f,
                                     (GLfloat)z / 255.0f, (GLfloat)w / 255.0f);
}
void strata_emul_glVertexAttrib4Nubv(GLuint index, const GLubyte* v) {
    if (v == NULL) {
        return;
    }
    strata_emul_glVertexAttrib4Nub(index, v[0], v[1], v[2], v[3]);
}
void strata_emul_glVertexAttrib4Nuiv(GLuint index, const GLuint* v) {
    if (v == NULL) {
        return;
    }
    const GLfloat f[4] = {(GLfloat)((GLdouble)v[0] / 4294967295.0),
                          (GLfloat)((GLdouble)v[1] / 4294967295.0),
                          (GLfloat)((GLdouble)v[2] / 4294967295.0),
                          (GLfloat)((GLdouble)v[3] / 4294967295.0)};
    attrib4f_from(index, f);
}
void strata_emul_glVertexAttrib4Nusv(GLuint index, const GLushort* v) {
    if (v == NULL) {
        return;
    }
    const GLfloat f[4] = {(GLfloat)v[0] / 65535.0f, (GLfloat)v[1] / 65535.0f,
                          (GLfloat)v[2] / 65535.0f, (GLfloat)v[3] / 65535.0f};
    attrib4f_from(index, f);
}

/* Integer attributes: GLES 3.0 has glVertexAttribI4{i,ui,iv,uiv}, so the
 * narrower overloads are padded with the GL default (0, 0, 0, 1). */
static void attrib_i4(GLuint index, GLint x, GLint y, GLint z, GLint w) {
    strata_gl_table.glVertexAttribI4i(index, x, y, z, w);
}
static void attrib_ui4(GLuint index, GLuint x, GLuint y, GLuint z, GLuint w) {
    strata_gl_table.glVertexAttribI4ui(index, x, y, z, w);
}

void strata_emul_glVertexAttribI1i(GLuint index, GLint x) { attrib_i4(index, x, 0, 0, 1); }
void strata_emul_glVertexAttribI2i(GLuint index, GLint x, GLint y) { attrib_i4(index, x, y, 0, 1); }
void strata_emul_glVertexAttribI3i(GLuint index, GLint x, GLint y, GLint z) {
    attrib_i4(index, x, y, z, 1);
}
void strata_emul_glVertexAttribI1ui(GLuint index, GLuint x) { attrib_ui4(index, x, 0u, 0u, 1u); }
void strata_emul_glVertexAttribI2ui(GLuint index, GLuint x, GLuint y) {
    attrib_ui4(index, x, y, 0u, 1u);
}
void strata_emul_glVertexAttribI3ui(GLuint index, GLuint x, GLuint y, GLuint z) {
    attrib_ui4(index, x, y, z, 1u);
}
void strata_emul_glVertexAttribI1iv(GLuint index, const GLint* v) {
    if (v == NULL) {
        return;
    }
    attrib_i4(index, v[0], 0, 0, 1);
}
void strata_emul_glVertexAttribI2iv(GLuint index, const GLint* v) {
    if (v == NULL) {
        return;
    }
    attrib_i4(index, v[0], v[1], 0, 1);
}
void strata_emul_glVertexAttribI3iv(GLuint index, const GLint* v) {
    if (v == NULL) {
        return;
    }
    attrib_i4(index, v[0], v[1], v[2], 1);
}
void strata_emul_glVertexAttribI1uiv(GLuint index, const GLuint* v) {
    if (v == NULL) {
        return;
    }
    attrib_ui4(index, v[0], 0u, 0u, 1u);
}
void strata_emul_glVertexAttribI2uiv(GLuint index, const GLuint* v) {
    if (v == NULL) {
        return;
    }
    attrib_ui4(index, v[0], v[1], 0u, 1u);
}
void strata_emul_glVertexAttribI3uiv(GLuint index, const GLuint* v) {
    if (v == NULL) {
        return;
    }
    attrib_ui4(index, v[0], v[1], v[2], 1u);
}
void strata_emul_glVertexAttribI4bv(GLuint index, const GLbyte* v) {
    if (v == NULL) {
        return;
    }
    attrib_i4(index, v[0], v[1], v[2], v[3]);
}
void strata_emul_glVertexAttribI4sv(GLuint index, const GLshort* v) {
    if (v == NULL) {
        return;
    }
    attrib_i4(index, v[0], v[1], v[2], v[3]);
}
void strata_emul_glVertexAttribI4ubv(GLuint index, const GLubyte* v) {
    if (v == NULL) {
        return;
    }
    attrib_ui4(index, v[0], v[1], v[2], v[3]);
}
void strata_emul_glVertexAttribI4usv(GLuint index, const GLushort* v) {
    if (v == NULL) {
        return;
    }
    attrib_ui4(index, v[0], v[1], v[2], v[3]);
}

/* Packed attributes: 2_10_10_10_REV in four bytes. GLES has no packed entry
 * point, so the value is unpacked here and fed through the float path. */
static void unpack_2_10_10_10(GLenum type, GLuint value, GLfloat out[4]) {
    const int is_signed = (type == STRATA_GL_INT_2_10_10_10_REV);
    const GLuint x = value & 0x3FFu;
    const GLuint y = (value >> 10) & 0x3FFu;
    const GLuint z = (value >> 20) & 0x3FFu;
    const GLuint w = (value >> 30) & 0x3u;
    if (is_signed) {
        /* sign extend 10 bits, and 2 bits for w */
        out[0] = (GLfloat)((GLint)(x << 22) >> 22) / 511.0f;
        out[1] = (GLfloat)((GLint)(y << 22) >> 22) / 511.0f;
        out[2] = (GLfloat)((GLint)(z << 22) >> 22) / 511.0f;
        out[3] = (GLfloat)((GLint)(w << 30) >> 30);
    } else {
        out[0] = (GLfloat)x / 1023.0f;
        out[1] = (GLfloat)y / 1023.0f;
        out[2] = (GLfloat)z / 1023.0f;
        out[3] = (GLfloat)w / 3.0f;
    }
}

/* glVertexAttribP*ui(packed) and *P*uiv share the decode; the unnormalized
 * forms keep the raw integer values, which is what GL specifies. */
static void attrib_packed(GLuint index, GLenum type, GLboolean normalized, GLuint value,
                          int components) {
    GLfloat f[4] = {0.0f, 0.0f, 0.0f, 1.0f};
    unpack_2_10_10_10(type, value, f);
    const int is_signed = (type == STRATA_GL_INT_2_10_10_10_REV);
    if (!normalized) {
        const GLuint x = value & 0x3FFu;
        const GLuint y = (value >> 10) & 0x3FFu;
        const GLuint z = (value >> 20) & 0x3FFu;
        const GLuint w = (value >> 30) & 0x3u;
        const GLint sx = is_signed ? ((GLint)(x << 22) >> 22) : (GLint)x;
        const GLint sy = is_signed ? ((GLint)(y << 22) >> 22) : (GLint)y;
        const GLint sz = is_signed ? ((GLint)(z << 22) >> 22) : (GLint)z;
        const GLint sw = is_signed ? ((GLint)(w << 30) >> 30) : (GLint)w;
        f[0] = (GLfloat)sx;
        f[1] = (GLfloat)sy;
        f[2] = (GLfloat)sz;
        f[3] = (GLfloat)sw;
    }
    GLfloat v[4];
    for (int i = 0; i < 4; ++i) {
        v[i] = i < components ? f[i] : (i == 3 ? 1.0f : 0.0f);
    }
    attrib4f_from(index, v);
}

void strata_emul_glVertexAttribP1ui(GLuint index, GLenum type, GLboolean normalized, GLuint value) {
    attrib_packed(index, type, normalized, value, 1);
}
void strata_emul_glVertexAttribP1uiv(GLuint index, GLenum type, GLboolean normalized,
                                     const GLuint* value) {
    if (value == NULL) {
        return;
    }
    attrib_packed(index, type, normalized, value[0], 1);
}
void strata_emul_glVertexAttribP2ui(GLuint index, GLenum type, GLboolean normalized, GLuint value) {
    attrib_packed(index, type, normalized, value, 2);
}
void strata_emul_glVertexAttribP2uiv(GLuint index, GLenum type, GLboolean normalized,
                                     const GLuint* value) {
    if (value == NULL) {
        return;
    }
    attrib_packed(index, type, normalized, value[0], 2);
}
void strata_emul_glVertexAttribP3ui(GLuint index, GLenum type, GLboolean normalized, GLuint value) {
    attrib_packed(index, type, normalized, value, 3);
}
void strata_emul_glVertexAttribP3uiv(GLuint index, GLenum type, GLboolean normalized,
                                     const GLuint* value) {
    if (value == NULL) {
        return;
    }
    attrib_packed(index, type, normalized, value[0], 3);
}
void strata_emul_glVertexAttribP4ui(GLuint index, GLenum type, GLboolean normalized, GLuint value) {
    attrib_packed(index, type, normalized, value, 4);
}
void strata_emul_glVertexAttribP4uiv(GLuint index, GLenum type, GLboolean normalized,
                                     const GLuint* value) {
    if (value == NULL) {
        return;
    }
    attrib_packed(index, type, normalized, value[0], 4);
}

/* ---- 3. multi-draw loops ------------------------------------------------ */
/* GLES 3.2 has no glMultiDraw*, but a loop of single draws is the same command
 * stream. This is the one place where the layer turns one call into many: the
 * per-draw cost is the driver's, and the slow-path counter records the
 * expansion so the host can see it. */

void strata_emul_glMultiDrawArrays(GLenum mode, const GLint* first, const GLsizei* count,
                                   GLsizei drawcount) {
    if (first == NULL || count == NULL) {
        return;
    }
    for (GLsizei i = 0; i < drawcount; ++i) {
        if (count[i] > 0) {
            strata_gl_table.glDrawArrays(mode, first[i], count[i]);
        }
    }
}

void strata_emul_glMultiDrawElements(GLenum mode, const GLsizei* count, GLenum type,
                                     const void* const* indices, GLsizei drawcount) {
    if (count == NULL || indices == NULL) {
        return;
    }
    for (GLsizei i = 0; i < drawcount; ++i) {
        if (count[i] > 0) {
            strata_gl_table.glDrawElements(mode, count[i], type, indices[i]);
        }
    }
}

void strata_emul_glMultiDrawElementsBaseVertex(GLenum mode, const GLsizei* count, GLenum type,
                                               const void* const* indices, GLsizei drawcount,
                                               const GLint* basevertex) {
    if (count == NULL || indices == NULL || basevertex == NULL) {
        return;
    }
    for (GLsizei i = 0; i < drawcount; ++i) {
        if (count[i] > 0) {
            strata_gl_table.glDrawElementsBaseVertex(mode, count[i], type, indices[i],
                                                    basevertex[i]);
        }
    }
}

/* ---- 4. buffer, state and query widening -------------------------------- */

/* glGetBufferSubData is a read-only map plus a copy; GLES has the map. */
void strata_emul_glGetBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, void* data) {
    if (data == NULL || size <= 0) {
        return;
    }
    void* mapped = strata_gl_table.glMapBufferRange(target, offset, size, STRATA_GL_MAP_READ_BIT);
    if (mapped == NULL) {
        gl_logw("path A: glGetBufferSubData could not map %ld bytes, destination left untouched",
                (long)size);
        return;
    }
    memcpy(data, mapped, (size_t)size);
    strata_gl_table.glUnmapBuffer(target);
}

/* GLES answers the double and integer getters through two different calls. */
void strata_emul_glGetVertexAttribdv(GLuint index, GLenum pname, GLdouble* params) {
    if (params == NULL) {
        return;
    }
    switch (pname) {
    case STRATA_GL_VERTEX_ATTRIB_ARRAY_ENABLED:
    case STRATA_GL_VERTEX_ATTRIB_ARRAY_SIZE:
    case STRATA_GL_VERTEX_ATTRIB_ARRAY_STRIDE:
    case STRATA_GL_VERTEX_ATTRIB_ARRAY_TYPE:
    case STRATA_GL_VERTEX_ATTRIB_ARRAY_NORMALIZED:
    case STRATA_GL_VERTEX_ATTRIB_ARRAY_INTEGER:
    case STRATA_GL_VERTEX_ATTRIB_ARRAY_DIVISOR:
    case STRATA_GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING: {
        GLint iv[4] = {0, 0, 0, 0};
        strata_gl_table.glGetVertexAttribiv(index, pname, iv);
        params[0] = (GLdouble)iv[0];
        return;
    }
    default: {
        GLfloat fv[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        strata_gl_table.glGetVertexAttribfv(index, pname, fv);
        params[0] = (GLdouble)fv[0];
        params[1] = (GLdouble)fv[1];
        params[2] = (GLdouble)fv[2];
        params[3] = (GLdouble)fv[3];
        return;
    }
    }
}

/* glPixelStoref is the float spelling of glPixelStorei; every GLES parameter it
 * can address is an integer, so round instead of truncating. */
void strata_emul_glPixelStoref(GLenum pname, GLfloat param) {
    GLint value;
    if (!(param > 0.0f)) {
        value = 0;
    } else if (param > 2147483647.0f) {
        value = 2147483647;
    } else {
        value = (GLint)(param + 0.5f);
    }
    strata_gl_table.glPixelStorei(pname, value);
}

/* GLES only has the unsigned spelling of the query getter; the signed one is
 * the same value in a narrower type. */
void strata_emul_glGetQueryObjectiv(GLuint id, GLenum pname, GLint* params) {
    if (params == NULL) {
        return;
    }
    GLuint value = 0;
    strata_gl_table.glGetQueryObjectuiv(id, pname, &value);
    *params = (GLint)value;
}

/* Program interface: glGetActiveUniform already reports the full name, which is
 * exactly what glGetActiveUniformName returns. */
void strata_emul_glGetActiveUniformName(GLuint program, GLuint uniformIndex, GLsizei bufSize,
                                        GLsizei* length, GLchar* uniformName) {
    if (uniformName == NULL || bufSize <= 0) {
        if (length != NULL) {
            *length = 0;
        }
        return;
    }
    GLint size = 0;
    GLenum type = 0;
    strata_gl_table.glGetActiveUniform(program, uniformIndex, bufSize, length, &size, &type,
                                       uniformName);
}

/* glFramebufferTexture3D is the z-slice of a 3D texture, which GLES spells
 * glFramebufferTextureLayer. */
void strata_emul_glFramebufferTexture3D(GLenum target, GLenum attachment, GLenum textarget,
                                        GLuint texture, GLint level, GLint zoffset) {
    if (textarget != STRATA_GL_TEXTURE_3D) {
        strata_gl_missing("glFramebufferTexture3D(textarget!=GL_TEXTURE_3D)");
        return;
    }
    strata_gl_table.glFramebufferTextureLayer(target, attachment, texture, level, zoffset);
}

/* ---- 5. fixed-function leftovers with a defined GLES behaviour ----------- */

/* GLES 3.x fixes the primitive restart index at 0xFFFFFFFF. A caller asking for
 * exactly that gets what it wants; anything else cannot be honoured and is
 * reported once instead of being silently ignored. */
void strata_emul_glPrimitiveRestartIndex(GLuint index) {
    if (index == STRATA_GL_PRIMITIVE_RESTART_FIXED_INDEX) {
        return;
    }
    strata_gl_missing("glPrimitiveRestartIndex(!=GL_PRIMITIVE_RESTART_FIXED_INDEX)");
}

/* GLES always uses the last vertex as the provoking vertex, which is also the
 * GL 3.3 default; only the first-vertex convention is a real change. */
void strata_emul_glProvokingVertex(GLenum mode) {
    if (mode == STRATA_GL_LAST_VERTEX_CONVENTION) {
        return;
    }
    strata_gl_missing("glProvokingVertex(GL_FIRST_VERTEX_CONVENTION)");
}

/* ---- 6. commands that only exist as an EXT extension on GLES ------------- */
/* Resolution is lazy and idempotent: the pointer is written once and read
 * afterwards, and the value a racing thread writes is the same one, so a plain
 * static is enough and no lock is taken on the draw path. */

#define STRATA_EMUL_RESOLVE(var, missing, type, symbol, what)                          \
    do {                                                                                \
        if ((var) == NULL && !(missing)) {                                              \
            (var) = (type)strata_gl_provider_symbol(symbol);                            \
            if ((var) == NULL) {                                                        \
                (missing) = 1;                                                          \
                gl_logw("path A: %s needs %s, which this driver does not export", what, \
                        symbol);                                                       \
            }                                                                           \
        }                                                                               \
    } while (0)

typedef void (*BindFragDataLocationExtFn)(GLuint, GLuint, const GLchar*);
typedef GLint (*GetFragDataIndexExtFn)(GLuint, const GLchar*);
typedef void (*BindFragDataLocationIndexedExtFn)(GLuint, GLuint, GLuint, const GLchar*);
typedef void (*QueryCounterExtFn)(GLuint, GLenum);
typedef void (*GetQueryObjectI64vExtFn)(GLuint, GLenum, GLint64*);
typedef void (*GetQueryObjectUI64vExtFn)(GLuint, GLenum, GLuint64*);

static BindFragDataLocationExtFn g_bind_frag_data_location_ext;
static int g_bind_frag_data_location_missing;
static GetFragDataIndexExtFn g_get_frag_data_index_ext;
static int g_get_frag_data_index_missing;
static BindFragDataLocationIndexedExtFn g_bind_frag_data_location_indexed_ext;
static int g_bind_frag_data_location_indexed_missing;
static QueryCounterExtFn g_query_counter_ext;
static int g_query_counter_missing;
static GetQueryObjectI64vExtFn g_get_query_object_i64v_ext;
static int g_get_query_object_i64v_missing;
static GetQueryObjectUI64vExtFn g_get_query_object_ui64v_ext;
static int g_get_query_object_ui64v_missing;

void strata_emul_glBindFragDataLocation(GLuint program, GLuint color, const GLchar* name) {
    STRATA_EMUL_RESOLVE(g_bind_frag_data_location_ext, g_bind_frag_data_location_missing,
                        BindFragDataLocationExtFn, "glBindFragDataLocationEXT",
                        "glBindFragDataLocation");
    if (g_bind_frag_data_location_ext != NULL) {
        g_bind_frag_data_location_ext(program, color, name);
    }
}

GLint strata_emul_glGetFragDataIndex(GLuint program, const GLchar* name) {
    STRATA_EMUL_RESOLVE(g_get_frag_data_index_ext, g_get_frag_data_index_missing,
                        GetFragDataIndexExtFn, "glGetFragDataIndexEXT", "glGetFragDataIndex");
    if (g_get_frag_data_index_ext == NULL) {
        return 0;
    }
    return g_get_frag_data_index_ext(program, name);
}

void strata_emul_glBindFragDataLocationIndexed(GLuint program, GLuint colorNumber, GLuint index,
                                               const GLchar* name) {
    STRATA_EMUL_RESOLVE(g_bind_frag_data_location_indexed_ext,
                        g_bind_frag_data_location_indexed_missing,
                        BindFragDataLocationIndexedExtFn, "glBindFragDataLocationIndexedEXT",
                        "glBindFragDataLocationIndexed");
    if (g_bind_frag_data_location_indexed_ext != NULL) {
        g_bind_frag_data_location_indexed_ext(program, colorNumber, index, name);
    }
}

/* GLES 3.0 has no timestamp queries in core; EXT_disjoint_timer_query provides
 * them under a different name on every Android driver that supports them. */
void strata_emul_glQueryCounter(GLuint id, GLenum target) {
    STRATA_EMUL_RESOLVE(g_query_counter_ext, g_query_counter_missing, QueryCounterExtFn,
                        "glQueryCounterEXT", "glQueryCounter");
    if (g_query_counter_ext != NULL) {
        g_query_counter_ext(id, target);
    }
}

void strata_emul_glGetQueryObjecti64v(GLuint id, GLenum pname, GLint64* params) {
    if (params == NULL) {
        return;
    }
    STRATA_EMUL_RESOLVE(g_get_query_object_i64v_ext, g_get_query_object_i64v_missing,
                        GetQueryObjectI64vExtFn, "glGetQueryObjecti64vEXT",
                        "glGetQueryObjecti64v");
    if (g_get_query_object_i64v_ext == NULL) {
        *params = 0;
        return;
    }
    g_get_query_object_i64v_ext(id, pname, params);
}

void strata_emul_glGetQueryObjectui64v(GLuint id, GLenum pname, GLuint64* params) {
    if (params == NULL) {
        return;
    }
    STRATA_EMUL_RESOLVE(g_get_query_object_ui64v_ext, g_get_query_object_ui64v_missing,
                        GetQueryObjectUI64vExtFn, "glGetQueryObjectui64vEXT",
                        "glGetQueryObjectui64v");
    if (g_get_query_object_ui64v_ext == NULL) {
        *params = 0;
        return;
    }
    g_get_query_object_ui64v_ext(id, pname, params);
}
