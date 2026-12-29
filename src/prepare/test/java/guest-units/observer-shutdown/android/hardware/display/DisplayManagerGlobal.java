package android.hardware.display;

import android.os.Handler;

public final class DisplayManagerGlobal {
    public static DisplayManagerGlobal getInstance() {
        return new DisplayManagerGlobal();
    }

    public int[] getDisplayIds() {
        return new int[0];
    }

    public void registerDisplayListener(DisplayManager.DisplayListener listener, Handler handler) {}

    public void unregisterDisplayListener(DisplayManager.DisplayListener listener) {}
}
