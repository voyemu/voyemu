package android.media;

import android.graphics.ImageFormat;
import android.os.Handler;
import android.view.Surface;

import java.util.function.Consumer;

public class ImageReader {
    public static byte[] frame;
    private Consumer<ImageReader> listener;
    private final Surface surface =
            new Surface() {
                @Override
                public void capture() {
                    listener.accept(ImageReader.this);
                }
            };

    public static ImageReader newInstance(int width, int height, int format, int count) {
        if (format != ImageFormat.JPEG) {
            throw new AssertionError("Expected JPEG");
        }

        return new ImageReader();
    }

    public Surface getSurface() {
        return surface;
    }

    public void setOnImageAvailableListener(Consumer<ImageReader> listener, Handler handler) {
        this.listener = listener;
    }

    public Image acquireNextImage() {
        return new Image(frame);
    }

    public void close() {
        listener = null;
    }
}
