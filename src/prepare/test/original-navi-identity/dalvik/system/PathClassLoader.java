package dalvik.system;

import java.net.URL;
import java.net.URLClassLoader;
import java.nio.file.Path;

public class PathClassLoader extends URLClassLoader {
    public static String fixture;

    public PathClassLoader(String path, ClassLoader parent) {
        super(urls(), parent);

        if (!"/system/framework/QGVehicle.jar".equals(path)) {
            throw new AssertionError("wrong path");
        }
    }

    private static URL[] urls() {
        // A null fixture models the firmware that ships no QGVehicle JAR: the class loader
        // opens fine and every class lookup misses.
        if (fixture == null) {
            return new URL[0];
        }

        try {
            return new URL[] {Path.of(fixture).toUri().toURL()};
        } catch (Exception e) {
            throw new IllegalStateException(e);
        }
    }
}
