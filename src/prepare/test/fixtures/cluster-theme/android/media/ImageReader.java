package android.media;

public class ImageReader implements AutoCloseable {
    public static ImageReader current;
    public Image image;
    public boolean closed;

    public static ImageReader newInstance(int w, int h, int format, int count) {
        current = new ImageReader();

        return current;
    }

    public android.view.Surface getSurface() {
        return new android.view.Surface();
    }

    public Image acquireLatestImage() {
        Image pending = image;

        image = null;

        return pending;
    }

    public void close() {
        closed = true;
    }
}
