package top.next.strata;

/**
 * Entry point of the GLFW 3.3 compatibility layer (libglfw.so, ADR-0016).
 *
 * <p>The layer is a separate native library, so it is loaded separately: a build
 * whose core is broken still lets the app start, and the failure shows up as an
 * UnsatisfiedLinkError on this class instead of killing onCreate.
 *
 * <p>What is being checked is not "did the API return" but "did the core really
 * present": the self test stops the frame loop, runs a whole GLFW cycle against
 * the presenter the host already created, and compares the core's own present
 * counter before and after.
 */
public final class GlfwBridge {
    static {
        // libglfw.so carries a DT_NEEDED on libstrata.so; loading the core first
        // makes the loader resolve that name to the copy already in the process.
        System.loadLibrary("strata");
        System.loadLibrary("glfw");
    }

    private GlfwBridge() {}

    /** "ok rc=0: selftest ok: glfw 3.3.9, two swaps presented (...)". */
    public static native String nativeSelftest();

    /** 1 when the layer is present; a versioned hook for later additions. */
    public static native int nativeAbi();
}
