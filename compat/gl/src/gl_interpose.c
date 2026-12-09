/* The 14 shims declared in tools/gen_gl_exports.py (SHIMS). Every one of them
 * records a slow-path hit before doing work, so the host can prove the ratio
 * demanded by ADR-0009 (target: < 5 % of GL calls). */
#include "gl_api.h"
#include "gl_enums.h"
#include "gl_log.h"
#include "gl_shim_api.h"

#include <stddef.h>
#include <stdio.h>
#include <string.h>

static void mark(const char* name) { strata_gl_slow(name); }

/* ---- signatures that GLES spells differently ---------------------------- */

STRATA_GL_PUBLIC void glClearDepth(GLdouble depth) {
    mark("glClearDepth");
    GLfloat d = (GLfloat)depth;
    if (d < 0.0f) {
        d = 0.0f;
    } else if (d > 1.0f) {
        d = 1.0f;
    }
    strata_gl_table.glClearDepthf(d);
}

STRATA_GL_PUBLIC void glDepthRange(GLdouble nearVal, GLdouble farVal) {
    mark("glDepthRange");
    strata_gl_table.glDepthRangef((GLfloat)nearVal, (GLfloat)farVal);
}

/* GLES has exactly one back buffer, so selecting it is a no-op; anything else
 * is a real incompatibility and is reported. */
STRATA_GL_PUBLIC void glDrawBuffer(GLenum buf) {
    mark("glDrawBuffer");
    if (buf != GL_BACK && buf != GL_FRONT && buf != GL_FRONT_LEFT) {
        gl_logw("path A: glDrawBuffer(0x%x) has no GLES 3.2 equivalent, ignored", buf);
    }
}

/* Widening getters: GLES only answers the single-precision and integer forms. */
STRATA_GL_PUBLIC void glGetDoublev(GLenum pname, GLdouble* params) {
    mark("glGetDoublev");
    if (params == NULL) {
        return;
    }
    GLint iv[16];
    GLfloat fv[16];
    memset(iv, 0, sizeof(iv));
    memset(fv, 0, sizeof(fv));
    switch (pname) {
    case GL_VIEWPORT: {
        strata_gl_table.glGetIntegerv(pname, iv);
        for (int i = 0; i < 4; ++i) {
            params[i] = (GLdouble)iv[i];
        }
        return;
    }
    case GL_ALPHA_BITS:
    case GL_DEPTH_BITS:
    case GL_STENCIL_BITS:
    case GL_MAX_LIGHTS:
    case GL_MAX_TEXTURE_UNITS:
        for (int i = 0; i < 4; ++i) {
            params[i] = 0.0;
        }
        return;
    default:
        strata_gl_table.glGetFloatv(pname, fv);
        for (int i = 0; i < 16; ++i) {
            params[i] = (GLdouble)fv[i];
        }
        return;
    }
}

/* No GLES entry point reads a texture back; desktop-era screenshot code calls
 * this. Report it and hand back zeros instead of a garbage texture. */
STRATA_GL_PUBLIC void glGetTexImage(GLenum target, GLint level, GLenum format, GLenum type,
                                    void* pixels) {
    mark("glGetTexImage");
    gl_logw("path A: glGetTexImage(target=0x%x level=%d) is unavailable, returning zeros", target,
            level);
    (void)format;
    (void)type;
    if (pixels == NULL) {
        return;
    }
    GLint width = 0;
    GLint height = 0;
    strata_gl_table.glGetTexLevelParameteriv(target, level, 0x1000 /* GL_TEXTURE_WIDTH */, &width);
    strata_gl_table.glGetTexLevelParameteriv(target, level, 0x1001 /* GL_TEXTURE_HEIGHT */, &height);
    GLint bpp = 0;
    strata_gl_table.glGetTexLevelParameteriv(target, level, 0x1003 /* GL_TEXTURE_BLUE_SIZE */, &bpp);
    const size_t bytes = (size_t)(width > 0 ? width : 0) * (size_t)(height > 0 ? height : 0) *
                         (size_t)(bpp > 0 ? bpp : 4);
    if (bytes > 0) {
        memset(pixels, 0, bytes);
    }
}

/* GLES only has the range form; map the whole buffer and let the driver decide
 * when to sync. GL_MAP_READ_BIT|WRITE_BIT covers the three desktop access modes. */
STRATA_GL_PUBLIC void* glMapBuffer(GLenum target, GLenum access) {
    mark("glMapBuffer");
    GLint size = 0;
    strata_gl_table.glGetBufferParameteriv(target, GL_BUFFER_SIZE, &size);
    if (size <= 0) {
        gl_logw("path A: glMapBuffer on an empty buffer (target=0x%x)", target);
        return NULL;
    }
    GLbitfield bits = GL_MAP_READ_BIT | GL_MAP_WRITE_BIT;
    if (access == GL_WRITE_ONLY) {
        bits = GL_MAP_WRITE_BIT;
    } else if (access == GL_READ_ONLY) {
        bits = GL_MAP_READ_BIT;
    }
    return strata_gl_table.glMapBufferRange(target, 0, size,
                                            bits | GL_MAP_INVALIDATE_BUFFER_BIT);
}

/* ---- commands GLES dropped completely ----------------------------------- */

STRATA_GL_PUBLIC void glPointSize(GLfloat size) {
    mark("glPointSize");
    if (size != 1.0f) {
        static int warned = 0;
        if (!warned) {
            warned = 1;
            gl_logw("path A: glPointSize(%g) ignored, GLES has no fixed-function point size", size);
        }
    }
}

