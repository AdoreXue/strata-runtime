#!/usr/bin/env python3
"""Generate the libGL.so export table from the Khronos registry.

Path A (ADR-0009) exports a desktop GL 3.3 core symbol table and forwards each
call to the GLES 3.2 entry point the device provides. There are three classes:

  direct        same name, identical prototype in GLES 3.2 -> one indirect jump
  mismatch      same name, different prototype             -> hand written shim
  emulated      no GLES entry point, but GLES 3.2 can produce the same
                observable behaviour                     -> hand written conversion
  desktop-only  no GLES entry point and no equivalent      -> unsupported stub

Inputs (download once, see tools/fetch_gl_spec.sh):
  gl.xml        Khronos registry, defines which commands belong to GL 3.3 core
                (vendored in tools/gl-spec; see the README there)
  glcorearb.h   desktop prototypes, defines the ABI we must export
  gl32.h        GLES 3.2 prototypes, used to compare signatures

Outputs, all generated (never edit by hand):
  compat/gl/generated/gl_api.h        types, prototypes, dispatch table
  compat/gl/generated/gl_table.c      stubs, fallbacks, resolver
  compat/gl/generated/gl_manifest.txt one "name<TAB>class" line per symbol
"""
import os
import re
import sys
import xml.etree.ElementTree as ET

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
# The registry inputs are vendored under tools/gl-spec so a build never depends on
# whatever happens to be in the developer's home directory.
SPEC = os.environ.get("GL_SPEC_DIR", os.path.join(ROOT, "tools", "gl-spec"))
GL_XML = os.path.join(SPEC, "gl.xml")
GL_HDR = os.path.join(SPEC, "glcorearb.h")
GLES_HDR = os.path.join(SPEC, "gl32.h")
OUT_DIR = os.path.join(ROOT, "compat", "gl", "generated")

MAX_GL = (3, 3)

#: Hand written in compat/gl/src/gl_shims.c.
SHIMS = {
    # same name, incompatible prototype on GLES
    "glClearDepth", "glDepthRange", "glDrawBuffer", "glGetDoublev",
    "glGetTexImage", "glMapBuffer", "glPointSize", "glPolygonMode",
    "glBeginConditionalRender", "glEndConditionalRender",
    # same prototype, semantics differ (version strings, enums, formats)
    "glGetString", "glGetIntegerv", "glLineWidth", "glTexImage2D",
}

#: GLES only entry points the shims call through the same dispatch table.
EXTRA_GLES = ["glClearDepthf", "glDepthRangef"]

#: Desktop-only commands that GLES 3.2 can still satisfy: the hand written
#: implementations live in compat/gl/src/gl_emul.c (one strata_emul_<name> per
#: entry). Grouped by the reason they are not a direct forward, so the file
#: stays reviewable.
EMULATED = set("""
    glVertexAttrib1d glVertexAttrib1dv glVertexAttrib1s glVertexAttrib1sv
    glVertexAttrib2d glVertexAttrib2dv glVertexAttrib2s glVertexAttrib2sv
    glVertexAttrib3d glVertexAttrib3dv glVertexAttrib3s glVertexAttrib3sv
    glVertexAttrib4d glVertexAttrib4dv glVertexAttrib4s glVertexAttrib4sv
    glVertexAttrib4bv glVertexAttrib4iv glVertexAttrib4ubv glVertexAttrib4uiv
    glVertexAttrib4usv glVertexAttrib4Nbv glVertexAttrib4Niv glVertexAttrib4Nsv
    glVertexAttrib4Nub glVertexAttrib4Nubv glVertexAttrib4Nuiv glVertexAttrib4Nusv
    glVertexAttribI1i glVertexAttribI2i glVertexAttribI3i glVertexAttribI1ui
    glVertexAttribI2ui glVertexAttribI3ui glVertexAttribI1iv glVertexAttribI2iv
    glVertexAttribI3iv glVertexAttribI1uiv glVertexAttribI2uiv glVertexAttribI3uiv
    glVertexAttribI4bv glVertexAttribI4sv glVertexAttribI4ubv glVertexAttribI4usv
    glVertexAttribP1ui glVertexAttribP1uiv glVertexAttribP2ui glVertexAttribP2uiv
    glVertexAttribP3ui glVertexAttribP3uiv glVertexAttribP4ui glVertexAttribP4uiv
    glMultiDrawArrays glMultiDrawElements glMultiDrawElementsBaseVertex
    glGetBufferSubData glGetVertexAttribdv glPixelStoref glGetQueryObjectiv
    glGetActiveUniformName glFramebufferTexture3D glPrimitiveRestartIndex
    glProvokingVertex glBindFragDataLocation glGetFragDataIndex
    glBindFragDataLocationIndexed glQueryCounter glGetQueryObjecti64v
    glGetQueryObjectui64v
""".split())

