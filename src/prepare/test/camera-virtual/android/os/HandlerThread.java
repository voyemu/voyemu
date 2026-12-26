package android.os;

public record HandlerThread(String name) {
    public void start() {}

    public Object getLooper() {
        return this;
    }
}
