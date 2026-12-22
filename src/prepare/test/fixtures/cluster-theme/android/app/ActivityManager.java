package android.app;

public class ActivityManager {
    public static class RunningTaskInfo {
        public int displayId, taskId;
        public android.content.ComponentName topActivity, baseActivity;
    }

    public final java.util.List<RunningTaskInfo> tasks = new java.util.ArrayList<>();

    public java.util.List<RunningTaskInfo> getRunningTasks(int count) {
        return tasks;
    }
}
