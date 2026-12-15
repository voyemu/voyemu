package android.os;

import java.io.FileDescriptor;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.channels.Channel;
import java.nio.channels.Pipe;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;

/** A real OS pipe, with separate read and write ends owned by ActivitySnapshot. */
public final class ParcelFileDescriptor implements AutoCloseable {
    public static final Map<FileDescriptor, Channel> OPEN = new ConcurrentHashMap<>();
    private final FileDescriptor fd = new FileDescriptor();

    private ParcelFileDescriptor(Channel end) {
        OPEN.put(fd, end);
    }

    public static ParcelFileDescriptor[] createPipe() throws IOException {
        Pipe pipe = Pipe.open();

        pipe.source().configureBlocking(false);

        return new ParcelFileDescriptor[] {
            new ParcelFileDescriptor(pipe.source()), new ParcelFileDescriptor(pipe.sink())
        };
    }

    public FileDescriptor getFileDescriptor() {
        return fd;
    }

    public static void write(FileDescriptor fd, byte[] bytes) throws IOException {
        Pipe.SinkChannel sink = (Pipe.SinkChannel) OPEN.get(fd);

        if (sink == null) {
            throw new IOException("closed writer");
        }

        ByteBuffer data = ByteBuffer.wrap(bytes);

        while (data.hasRemaining()) {
            sink.write(data);
        }
    }

    @Override
    public void close() throws IOException {
        Channel end = OPEN.remove(fd);

        if (end != null) {
            end.close();
        }
    }
}
