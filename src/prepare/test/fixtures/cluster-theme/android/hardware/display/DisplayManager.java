package android.hardware.display;

public class DisplayManager {
    public static final int VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY = 8;
    public VirtualDisplay output;

    public VirtualDisplay createVirtualDisplay(
            // checkstyle-allow ParameterNumber: Match the Android DisplayManager overload.
            String name,
            int width,
            int height,
            int density,
            android.view.Surface surface,
            int flags,
            VirtualDisplay.Callback callback,
            android.os.Handler handler) {
        if (flags != VIRTUAL_DISPLAY_FLAG_OWN_CONTENT_ONLY
                || !"Cluster-Navi-Display".equals(name)) {
            throw new AssertionError();
        }

        output = new VirtualDisplay();
        output.display.width = width;
        output.display.height = height;
        output.display.dpi = density;

        return output;
    }
}
