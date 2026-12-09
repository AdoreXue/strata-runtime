package com.strata.core;

import android.view.Surface;

/**
 * The only Java surface of the runtime. Every method here is called at most
 * once per lifecycle event: nothing in this class is on a per-frame path.
 *
 * The frame loop lives entirely in native code. This class never receives a
 * per-frame callback (ADR-0011); the HUD polls {@link #nativeFrameStats()}
 * from the UI thread at human speed.
 */
public final class NativeBridge {
    static {
        System.loadLibrary("strata");
    }

    private NativeBridge() {}

    public static native int nativeInit(String libDir, String filesDir, String cacheDir, int apiLevel);

    public static native void nativeShutdown();

    public static native String nativeAbiVersion();

    /**
     * Debug aid: every core log line is appended to this file, flushed per line,
     * so a native crash still leaves the step it reached on disk. Pass null to
     * stop mirroring.
     */
    public static native int nativeSetLogFile(String path);

    public static native String nativeCaps();

    public static native int nativeAttachSurface(Surface surface, int targetFps);

    public static native void nativeDetachSurface();

    public static native int nativePresentOnce();

    public static native int nativeResize(int width, int height);

    /** Debug HUD only: "frames=.. avg=.. p50=.. p95=.. max=.. ms | present ...". */
    public static native String nativeFrameStats();

    public static native long nativeLoadPlugin(String path);

    public static native int nativeAttachPlugin();

    public static native String nativeDescribePlugin();

    public static native void nativeDetachPlugin();

    // --- Embedded JVM (ADR-0012) -------------------------------------------
    // Called once per launch, never per frame.

    /** Boots HotSpot from {@code jreDir}; returns 0 on success. */
    public static native int nativeBootJvm(
            String jreDir, String classPath, int maxHeapMb, int initialHeapMb, int activeProcessors);

    /** Runs {@code mainClass.main(new String[0])} on the calling thread. */
    public static native int nativeRunMain(String mainClass);

    /**
     * Launch entry with arguments and system properties (ADR-0018). Applies
     * {@code propKeys[i]=propValues[i]} as system properties (equivalent to -D)
     * before running {@code mainClass.main(argv)}, on the calling thread. Pass null
     * for either array when unused. Returns a stratum status code; the process-style
     * exit code of main is available through {@link #nativeLastMainExitCode()}.
     */
    public static native int nativeRunMainArgs(
            String mainClass, String[] argv, String[] propKeys, String[] propValues);

    /** 0 when the last main returned normally, non-zero when it threw or was not found, -1 before any launch. */
    public static native int nativeLastMainExitCode();

    /** "java.version=.. java.home=.. libjvm=..", or "jvm: E_...". */
    public static native String nativeJvmInfo();

    public static native int nativeShutdownJvm();
}
