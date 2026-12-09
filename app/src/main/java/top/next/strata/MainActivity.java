package top.next.strata;

import android.app.Activity;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.util.Log;
import android.view.Gravity;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.widget.Button;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.TextView;

/**
 * Debug host. It owns the Surface, hands it to the core, and asks the core to
 * present. It never renders: the frame loop runs on its own native thread.
 */
public final class MainActivity extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "StrataHost";
    private static final int TARGET_FPS = 60;
    private static final long HUD_INTERVAL_MS = 1000L;

    private TextView versionLine;
    private TextView status;
    private TextView stats;
    private boolean runtimeReady;
    private boolean attached;
    /** HotSpot can only be created once per process; remember it so the second
     *  button press reuses the live VM instead of asking the core to boot twice
     *  (which answers STRATUM_E_ALREADY_INITIALIZED, rc=-3). */
    private volatile boolean jvmBooted;
    private long pluginHandle;
    private final Handler hud = new Handler(Looper.getMainLooper());
    private final Runnable hudTick = new Runnable() {
        @Override
        public void run() {
            if (attached) {
                stats.setText(NativeBridge.nativeFrameStats());
                hud.postDelayed(this, HUD_INTERVAL_MS);
            }
        }
    };

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        FrameLayout root = new FrameLayout(this);
        SurfaceView surfaceView = new SurfaceView(this);
        surfaceView.getHolder().addCallback(this);
        root.addView(surfaceView, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));

        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(24, 48, 24, 24);

        versionLine = new TextView(this);
        versionLine.setTextColor(Color.LTGRAY);
        versionLine.setTextSize(10f);
        versionLine.setText(versionLabel());
        panel.addView(versionLine);

        status = new TextView(this);
        status.setTextColor(Color.WHITE);
        status.setTextSize(12f);
        panel.addView(status);

        stats = new TextView(this);
        stats.setTextColor(Color.CYAN);
        stats.setTextSize(11f);
        panel.addView(stats);

        Button pluginButton = new Button(this);
        pluginButton.setText("load sample plugin");
        pluginButton.setOnClickListener(v -> loadSamplePlugin());
        panel.addView(pluginButton);

        Button presentButton = new Button(this);
        presentButton.setText("present one frame");
        presentButton.setOnClickListener(v -> {
            int rc = NativeBridge.nativePresentOnce();
            Log.i(TAG, "presentOnce -> " + rc);
        });
        panel.addView(presentButton);

        Button jvmButton = new Button(this);
        jvmButton.setText("boot embedded jvm");
        jvmButton.setOnClickListener(v -> bootJvm());
        panel.addView(jvmButton);

        Button probeButton = new Button(this);
        probeButton.setText("run probe main");
        probeButton.setOnClickListener(v -> runProbe());
        panel.addView(probeButton);

        Button glfwButton = new Button(this);
        glfwButton.setText("GLFW SELFTEST");
        glfwButton.setOnClickListener(v -> runGlfwSelftest());
        panel.addView(glfwButton);

        Button glButton = new Button(this);
        glButton.setText("GL SELFTEST (path A)");
        glButton.setOnClickListener(v -> runGlSelftest());
        panel.addView(glButton);

        Button logButton = new Button(this);
        logButton.setText("SHOW LOG");
        logButton.setOnClickListener(v -> showLog());
        panel.addView(logButton);

        root.addView(panel, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.TOP));
        setContentView(root);

        // Mirrored onto disk before anything else runs, so the last step before a
        // native crash is still readable from the app (logcat is not always
        // available on a device without adb).
        NativeBridge.nativeSetLogFile(new java.io.File(getFilesDir(), "strata.log").getAbsolutePath());
        // The file is append-only, so at this point it still holds the previous
        // run's tail - export it now, because a native crash takes the process
        // down and nothing inside the app can copy the file afterwards.
        exportLog();

        String abi = NativeBridge.nativeAbiVersion();
        Log.i(TAG, "strata abi " + abi);
        int rc = NativeBridge.nativeInit(
                getApplicationInfo().nativeLibraryDir,
                getFilesDir().getAbsolutePath(),
                getCacheDir().getAbsolutePath(),
                Build.VERSION.SDK_INT);
        runtimeReady = rc == 0;
        Log.i(TAG, "nativeInit -> " + rc);
        status.setText("abi " + abi + "\ninit rc=" + rc);
    }

    /**
     * Proves the GLFW compatibility layer works on this device: it loads
     * libglfw.so and runs one whole GLFW cycle against the live presenter.
     * Needs an attached surface (the presenter is what it draws into).
     */
    private void runGlfwSelftest() {
        try {
            int abi = GlfwBridge.nativeAbi();
            String report = GlfwBridge.nativeSelftest();
            status.setText("glfw abi " + abi + "\n" + report);
            Log.i(TAG, "glfw selftest: " + report);
        } catch (Throwable e) {
            status.setText("glfw layer unavailable: " + e);
            Log.e(TAG, "glfw selftest failed", e);
        }
    }

    /**
     * Proves the OpenGL path A layer works on this device: libGL.so forwards the
     * desktop GL 3.3 command set to the driver's GLES 3.x, so one full desktop
     * frame must reach the screen through the core's presenter. Needs an attached
     * surface, because the presenter is what the layer draws into.
     */
    private void runGlSelftest() {
        try {
            String report = GlBridge.nativeSelftest();
            status.setText(report + "\n" + GlBridge.nativeSummary());
            Log.i(TAG, "gl selftest: " + report);
        } catch (Throwable e) {
            status.setText("gl layer unavailable: " + e);
            Log.e(TAG, "gl selftest failed", e);
        }
    }

    /** Shows the tail of files/strata.log: the device-side crash breadcrumb trail. */
    private void showLog() {
        exportLog();
        java.io.File file = new java.io.File(getFilesDir(), "strata.log");
        String text;
        try {
            if (!file.exists()) {
                status.setText("no log yet: " + file.getAbsolutePath());
                return;
            }
            java.util.List<String> lines = java.nio.file.Files.readAllLines(file.toPath());
            int from = Math.max(0, lines.size() - 16);
            StringBuilder tail = new StringBuilder();
            for (int i = from; i < lines.size(); i++) {
                tail.append(lines.get(i)).append('\n');
            }
            text = tail.toString();
        } catch (Exception e) {
            text = "log read failed: " + e;
        }
        status.setText(text + "\n-> Download/DSH-Go/strata-log.txt");
    }

    /**
     * Copies files/strata.log into Download/DSH-Go/strata-log.txt.
     *
     * A native crash kills the process, so the file cannot be pulled afterwards,
     * and logcat needs an adb channel the device may not have open. Exporting on
     * every launch puts the previous run's breadcrumb trail in shared storage
     * where a host-side tool can read it without any permission grant.
     */
    private void exportLog() {
        final java.io.File file = new java.io.File(getFilesDir(), "strata.log");
        if (!file.exists()) {
            return;
        }
        final String name = "strata-log.txt";
        final String relativePath = android.os.Environment.DIRECTORY_DOWNLOADS + "/DSH-Go";
        try {
            final byte[] bytes = java.nio.file.Files.readAllBytes(file.toPath());
            final android.content.ContentResolver resolver = getContentResolver();
            try {
                // Replace the previous export instead of stacking " (1).txt" copies.
                resolver.delete(android.provider.MediaStore.Downloads.EXTERNAL_CONTENT_URI,
                        android.provider.MediaStore.MediaColumns.DISPLAY_NAME + "=? AND "
                                + android.provider.MediaStore.MediaColumns.RELATIVE_PATH + "=?",
                        new String[] {name, relativePath + "/"});
            } catch (Exception ignored) {
                // The delete is only housekeeping; the insert below still works.
            }
            final android.content.ContentValues values = new android.content.ContentValues();
            values.put(android.provider.MediaStore.MediaColumns.DISPLAY_NAME, name);
            values.put(android.provider.MediaStore.MediaColumns.MIME_TYPE, "text/plain");
            values.put(android.provider.MediaStore.MediaColumns.RELATIVE_PATH, relativePath);
            final android.net.Uri uri = resolver.insert(
                    android.provider.MediaStore.Downloads.EXTERNAL_CONTENT_URI, values);
            if (uri == null) {
                Log.w(TAG, "exportLog: MediaStore insert returned null");
                return;
            }
            try (java.io.OutputStream out = resolver.openOutputStream(uri, "wt")) {
                if (out != null) {
                    out.write(bytes);
                }
            }
            Log.i(TAG, "exportLog: wrote " + bytes.length + " bytes to " + relativePath + "/" + name);
        } catch (Exception e) {
            Log.w(TAG, "exportLog failed", e);
        }
    }

    /** Shape: "strata 0.1.0-alpha.2 (10057)" -- channel.counter plus versionCode. */
    private String versionLabel() {
        try {
            android.content.pm.PackageInfo info =
                    getPackageManager().getPackageInfo(getPackageName(), 0);
            return "strata " + info.versionName + " (" + info.getLongVersionCode() + ")";
        } catch (android.content.pm.PackageManager.NameNotFoundException e) {
            return "strata version unknown";
        }
    }

    private void loadSamplePlugin() {
        if (!runtimeReady) {
            status.setText("runtime not initialized");
            return;
        }
        String path = getApplicationInfo().nativeLibraryDir + "/libstratum_sample_triangle.so";
        try {
            pluginHandle = NativeBridge.nativeLoadPlugin(path);
            String desc = NativeBridge.nativeDescribePlugin();
            int rc = NativeBridge.nativeAttachPlugin();
            Log.i(TAG, "loadPlugin -> " + pluginHandle + " attach -> " + rc);
            status.setText("plugin handle=" + pluginHandle + "\nattach rc=" + rc + "\n" + desc);
        } catch (Throwable t) {
            // A JNI-level throwable kills the process silently otherwise.
            Log.e(TAG, "loadSamplePlugin failed", t);
            status.setText("load plugin threw: " + t + "\n" + path);
        }
    }

    /**
     * Boots HotSpot from files/jre. The JRE is unpacked by the extractor (M2.1);
     * this button exists so the boot path can be exercised before the extractor
     * lands: push a JRE into files/jre and a class into files/classes.
     */
    private void bootJvm() {
        if (!runtimeReady) {
            status.setText("runtime not initialized");
            return;
        }
        status.setText("extracting bundled jre ...");
        new Thread(() -> {
            String message;
            try {
                int rc = ensureJvm();
                String info = NativeBridge.nativeJvmInfo();
                Log.i(TAG, "bootJvm -> " + rc + " | " + info);
                message = "bootJvm rc=" + rc + "\n" + info;
            } catch (java.io.IOException e) {
                Log.e(TAG, "jre extraction failed", e);
                message = "jre extraction failed: " + e.getMessage();
            }
            String text = message;
            runOnUiThread(() -> status.setText(text));
        }, "strata-jre-boot").start();
    }

    /**
     * Unpacks both asset packs and boots HotSpot; returns the boot status code.
     * Idempotent: a live VM is never booted a second time, so the probe button
     * works after the boot button (and vice versa).
     */
    private int ensureJvm() throws java.io.IOException {
        if (jvmBooted) {
            return 0;
        }
        JreInstaller.ensureClasses(this);
        java.io.File jreDir = JreInstaller.ensure(this);
        String classPath = new java.io.File(getFilesDir(), "classes").getAbsolutePath();
        int processors = Runtime.getRuntime().availableProcessors();
        int rc = NativeBridge.nativeBootJvm(
                jreDir.getAbsolutePath(), classPath, 1024, 256, processors);
        if (rc == 0) {
            jvmBooted = true;
        }
        return rc;
    }

    /**
     * Boots the JVM and runs {@code top.next.strata.probe.Probe}. The probe writes
     * its findings to files/probe.txt, which is the only way to see what the
     * embedded runtime actually reported on a device without a logcat session.
     */
    private void runProbe() {
        if (!runtimeReady) {
            status.setText("runtime not initialized");
            return;
        }
        status.setText("booting jvm ...");
        new Thread(() -> {
            String message;
            try {
                int rc = ensureJvm();
                if (rc != 0) {
                    message = "boot failed rc=" + rc;
                } else {
                    int run = NativeBridge.nativeRunMain("top.next.strata.probe.Probe");
                    java.io.File report = new java.io.File(getFilesDir(), "probe.txt");
                    String text = report.exists()
                            ? new String(java.nio.file.Files.readAllBytes(report.toPath()),
                                    java.nio.charset.StandardCharsets.UTF_8)
                            : "(probe wrote no report)";
                    message = "runMain rc=" + run + "\n" + text;
                }
            } catch (Exception e) {
                Log.e(TAG, "probe failed", e);
                message = "probe failed: " + e;
            }
            String text = message;
            runOnUiThread(() -> status.setText(text));
        }, "strata-probe").start();
    }

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        if (!runtimeReady) {
            return;
        }
        int rc = NativeBridge.nativeAttachSurface(holder.getSurface(), TARGET_FPS);
        attached = rc == 0;
        Log.i(TAG, "attachSurface -> " + rc + " | " + NativeBridge.nativeCaps());
        status.setText("abi " + NativeBridge.nativeAbiVersion()
                + "\nattach rc=" + rc
                + "\n" + NativeBridge.nativeCaps());
        if (attached) {
            hud.postDelayed(hudTick, HUD_INTERVAL_MS);
        }
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
        if (attached) {
            NativeBridge.nativeResize(width, height);
        }
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        hud.removeCallbacks(hudTick);
        attached = false;
        if (pluginHandle != 0L) {
            NativeBridge.nativeDetachPlugin();
            pluginHandle = 0L;
        }
        NativeBridge.nativeDetachSurface();
    }

    @Override
    protected void onDestroy() {
        hud.removeCallbacks(hudTick);
        NativeBridge.nativeShutdown();
        super.onDestroy();
    }
}