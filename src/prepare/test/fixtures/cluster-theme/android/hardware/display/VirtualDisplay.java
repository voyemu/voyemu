package android.hardware.display;

public class VirtualDisplay {
    public static class Callback {
        public void onStopped() {}

        public void onPaused() {}
    }

    public final android.view.Display display = new android.view.Display();

    public android.view.Display getDisplay() {
        return display;
    }

    public void release() {
        display.valid = false;
    }
}
