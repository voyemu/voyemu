package com.qinggan.os;

public class SystemProperties {
    public static String value;
    public static String nvram;
    public static boolean fail;
    public static int calls;
    public static int nvramCalls;

    public static String getVinCode() {
        calls++;

        if (fail) {
            throw new IllegalStateException();
        }

        return value;
    }

    public static String nvramRead(int key) {
        nvramCalls++;

        if (!android.os.Binder.cleared) {
            throw new AssertionError("key read without system identity");
        }

        if (fail) {
            throw new IllegalStateException();
        }

        if (key != 43) {
            throw new AssertionError("only the vehicle type key is read");
        }

        return nvram;
    }
}
