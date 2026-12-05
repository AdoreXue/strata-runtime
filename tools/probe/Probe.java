package top.next.strata.probe;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.PrintStream;

/**
 * The smallest possible JVM bring-up target: it proves the embedded runtime
 * booted, which classpath it is reading, and that the process runs our code.
 *
 * <p>It deliberately touches nothing outside java.base so it can run on any
 * JRE build we ship (17 or 21) without extra modules.
 *
 * <p>Everything it prints also goes to {@code <user.home>/probe.txt}, because on
 * Android stdout never reaches the UI and logcat is not always available.
 */
public final class Probe {
    private Probe() {
    }

    public static void main(String[] args) {
        PrintStream out = System.out;
        try {
            File home = new File(System.getProperty("user.home", "."));
            out = new PrintStream(new FileOutputStream(new File(home, "probe.txt")), true);
        } catch (IOException e) {
            out.println("strata probe: cannot write probe.txt: " + e);
        }

        out.println("strata probe: hello from " + System.getProperty("java.version"));
        out.println("strata probe: java.home = " + System.getProperty("java.home"));
        out.println("strata probe: os = " + System.getProperty("os.name")
                + " " + System.getProperty("os.version") + " / " + System.getProperty("os.arch"));
        out.println("strata probe: tmpdir = " + System.getProperty("java.io.tmpdir"));
        out.println("strata probe: processors = " + Runtime.getRuntime().availableProcessors());
        out.println("strata probe: maxMemory = " + Runtime.getRuntime().maxMemory());
        out.println("strata probe: args = " + java.util.Arrays.toString(args));
        // The signal story is the one thing that kills naive embedded JVMs, so the
        // probe provokes a caught NPE on purpose.
        try {
            Object nothing = null;
            nothing.toString();
        } catch (NullPointerException expected) {
            out.println("strata probe: NPE handled, signal chain is alive");
        }
        out.println("strata probe: done");
        out.flush();
        System.out.println("strata probe: wrote " + System.getProperty("user.home") + "/probe.txt");
    }
}
