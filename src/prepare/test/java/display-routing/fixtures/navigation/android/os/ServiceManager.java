package android.os;

public class ServiceManager {
    public static volatile IBinder service;

    public static IBinder getService(String name) {
        if (!name.equals("activity")
                || !Thread.currentThread().getName().equals("NavigationBinder")) {
            throw new AssertionError("AMS on UI");
        }

        return service;
    }
}