#: Desktop-only commands with no GLES 3.2 equivalent at all. They answer with a
#: safe zero and one rate limited warning (ADR-0006), and the reason is recorded
#: in docs/path-a-command-matrix.md.
DEGRADED = set("""
    glTexImage1D glCopyTexImage1D glCopyTexSubImage1D glTexSubImage1D
    glCompressedTexImage1D glCompressedTexSubImage1D glGetCompressedTexImage
    glPointParameterf glPointParameterfv glPointParameteri glPointParameteriv
    glLogicOp glClampColor glFramebufferTexture1D glTexImage2DMultisample
    glTexImage3DMultisample
""".split())

CANON = {
    "GLenum": "uint", "GLbitfield": "uint", "GLuint": "uint",
    "GLboolean": "uchar", "GLubyte": "uchar", "GLbyte": "char",
    "GLushort": "ushort", "GLshort": "short", "GLint": "int",
    "GLsizei": "int", "GLfloat": "float", "GLdouble": "double",
    "GLclampf": "float", "GLclampd": "double", "GLchar": "char",
    "GLcharARB": "char", "GLhalf": "ushort", "GLhalfARB": "ushort",
    "GLfixed": "int", "GLintptr": "intptr", "GLsizeiptr": "intptr",
    "GLintptrARB": "intptr", "GLsizeiptrARB": "intptr",
    "GLint64": "int64", "GLuint64": "uint64",
    "GLint64EXT": "int64", "GLuint64EXT": "uint64",
    "GLsync": "void*", "GLDEBUGPROC": "func*", "GLDEBUGARBPROC": "func*",
    "GLDEBUGPROCAMD": "func*", "GLDEBUGPROCKHR": "func*",
    "GLeglImageOES": "void*", "GLvoid": "void",
}

TYPEDEFS = """\
typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef unsigned int GLbitfield;
typedef void GLvoid;
typedef signed char GLbyte;
typedef short GLshort;
typedef int GLint;
typedef unsigned char GLubyte;
typedef unsigned short GLushort;
typedef unsigned int GLuint;
typedef int GLsizei;
typedef float GLfloat;
typedef double GLdouble;
typedef char GLchar;
typedef unsigned short GLhalf;
typedef int GLfixed;
typedef long GLintptr;
typedef long GLsizeiptr;
typedef long long GLint64;
typedef unsigned long long GLuint64;
typedef struct __GLsync *GLsync;
typedef void (*GLDEBUGPROC)(GLenum source, GLenum type, GLuint id, GLenum severity,
                            GLsizei length, const GLchar *message, const void *userParam);
"""


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", " ", text, flags=re.S)
    text = re.sub(r"//[^\n]*", " ", text)
    return text


def parse_param(p):
    """Split "const void *pointer" into ("const void *", "")."""
    p = " ".join(p.split())
    p = re.sub(r"\b(GLAPIENTRY|APIENTRY)\b", "", p).strip()
    m = re.search(r"([A-Za-z_]\w*)\s*((?:\[[^\]]*\])*)\s*$", p)
    if not m or m.start() == 0:
        return p, ""
    name, arr = m.group(1), m.group(2)
    t = p[:m.start()].strip()
    if not t:
        return p, ""
    return t, arr


def parse_header(path):
    """name -> (return type, [param types], full declaration text)."""
    text = strip_comments(open(path, encoding="utf-8", errors="replace").read())
    text = "\n".join(l for l in text.splitlines() if not l.lstrip().startswith("#"))
    out = {}
    for decl in text.split(";"):
        decl = " ".join(decl.split())
        if "gl" not in decl or "(" not in decl:
            continue
        m = re.search(r"\b(gl[A-Z][A-Za-z0-9_]*)\s*\(", decl)
        if not m:
            continue
        name = m.group(1)
        ret = decl[:m.start()].strip()
        ret = re.sub(r"\b(GLAPI|GL_APICALL|GL_APIENTRY|GLAPIENTRY|APIENTRY|extern|"
                     r"GLES32_GLAPI_ENTRY|GLES3_GLAPI_ENTRY|GLES31_GLAPI_ENTRY|"
                     r"GLES2_GLAPI_ENTRY|KHRONOS_APICALL|KHRONOS_APIENTRY)\b", "", ret)
        ret = " ".join(ret.split())
        # balanced parens for the parameter list
        i = m.end() - 1
        depth = 0
        for j in range(i, len(decl)):
            if decl[j] == "(":
                depth += 1
            elif decl[j] == ")":
                depth -= 1
                if depth == 0:
                    break
        params_raw = decl[i + 1:j].strip()
        params = []
        if params_raw and params_raw != "void":
            depth = 0
            cur = ""
            for ch in params_raw:
                if ch == "(":
                    depth += 1
                elif ch == ")":
                    depth -= 1
                if ch == "," and depth == 0:
                    params.append(cur.strip())
                    cur = ""
                else:
                    cur += ch
            if cur.strip():
                params.append(cur.strip())
        ptypes = []
        for p in params:
            ptypes.append(parse_param(p))  # (type, array suffix)
        if ret in ("", "typedef"):
            continue
        out[name] = (ret, ptypes)
    return out


