package android.net;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.io.PipedInputStream;
import java.io.PipedOutputStream;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * Paired streams carry the real request and ACK. The test can reset the response at its first
 * write.
 */
public final class LocalSocket implements AutoCloseable {
    private final PipedInputStream input = new PipedInputStream();
    private final CountDownLatch writing = new CountDownLatch(1);
    private final CountDownLatch resume = new CountDownLatch(1);
    private final CountDownLatch reset = new CountDownLatch(1);
    private OutputStream output;

    public void connect(LocalSocketAddress address) throws IOException {
        LocalSocket peer = new LocalSocket();

        output = new PipedOutputStream(peer.input);
        PipedOutputStream downstream = new PipedOutputStream(input);
        peer.output =
                new OutputStream() {
                    @Override
                    public void write(int value) throws IOException {
                        writing.countDown();

                        try {
                            if (!resume.await(5, TimeUnit.SECONDS)) {
                                throw new IOException("fixture response write timed out");
                            }
                        } catch (InterruptedException interrupted) {
                            Thread.currentThread().interrupt();
                            throw new IOException(interrupted);
                        }

                        try {
                            downstream.write(value);
                        } catch (IOException disconnected) {
                            reset.countDown();
                            throw disconnected;
                        }
                    }

                    @Override
                    public void flush() throws IOException {
                        downstream.flush();
                    }

                    @Override
                    public void close() throws IOException {
                        downstream.close();
                    }
                };
        LocalServerSocket.enqueue(address, peer);
    }

    public boolean awaitResponseWrite() throws InterruptedException {
        return writing.await(3, TimeUnit.SECONDS);
    }

    public boolean awaitResponseReset() throws InterruptedException {
        return reset.await(3, TimeUnit.SECONDS);
    }

    public void resumeResponse() {
        resume.countDown();
    }

    public void setSoTimeout(int timeout) {}

    public Credentials getPeerCredentials() {
        return new Credentials();
    }

    public InputStream getInputStream() {
        return input;
    }

    public OutputStream getOutputStream() {
        return output;
    }

    @Override
    public void close() throws IOException {
        input.close();

        if (output != null) {
            output.close();
        }
    }
}
