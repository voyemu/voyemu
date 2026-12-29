package android.os;

public final class HandlerThread extends Thread {
    public HandlerThread(String name) {
        super(name);
    }

    public Looper getLooper() {
        return new Looper();
    }

    public boolean quitSafely() {
        return true;
    }
}
