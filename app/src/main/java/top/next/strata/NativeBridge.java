package top.next.strata;

import android.view.Surface;

/**
 * The only Java surface of the runtime. Every method here is called at most
 * once per lifecycle event: nothing in this class is on a per-frame path.
 */
public final class NativeBridge {
    static {
        System.loadLibrary("strata");
    }

    private NativeBridge() {}

    public static native int nativeInit(String libDir, String filesDir, String cacheDir, int apiLevel);

    public static native void nativeShutdown();

    public static native String nativeAbiVersion();

    public static native String nativeCaps();

    public static native int nativeAttachSurface(Surface surface, int targetFps);

    public static native void nativeDetachSurface();

    public static native int nativePresentOnce();
}
