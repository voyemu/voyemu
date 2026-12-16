package android.os;

public class SystemClock {
    // Non-null freezes elapsedRealtime() for tests that control freshness directly.
    private static volatile Long fixed;

    public static long elapsedRealtime() {
        Long current = fixed;

        return current == null ? System.nanoTime() / 1000000L : current;
    }

    public static void fix(long millis) {
        fixed = millis;
    }

    public static void advance(long millis) {
        fixed += millis;
    }

    public static void release() {
        fixed = null;
    }
}
