package android.os;

import java.util.concurrent.BlockingQueue;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

public class Handler {
    public static final BlockingQueue<Runnable> JOBS = new LinkedBlockingQueue<>();

    public Handler(Looper looper) {}

    public boolean post(Runnable r) {
        return JOBS.offer(r);
    }

    public static void next() throws InterruptedException {
        take().run();
    }

    public static void delayed() throws InterruptedException {
        Runnable job = take();

        Thread.sleep(50);
        job.run();
    }

    public static Runnable take() throws InterruptedException {
        Runnable job = JOBS.poll(3, TimeUnit.SECONDS);

        if (job == null) {
            throw new AssertionError("missing main thread callback");
        }

        return job;
    }
}
