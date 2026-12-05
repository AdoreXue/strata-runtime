package top.next.strata;

import android.app.Activity;
import android.graphics.Color;
import android.os.Build;
import android.os.Bundle;
import android.util.Log;
import android.view.Gravity;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.widget.FrameLayout;
import android.widget.TextView;

public final class MainActivity extends Activity implements SurfaceHolder.Callback {
    private static final String TAG = "StrataHost";

    private TextView status;
    private boolean runtimeReady;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        FrameLayout root = new FrameLayout(this);
        SurfaceView surfaceView = new SurfaceView(this);
        surfaceView.getHolder().addCallback(this);
        root.addView(surfaceView, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.MATCH_PARENT));

        status = new TextView(this);
        status.setTextColor(Color.WHITE);
        status.setTextSize(12f);
        status.setPadding(24, 48, 24, 24);
        root.addView(status, new FrameLayout.LayoutParams(
                FrameLayout.LayoutParams.MATCH_PARENT, FrameLayout.LayoutParams.WRAP_CONTENT,
                Gravity.TOP));

        setContentView(root);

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

    @Override
    public void surfaceCreated(SurfaceHolder holder) {
        if (!runtimeReady) {
            return;
        }
        int rc = NativeBridge.nativeAttachSurface(holder.getSurface(), 60);
        String caps = NativeBridge.nativeCaps();
        Log.i(TAG, "attachSurface -> " + rc + " | " + caps);
        status.setText("abi " + NativeBridge.nativeAbiVersion()
                + "\nattach rc=" + rc
                + "\n" + caps);
    }

    @Override
    public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {
    }

    @Override
    public void surfaceDestroyed(SurfaceHolder holder) {
        NativeBridge.nativeDetachSurface();
    }

    @Override
    protected void onDestroy() {
        NativeBridge.nativeShutdown();
        super.onDestroy();
    }
}
