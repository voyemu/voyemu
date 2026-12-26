package android.media;

import java.nio.ByteBuffer;

public record Image(byte[] bytes) implements AutoCloseable {
    public record Plane(ByteBuffer getBuffer) {}

    public Plane[] getPlanes() {
        return new Plane[] {new Plane(ByteBuffer.wrap(bytes))};
    }

    public void close() {}
}