def canon_type(t):
    t = re.sub(r"\bconst\b", "", t)
    t = " ".join(t.split())
    t = re.sub(r"\s*\*\s*", "*", t)
    keys = sorted(CANON, key=len, reverse=True)
    for k in keys:
        t = re.sub(r"\b" + k + r"\b", CANON[k], t)
    t = t.replace("void*", "*").replace("*", "*")
    return t.strip()


def canon_sig(ret, params):
    def one(p):
        return canon_type(p[0] if isinstance(p, tuple) else p)
    return canon_type(ret) + " (" + ", ".join(one(p) for p in params) + ")"


def feature_names(xml_root):
    out = []
    for feat in xml_root.findall("feature"):
        if feat.get("api") != "gl":
            continue
        m = re.search(r"(\d+)_(\d+)", feat.get("name", ""))
        if (int(m.group(1)), int(m.group(2))) > MAX_GL:
            continue
        for req in feat.findall("require"):
            if req.get("profile") not in (None, "core"):
                continue
            for cmd in req.findall("command"):
                n = cmd.get("name")
                if n and n not in out:
                    out.append(n)
        for rem in feat.findall("remove"):
            if rem.get("profile") not in (None, "core"):
                continue
            for cmd in rem.findall("command"):
                n = cmd.get("name")
                if n in out:
                    out.remove(n)
    return out


