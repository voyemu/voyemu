package android.os;

/** Records delayed work; the theme tests drive the property poll themselves. */
public class Handler {
    public boolean postDelayed(Runnable work, long delayMillis) {
        delayed = work;

        return true;
    }

    public Handler() {}

    public Handler(Looper looper) {}

    public static volatile Runnable delayed;

    public boolean post(Runnable work) {
        work.run();

        return true;
    }

    public void removeCallbacks(Runnable work) {
        if (delayed == work) {
            delayed = null;
        }
    }
}
