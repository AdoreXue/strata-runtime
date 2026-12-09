package com.strata.core;

/**
 * Entry point of the OpenGL path A layer (libGL.so, ADR-0009).
 *
 * <p>The layer is a desktop-shaped libGL: it exports the GL 3.3 core command set
 * on top of the driver's GLES 3.x, with a handful of shims where the two
 * signatures or semantics differ. It is loaded like a game would load it, by
 * soname, and it resolves the core API from libstrata.so - the copy already in
 * the process, never a second one.
 *
 * <p>The self test does not ask the layer whether the calls returned; it runs one
 * whole desktop frame (GL 3.3 shaders, a VAO, a triangle, a read back of the
 * centre pixel) and then compares the core's own present counter, so a layer
 * that quietly stopped reaching the screen cannot pass.
 */
public final class GlBridge {
    static {
        // libGL.so has undefined stratum_* symbols, resolved from the core.
        System.loadLibrary("strata");
        System.loadLibrary("GL");
    }

    private GlBridge() {}

    /** "ok rc=0: selftest ok: ... presents A -> B | slow X/Y calls". */
    public static native String nativeSelftest();

    /** One line summary of the dispatch table: provider, counts, slow path share. */
    public static native String nativeSummary();
}
