package android.media;

public class Image implements AutoCloseable {
    public static class Plane {
        public int getPixelStride() {
            return 4;
        }

        public int getRowStride() {
            return 12;
        }

        public java.nio.ByteBuffer getBuffer() {
            return java.nio.ByteBuffer.wrap(
                    new byte[] {1, 2, 3, 4, 5, 6, 7, 8, 0, 0, 0, 0, 9, 10, 11, 12, 13, 14, 15, 16});
        }
    }

    public long timestamp = System.nanoTime();

    public long getTimestamp() {
        return timestamp;
    }

    public int getFormat() {
        return 1;
    }

    public int getWidth() {
        return 2;
    }

    public int getHeight() {
        return 2;
    }

    public Plane[] getPlanes() {
        return new Plane[] {new Plane()};
    }

    public void close() {}
}
