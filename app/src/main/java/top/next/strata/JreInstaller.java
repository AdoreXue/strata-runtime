package top.next.strata;

import android.content.Context;
import android.util.Log;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

/**
 * Unpacks the JRE that ships inside the APK (assets/jre/pack.zip) into a
 * writable directory the core can dlopen from.
 *
 * <p>The pack is a plain zip on purpose: java.util.zip can inflate it without a
 * native xz dependency, and ADR-0012 keeps the JRE inside the APK rather than
 * downloading it at runtime.
 *
 * <p>Layout of the asset directory:
 * <pre>
 *   assets/jre/pack.zip       the JRE tree (bin/ conf/ lib/ release ...)
 *   assets/jre/pack.sha256    lower-case hex sha256 of pack.zip, one line
 *   assets/jre/version.txt    human readable version stamp, one line
 * </pre>
 *
 * <p>Extraction is guarded by a stamp file written last: a missing or stale
 * stamp makes the next launch wipe the target and extract again, so a killed
 * process can never leave a half-written JRE marked as usable.
 */
public final class JreInstaller {
    private static final String TAG = "StrataHost";
    private static final String ASSET_DIR = "jre";
    private static final String STAMP = ".strata-jre-stamp";
    private static final int BUFFER = 64 * 1024;

    private JreInstaller() {
    }

    /** Returns the directory holding the extracted JRE, extracting it if needed. */
    public static File ensure(Context context) throws IOException {
        return ensurePack(context, ASSET_DIR, "jre", STAMP);
    }

    /**
     * Extracts assets/classes/pack.zip into files/classes. The launcher classpath is a
     * directory we own, so a mod or a test main can be dropped in without rebuilding
     * the APK; the pack is stamped the same way the JRE is.
     */
    public static File ensureClasses(Context context) throws IOException {
        return ensurePack(context, "classes", "classes", ".strata-classes-stamp");
    }

    /** Shared zip-pack installer: asset dir + target dir + stamp name. */
    private static File ensurePack(Context context, String assetDir, String dirName, String stampName)
            throws IOException {
        File target = new File(context.getFilesDir(), dirName);
        String want = readAssetText(context, assetDir + "/pack.sha256").trim()
                + " " + readAssetText(context, assetDir + "/version.txt").trim();
        File stamp = new File(target, stampName);

        if (target.isDirectory() && stamp.isFile() && want.equals(readFile(stamp).trim())) {
            Log.i(TAG, assetDir + " already extracted at " + target.getAbsolutePath());
            return target;
        }

        Log.i(TAG, "extracting " + assetDir + " -> " + target.getAbsolutePath());
        long started = System.currentTimeMillis();
        deleteTree(target);
        if (!target.mkdirs() && !target.isDirectory()) {
            throw new IOException("cannot create " + target);
        }

        int entries = 0;
        long bytes = 0;
        try (InputStream raw = context.getAssets().open(assetDir + "/pack.zip");
             ZipInputStream zip = new ZipInputStream(raw)) {
            ZipEntry entry;
            byte[] buffer = new byte[BUFFER];
            while ((entry = zip.getNextEntry()) != null) {
                File out = new File(target, entry.getName());
                if (!out.getCanonicalPath().startsWith(target.getCanonicalPath())) {
                    throw new IOException("zip entry escapes the target: " + entry.getName());
                }
                if (entry.isDirectory()) {
                    if (!out.mkdirs() && !out.isDirectory()) {
                        throw new IOException("cannot create " + out);
                    }
                    continue;
                }
                File parent = out.getParentFile();
                if (parent != null && !parent.isDirectory() && !parent.mkdirs()) {
                    throw new IOException("cannot create " + parent);
                }
                try (OutputStream os = new FileOutputStream(out)) {
                    int n;
                    while ((n = zip.read(buffer)) > 0) {
                        os.write(buffer, 0, n);
                        bytes += n;
                    }
                }
                entries++;
            }
        }

        try (FileOutputStream os = new FileOutputStream(stamp)) {
            os.write(want.getBytes("UTF-8"));
        }
        Log.i(TAG, assetDir + " extracted: " + entries + " files, " + bytes + " bytes in "
                + (System.currentTimeMillis() - started) + " ms");
        return target;
    }

    private static String readAssetText(Context context, String path) throws IOException {
        try (InputStream in = context.getAssets().open(path)) {
            byte[] all = new byte[Math.max(1, in.available())];
            int n = 0;
            int r;
            while ((r = in.read(all, n, all.length - n)) > 0) {
                n += r;
                if (n == all.length) {
                    byte[] more = new byte[all.length * 2];
                    System.arraycopy(all, 0, more, 0, n);
                    all = more;
                }
            }
            return new String(all, 0, n, "UTF-8");
        }
    }

    private static String readFile(File file) throws IOException {
        try (FileInputStream in = new FileInputStream(file)) {
            byte[] all = new byte[(int) Math.min(file.length(), 4096)];
            int n = in.read(all);
            return n <= 0 ? "" : new String(all, 0, n, "UTF-8");
        }
    }

    private static void deleteTree(File file) {
        File[] children = file.listFiles();
        if (children != null) {
            for (File child : children) {
                deleteTree(child);
            }
        }
        if (file.exists() && !file.delete()) {
            Log.w(TAG, "could not delete " + file.getAbsolutePath());
        }
    }

    /** Lower-case hex sha256 of a file. Used by the build to fill pack.sha256. */
    public static String sha256(File file) throws IOException {
        try (FileInputStream in = new FileInputStream(file)) {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            byte[] buffer = new byte[BUFFER];
            int n;
            while ((n = in.read(buffer)) > 0) {
                digest.update(buffer, 0, n);
            }
            StringBuilder sb = new StringBuilder(64);
            for (byte b : digest.digest()) {
                sb.append(String.format("%02x", b));
            }
            return sb.toString();
        } catch (NoSuchAlgorithmException e) {
            throw new IOException("SHA-256 unavailable", e);
        }
    }
}
