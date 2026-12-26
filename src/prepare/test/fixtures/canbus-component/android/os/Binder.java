package android.os;

public class Binder {
    public void attachInterface(Object owner, String descriptor) {}

    public boolean isBinderAlive() {
        return true;
    }

    public static int getCallingUid() {
        return 1000;
    }

    public static int getCallingPid() {
        return 4242;
    }
}
