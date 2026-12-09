/* The handful of GL enums the hand-written shims need. The generated table has
 * no enum definitions: LWJGL brings its own constants and the compat layer only
 * passes them through, so only names that the shims actually branch on belong
 * here. Values are from the Khronos registry (GLES 3.2 / desktop GL 1.1). */
#ifndef STRATA_GL_ENUMS_H
#define STRATA_GL_ENUMS_H

/* glGetString */
#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_EXTENSIONS 0x1F03
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C

/* buffers */
#define GL_BUFFER_SIZE 0x8764
#define GL_READ_ONLY 0x88B8
#define GL_WRITE_ONLY 0x88B9
#define GL_READ_WRITE 0x88BA
#define GL_MAP_READ_BIT 0x0001
#define GL_MAP_WRITE_BIT 0x0002
#define GL_MAP_INVALIDATE_BUFFER_BIT 0x0008
#define GL_MAP_UNSYNCHRONIZED_BIT 0x0020

/* glDrawBuffer operands */
#define GL_FRONT_LEFT 0x0400
#define GL_FRONT 0x0404
#define GL_BACK 0x0405
#define GL_FRONT_AND_BACK 0x0408

/* glPolygonMode operands */
#define GL_POINT 0x1B00
#define GL_LINE 0x1B01
#define GL_FILL 0x1B02

/* glGetIntegerv pnames that GLES answers differently (or not at all) */
#define GL_ALPHA_BITS 0x0D55
#define GL_DEPTH_BITS 0x0D56
#define GL_STENCIL_BITS 0x0D57
#define GL_MAX_LIGHTS 0x0D31
#define GL_MAX_TEXTURE_UNITS 0x84E2
#define GL_NUM_COMPRESSED_TEXTURE_FORMATS 0x86A2
#define GL_MAX_TEXTURE_SIZE 0x0D33
#define GL_VIEWPORT 0x0BA2

/* internal formats that GLES 3.2 rejects but desktop-era code still passes */
#define GL_RGBA8 0x8058
#define GL_RGB8 0x8051
#define GL_RGBA 0x1908
#define GL_RGB 0x1907
#define GL_LUMINANCE 0x1909
#define GL_LUMINANCE_ALPHA 0x190A
#define GL_INTENSITY 0x8049
#define GL_ALPHA 0x1906
#define GL_BGRA 0x80E1
#define GL_BGR 0x80E0

#endif /* STRATA_GL_ENUMS_H */
