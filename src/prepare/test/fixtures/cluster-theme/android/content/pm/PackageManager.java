package android.content.pm;

public class PackageManager {
    public static class NameNotFoundException extends Exception {}

    public int dpi;

    public PackageManager getResourcesForApplication(String name) throws NameNotFoundException {
        if (!"com.baidu.naviauto".equals(name) || dpi == 0) {
            throw new NameNotFoundException();
        }

        return this;
    }

    public android.util.DisplayMetrics getDisplayMetrics() {
        android.util.DisplayMetrics metrics = new android.util.DisplayMetrics();

        metrics.densityDpi = dpi;

        return metrics;
    }
}
