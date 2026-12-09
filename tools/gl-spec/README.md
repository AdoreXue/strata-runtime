# Khronos registry inputs

The OpenGL path A layer (`compat/gl/`) is generated, not hand-written, from the
Khronos XML registry. These three files are vendored so that a build is
reproducible: the same command set on a runner with no network, and a diff in
this directory is a visible "the spec changed" event instead of a silent one.

| File | Source | Used for |
| --- | --- | --- |
| `gl.xml` | https://raw.githubusercontent.com/KhronosGroup/OpenGL-Registry/main/xml/gl.xml | which commands belong to GL 3.3 core |
| `glcorearb.h` | https://raw.githubusercontent.com/KhronosGroup/OpenGL-Registry/main/api/GL/glcorearb.h | the desktop ABI we must export |
| `gl32.h` | https://raw.githubusercontent.com/KhronosGroup/OpenGL-Registry/main/api/GLES3/gl32.h | GLES 3.2 prototypes, compared against the desktop ones |

Licence: the registry and headers are Apache-2.0 / MIT from the Khronos Group,
which is compatible with this project's GPL-3.0 + plugin exception (ADR-0014:
generated source, not linked code).

Regenerate after updating any of them:

    python3 tools/gen_gl_exports.py

Then check `compat/gl/generated/gl_manifest.txt` in the diff: the number of
commands must still match what `libGL.so` exports (CI asserts this).
