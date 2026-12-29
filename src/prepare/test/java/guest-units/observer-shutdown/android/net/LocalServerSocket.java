package android.net;

import java.io.IOException;
import java.util.concurrent.BlockingQueue;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/** An in-memory listener that, like the guest listener, needs a connection to wake accept. */
public final class LocalServerSocket implements AutoCloseable {
    private static final CompletableFuture<LocalServerSocket> BOUND = new CompletableFuture<>();
    private final BlockingQueue<LocalSocket> incoming = new LinkedBlockingQueue<>();
    private final CountDownLatch accepting = new CountDownLatch(3);
    private final String name;
    public volatile boolean closed;

    public LocalServerSocket(String name) {
        this.name = name;
        BOUND.complete(this);
    }

    public static LocalServerSocket bound() throws Exception {
        return BOUND.get(3, TimeUnit.SECONDS);
    }

    public boolean awaitNextAccept() throws InterruptedException {
        return accepting.await(3, TimeUnit.SECONDS);
    }

    static void enqueue(LocalSocketAddress address, LocalSocket peer) throws IOException {
        LocalServerSocket service = BOUND.getNow(null);

        if (service == null
                || address.namespace() != LocalSocketAddress.Namespace.ABSTRACT
                || !service.name.equals(address.name())) {
            throw new IOException("wrong fixture socket");
        }

        service.incoming.add(peer);
    }

    public LocalSocket accept() throws IOException {
        accepting.countDown();

        try {
            return incoming.take();
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();
            throw new IOException(interrupted);
        }
    }

    @Override
    public void close() {
        closed = true;
    }
}
