package android.os;

import java.util.ArrayDeque;

/** Queues work for the test thread, which runs it with drain() regardless of the delay. */
public class Handler {
    private record Task(Runnable work, long delayMillis) {}

    private static final ArrayDeque<Task> QUEUE = new ArrayDeque<>();

    public Handler(Looper looper) {}

    public boolean post(Runnable work) {
        return postDelayed(work, 0);
    }

    public boolean postDelayed(Runnable work, long delayMillis) {
        synchronized (QUEUE) {
            QUEUE.add(new Task(work, delayMillis));
        }

        return true;
    }

    /** Run only work already queued for delivery before the OEM UI refresh. */
    public static void runBefore(long timeoutMillis) {
        var ready = new ArrayDeque<Task>();

        synchronized (QUEUE) {
            var iterator = QUEUE.iterator();

            while (iterator.hasNext()) {
                Task task = iterator.next();

                if (task.delayMillis() < timeoutMillis) {
                    ready.add(task);
                    iterator.remove();
                }
            }
        }

        for (Task task : ready) {
            task.work().run();
        }
    }

    /** Runs the queued work, including work it queues, and returns the number of tasks run. */
    public static int drain() {
        int count = 0;

        for (; ; ) {
            Task task;

            synchronized (QUEUE) {
                task = QUEUE.poll();
            }

            if (task == null) {
                return count;
            }

            task.work().run();
            count++;
        }
    }
}