def c_params(ptypes):
    """[(type, array suffix)] -> C parameter list with stable names."""
    out = []
    for i, item in enumerate(ptypes):
        t, arr = item if isinstance(item, tuple) else (item, "")
        t = " ".join(t.split())
        t = re.sub(r"\bconst\s+", "const ", t)
        if arr:
            out.append("%s *a%d" % (t.rstrip("* "), i))
        elif t.endswith("*"):
            out.append("%sa%d" % (t, i))
        else:
            out.append("%s a%d" % (t, i))
    return out


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    gl = parse_header(GL_HDR)
    gles = parse_header(GLES_HDR)
    xml_root = ET.parse(GL_XML).getroot()
    names = feature_names(xml_root)

    missing_proto = [n for n in names if n not in gl]
    names = [n for n in names if n in gl]

    rows = []
    for n in names:
        ret, params = gl[n]
        if n in SHIMS:
            rows.append((n, "mismatch", ret, params))
        elif n in gles and canon_sig(gl[n][0], gl[n][1]) == canon_sig(gles[n][0], gles[n][1]):
            rows.append((n, "direct", ret, params))
        elif n in gles:
            rows.append((n, "mismatch", ret, params))
        elif n in EMULATED:
            rows.append((n, "emulated", ret, params))
        elif n in DEGRADED:
            rows.append((n, "desktop-only", ret, params))
        else:
            sys.exit("desktop-only command %s is neither emulated nor classified as "
                     "degraded: add it to EMULATED (with gl_emul.c code) or to "
                     "DEGRADED (with the reason in docs/path-a-command-matrix.md)" % n)

    # Every name in the two hand maintained sets must still be a real GL 3.3
    # command, otherwise a registry update silently leaves dead code behind.
    stale = sorted((EMULATED | DEGRADED) - set(names))
    if stale:
        sys.exit("classification lists names that are not GL 3.3 core commands: %s"
                 % " ".join(stale))

    counts = {}
    for _, cls, _, _ in rows:
        counts[cls] = counts.get(cls, 0) + 1
    print("GL 3.3 core commands:", len(names), "missing prototypes:", missing_proto)
    print("classes:", counts)
    for cls in ("mismatch", "emulated", "desktop-only"):
        got = [r[0] for r in rows if r[1] == cls]
        print(cls.upper() + ":", " ".join(got))

    # ---- emit gl_api.h -------------------------------------------------
    h = ['/* Generated by tools/gen_gl_exports.py -- do not edit. */',
         "#ifndef STRATA_GL_API_H", "#define STRATA_GL_API_H", "",
         '#include <stddef.h>', "",
         '#if defined(__GNUC__) || defined(__clang__)',
         '#define STRATA_GL_PUBLIC __attribute__((visibility("default")))',
         "#else",
         "#define STRATA_GL_PUBLIC",
         "#endif",
         "", TYPEDEFS,
         "#ifdef __cplusplus", 'extern "C" {', "#endif", ""]
    for n in EXTRA_GLES:
        if n in gles:
            h.append("typedef %s (*PFNSTRATA_%s)(%s);" % (
                gles[n][0], n, ", ".join(c_params(gles[n][1]))))
    for n, cls, ret, params in rows:
        h.append("typedef %s (*PFNSTRATA_%s)(%s);" % (ret, n, ", ".join(c_params(params))))
    h.append("")
    h.append("typedef struct StrataGlTable {")
    for n in EXTRA_GLES:
        if n in gles:
            h.append("    PFNSTRATA_%s %s;" % (n, n))
    for n, _, _, _ in rows:
        h.append("    PFNSTRATA_%s %s;" % (n, n))
    h.append("} StrataGlTable;")
    h.append("")
    h.append("extern StrataGlTable strata_gl_table;")
    h.append("/* letters: 'd' direct, 's' shim, 'e' emulated, 'u' degraded */")
    h.append("STRATA_GL_PUBLIC const char* strata_gl_class_of(const char* name);")
    h.append("STRATA_GL_PUBLIC void strata_gl_slow_path_stats(unsigned int* out_calls, unsigned int* out_total);")
    h.append("STRATA_GL_PUBLIC void strata_gl_missing_stats(unsigned int* out_missing, unsigned int* out_distinct);")
    h.append("STRATA_GL_PUBLIC void strata_gl_set_provider(const char* soname_or_path);")
    h.append("STRATA_GL_PUBLIC const char* strata_gl_provider(void);")
    h.append("")
    h.append("/* Public entry points: one per GL 3.3 core command. Direct commands")
    h.append(" * jump once through strata_gl_table, shims live in gl_shims.c. */")
    for n in EXTRA_GLES:
        if n in gles:
            h.append("STRATA_GL_PUBLIC %s %s(%s);" % (gles[n][0], n, ", ".join(c_params(gles[n][1]))))
    for n, cls, ret, params in rows:
        h.append("STRATA_GL_PUBLIC %s %s(%s);" % (ret, n, ", ".join(c_params(params))))
    h.append("")
    h.append("#ifdef __cplusplus")
    h.append("}")
    h.append("#endif")
    h.append("#endif /* STRATA_GL_API_H */")
    open(os.path.join(OUT_DIR, "gl_api.h"), "w").write("\n".join(h) + "\n")

    # ---- emit gl_emul_api.h -------------------------------------------
    e = ['/* Generated by tools/gen_gl_exports.py -- do not edit. */',
         "/* Prototypes of the hand written emulations in compat/gl/src/gl_emul.c. */",
         "#ifndef STRATA_GL_EMUL_API_H", "#define STRATA_GL_EMUL_API_H", "",
         '#include "gl_api.h"', "", "#ifdef __cplusplus", 'extern "C" {', "#endif", ""]
    for n, cls, ret, params in rows:
        if cls == "emulated":
            e.append("%s strata_emul_%s(%s);" % (ret, n, ", ".join(c_params(params))))
    e.append("")
    e.append("#ifdef __cplusplus")
    e.append("}")
    e.append("#endif")
    e.append("#endif /* STRATA_GL_EMUL_API_H */")
    open(os.path.join(OUT_DIR, "gl_emul_api.h"), "w").write("\n".join(e) + "\n")

    # ---- emit gl_table.c ----------------------------------------------
    c = ['/* Generated by tools/gen_gl_exports.py -- do not edit. */',
         '#include "gl_api.h"', '#include "gl_emul_api.h"', "", "#include <stddef.h>", "",
         "StrataGlTable strata_gl_table;", "",
         "/* Forward declarations of the helpers in gl_core.c. */",
         "void strata_gl_missing(const char* name);",
         "void strata_gl_slow(const char* name);",
         ""]
    # fallbacks: one per symbol so the table never holds NULL
    for n, cls, ret, params in rows:
        pdecl = ", ".join(c_params(params))
        args = ", ".join("a%d" % i for i in range(len(params)))
        unuse = "".join("    (void)a%d;\n" % i for i in range(len(params)))
        c.append("static %s strata_fallback_%s(%s) {" % (ret, n, pdecl))
        if unuse:
            c.append(unuse.rstrip())
        c.append('    strata_gl_missing("%s");' % n)
        if ret != "void":
            c.append("    return 0;")
        c.append("}")
    for n in EXTRA_GLES:
        if n in gles:
            pdecl = ", ".join(c_params(gles[n][1]))
            args = ", ".join("a%d" % i for i in range(len(gles[n][1])))
            unuse = "".join("    (void)a%d;\n" % i for i in range(len(gles[n][1])))
            c.append("static %s strata_fallback_%s(%s) {" % (gles[n][0], n, pdecl))
            if unuse:
                c.append(unuse.rstrip())
            c.append('    strata_gl_missing("%s");' % n)
            if gles[n][0] != "void":
                c.append("    return 0;")
            c.append("}")
    c.append("")
    # public stubs (shims are hand written, so skip them)
    for n, cls, ret, params in rows:
        if cls == "mismatch" and n in SHIMS:
            continue
        pdecl = ", ".join(c_params(params))
        args = ", ".join("a%d" % i for i in range(len(params)))
        if cls == "desktop-only":
            unuse = "".join("    (void)a%d;\n" % i for i in range(len(params)))
            c.append("/* degraded: no GLES 3.2 equivalent at all, safe zero + report */")
            c.append("STRATA_GL_PUBLIC %s %s(%s) {" % (ret, n, pdecl))
            if unuse:
                c.append(unuse.rstrip())
            c.append('    strata_gl_missing("%s");' % n)
            if ret != "void":
                c.append("    return 0;")
            c.append("}")
        elif cls == "emulated":
            c.append("/* emulated: GLES has no entry point, gl_emul.c rebuilds the behaviour */")
            c.append("STRATA_GL_PUBLIC %s %s(%s) {" % (ret, n, pdecl))
            c.append('    strata_gl_slow("%s");' % n)
            c.append("    return strata_emul_%s(%s);" % (n, args) if ret != "void"
                     else "    strata_emul_%s(%s);" % (n, args))
            c.append("}")
        else:
            c.append("STRATA_GL_PUBLIC %s %s(%s) {" % (ret, n, pdecl))
            c.append("    return strata_gl_table.%s(%s);" % (n, args) if ret != "void"
                     else "    strata_gl_table.%s(%s);" % (n, args))
            c.append("}")
    c.append("")
    # resolver table
    c.append("typedef struct StrataGlEntry { const char* name; void** slot; } StrataGlEntry;")
    c.append("const StrataGlEntry strata_gl_entries[] = {")
    for n in EXTRA_GLES:
        if n in gles:
            c.append('    { "%s", (void**)&strata_gl_table.%s },' % (n, n))
    for n, _, _, _ in rows:
        c.append('    { "%s", (void**)&strata_gl_table.%s },' % (n, n))
    c.append("};")
    c.append("const unsigned int strata_gl_entry_count = "
             "sizeof(strata_gl_entries) / sizeof(strata_gl_entries[0]);")
    c.append("")
    c.append("typedef struct StrataGlFallback { const char* name; void* fn; } StrataGlFallback;")
    c.append("const StrataGlFallback strata_gl_fallbacks[] = {")
    for n in EXTRA_GLES:
        if n in gles:
            c.append('    { "%s", (void*)strata_fallback_%s },' % (n, n))
    for n, _, _, _ in rows:
        c.append('    { "%s", (void*)strata_fallback_%s },' % (n, n))
    c.append("};")
    c.append("const unsigned int strata_gl_fallback_count = "
             "sizeof(strata_gl_fallbacks) / sizeof(strata_gl_fallbacks[0]);")
    c.append("")
    c.append("typedef struct StrataGlClass { const char* name; char cls; } StrataGlClass;")
    c.append("const StrataGlClass strata_gl_classes[] = {")
    for n, cls, _, _ in rows:
        c.append('    { "%s", \'%s\' },' % (n, {"direct": "d", "mismatch": "s",
                                                 "emulated": "e", "desktop-only": "u"}[cls]))
    c.append("};")
    c.append("const unsigned int strata_gl_class_count = "
             "sizeof(strata_gl_classes) / sizeof(strata_gl_classes[0]);")
    open(os.path.join(OUT_DIR, "gl_table.c"), "w").write("\n".join(c) + "\n")

    with open(os.path.join(OUT_DIR, "gl_manifest.txt"), "w") as f:
        for n, cls, _, _ in rows:
            f.write("%s\t%s\n" % (n, cls))
    print("wrote", OUT_DIR)


if __name__ == "__main__":
    main()