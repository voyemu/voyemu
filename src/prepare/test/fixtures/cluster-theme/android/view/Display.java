package android.view;

public class Display {
    public static final int FLAG_PRIVATE = 4;
    public boolean valid = true;
    public int id = 27;
    public int width, height, dpi;

    public void getRealMetrics(android.util.DisplayMetrics metrics) {
        metrics.widthPixels = width;
        metrics.heightPixels = height;
        metrics.densityDpi = dpi;
    }

    public int getDisplayId() {
        return id;
    }

    public boolean isValid() {
        return valid;
    }

    public int getFlags() {
        return FLAG_PRIVATE;
    }

    public int getRotation() {
        return 0;
    }
}
