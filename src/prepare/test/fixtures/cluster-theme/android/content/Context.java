package android.content;

import java.util.HashMap;
import java.util.Map;

public class Context {
    public static final int MODE_PRIVATE = 0;
    private final Map<String, SharedPreferences> preferences = new HashMap<>();

    public synchronized SharedPreferences getSharedPreferences(String name, int mode) {
        return preferences.computeIfAbsent(name, key -> new SharedPreferences());
    }

    private final android.content.pm.PackageManager packages =
            new android.content.pm.PackageManager();

    public android.content.pm.PackageManager getPackageManager() {
        return packages;
    }

    public final android.app.ActivityManager tasks = new android.app.ActivityManager();
    public final android.hardware.display.DisplayManager displays =
            new android.hardware.display.DisplayManager();

    public <T> T getSystemService(Class<T> type) {
        return type.cast(type == android.app.ActivityManager.class ? tasks : displays);
    }

    public void startActivity(Intent intent, android.os.Bundle options) {
        android.app.ActivityManager.RunningTaskInfo task =
                new android.app.ActivityManager.RunningTaskInfo();

        task.baseActivity = task.topActivity = intent.component;
        task.displayId = (int) options.get("display");
        task.taskId = 1;
        tasks.tasks.clear();
        tasks.tasks.add(task);
    }
}