STRATA_GL_PUBLIC void glPolygonMode(GLenum face, GLenum mode) {
    mark("glPolygonMode");
    if (mode != GL_FILL) {
        static int warned = 0;
        if (!warned) {
            warned = 1;
            gl_logw("path A: glPolygonMode(0x%x) ignored, wireframe needs glPolygonMode emulation",
                    mode);
        }
    }
    (void)face;
}

STRATA_GL_PUBLIC void glBeginConditionalRender(GLuint id, GLenum mode) {
    mark("glBeginConditionalRender");
    (void)id;
    (void)mode;
    static int warned = 0;
    if (!warned) {
        warned = 1;
        gl_logw("path A: conditional rendering is unavailable, the query is ignored");
    }
}

STRATA_GL_PUBLIC void glEndConditionalRender(void) { mark("glEndConditionalRender"); }

/* ---- same prototype, different meaning --------------------------------- */

/* Minecraft and LWJGL branch on the version string and on GL_RENDERER, so the
 * layer answers as a GL 3.3 context that happens to run on GLES. Static storage:
 * the caller must not free it and the strings are stable per process. */
STRATA_GL_PUBLIC const GLubyte* glGetString(GLenum name) {
    mark("glGetString");
    static char version[160];
    static char shading[160];

    switch (name) {
    case GL_VERSION:
        if (version[0] == '\0') {
            const GLubyte* real = strata_gl_table.glGetString(GL_VERSION);
            snprintf(version, sizeof(version), "3.3.0 Strata path A (ES driver reports %s)",
                     real != NULL ? (const char*)real : "unknown");
        }
        return (const GLubyte*)version;
    case GL_SHADING_LANGUAGE_VERSION:
        if (shading[0] == '\0') {
            const GLubyte* real = strata_gl_table.glGetString(GL_SHADING_LANGUAGE_VERSION);
            snprintf(shading, sizeof(shading), "3.30 Strata path A (ES driver reports %s)",
                     real != NULL ? (const char*)real : "unknown");
        }
        return (const GLubyte*)shading;
    default:
        return strata_gl_table.glGetString(name);
    }
}

/* GL 3.3 answers a few pnames that GLES 3.2 rejects outright; a rejected call
 * leaves the caller's array untouched, which is how you get garbage geometry. */
STRATA_GL_PUBLIC void glGetIntegerv(GLenum pname, GLint* params) {
    mark("glGetIntegerv");
    if (params == NULL) {
        return;
    }
    switch (pname) {
    case GL_ALPHA_BITS:
        params[0] = 8; /* RGBA8 default framebuffer: the desktop answer */
        return;
    case GL_MAX_LIGHTS:
    case GL_MAX_TEXTURE_UNITS:
        params[0] = 0;
        return;
    case GL_NUM_COMPRESSED_TEXTURE_FORMATS:
        params[0] = 0; /* GLES answers this through glGetString(GL_EXTENSIONS) instead */
        return;
    default:
        strata_gl_table.glGetIntegerv(pname, params);
        return;
    }
}

/* Adreno and Mali only guarantee a 1.0 unit line; wider lines need a geometry
 * shader. Clamping keeps lines visible instead of raising GL_INVALID_VALUE. */
STRATA_GL_PUBLIC void glLineWidth(GLfloat width) {
    mark("glLineWidth");
    static GLfloat max_width = -1.0f;
    if (max_width < 0.0f) {
        GLfloat range[2] = {1.0f, 1.0f};
        strata_gl_table.glGetFloatv(0x0B22 /* GL_ALIASED_LINE_WIDTH_RANGE */, range);
        max_width = range[1] >= 1.0f ? range[1] : 1.0f;
    }
    if (width > max_width) {
        width = max_width;
    }
    if (width < 1.0f) {
        width = 1.0f;
    }
    strata_gl_table.glLineWidth(width);
}

/* GLES 3.2 accepts the unsized legacy internal formats for compatibility but the
 * single/dual channel ones (GL_LUMINANCE, GL_INTENSITY) and GL_BGR are gone.
 * Rewriting to a real format is cheaper than an invisible texture. */
STRATA_GL_PUBLIC void glTexImage2D(GLenum target, GLint level, GLint internalformat, GLsizei width,
                                   GLsizei height, GLint border, GLenum format, GLenum type,
                                   const void* pixels) {
    mark("glTexImage2D");
    GLenum fmt = format;
    GLint internal = internalformat;
    switch ((GLenum)internalformat) {
    case GL_LUMINANCE:
    case GL_INTENSITY:
        internal = GL_RGB;
        break;
    case GL_LUMINANCE_ALPHA:
        internal = GL_RGBA;
        break;
    default:
        break;
    }
    if (fmt == GL_BGR) {
        fmt = GL_RGB;
    } else if (fmt == GL_BGRA) {
        fmt = GL_RGBA;
    }
    if (internal != internalformat || fmt != format) {
        static int warned = 0;
        if (!warned) {
            warned = 1;
            gl_logi("path A: glTexImage2D internal format 0x%x -> 0x%x, format 0x%x -> 0x%x",
                    (unsigned)internalformat, (unsigned)internal, (unsigned)format, (unsigned)fmt);
        }
    }
    strata_gl_table.glTexImage2D(target, level, internal, width, height, border, fmt, type, pixels);
}