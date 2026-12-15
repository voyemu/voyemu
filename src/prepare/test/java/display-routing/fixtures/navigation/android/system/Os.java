package android.system;

import android.os.ParcelFileDescriptor;

import java.io.FileDescriptor;
import java.io.IOException;
import java.nio.ByteBuffer;
import java.nio.channels.Pipe;
import java.nio.channels.SelectionKey;
import java.nio.channels.Selector;

public class Os {
    private static Pipe.SourceChannel channel(FileDescriptor fd) {
        return (Pipe.SourceChannel) ParcelFileDescriptor.OPEN.get(fd);
    }

    public static int poll(StructPollfd[] poll, int ms) throws IOException, ErrnoException {
        try (Selector selector = Selector.open()) {
            channel(poll[0].fd).register(selector, SelectionKey.OP_READ);

            return selector.select(ms);
        }
    }

    public static int read(FileDescriptor fd, byte[] bytes, int offset, int count)
            throws IOException, ErrnoException {
        return Math.max(0, channel(fd).read(ByteBuffer.wrap(bytes, offset, count)));
    }
}
