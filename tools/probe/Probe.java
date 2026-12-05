package top.next.strata.probe;

/**
 * The smallest possible JVM bring-up target: it proves the embedded runtime
 * booted, which classpath it is reading, and that the process runs our code.
 *
 * <p>It deliberately touches nothing outside java.base so it can run on any
 * JRE build we ship (17 or 21) without extra modules.
 */
public final class Probe {
    private Probe() {
    }

    public static void main(String[] args) {
        System.out.println("strata probe: hello from " + System.getProperty("java.version"));
        System.out.println("strata probe: java.home = " + System.getProperty("java.home"));
        System.out.println("strata probe: os = " + System.getProperty("os.name")
                + " " + System.getProperty("os.version") + " / " + System.getProperty("os.arch"));
        System.out.println("strata probe: tmpdir = " + System.getProperty("java.io.tmpdir"));
        System.out.println("strata probe: processors = " + Runtime.getRuntime().availableProcessors());
        System.out.println("strata probe: maxMemory = " + Runtime.getRuntime().maxMemory());
        System.out.println("strata probe: args = " + java.util.Arrays.toString(args));
        // The signal story is the one thing that kills naive embedded JVMs, so the
        // probe provokes a caught NPE on purpose.
        try {
            Object nothing = null;
            nothing.toString();
        } catch (NullPointerException expected) {
            System.out.println("strata probe: NPE handled, signal chain is alive");
        }
        System.out.println("strata probe: done");
    }
}
