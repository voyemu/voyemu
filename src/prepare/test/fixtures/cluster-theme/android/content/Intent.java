package android.content;

public class Intent {
    public static final int FLAG_ACTIVITY_NEW_TASK = 0x10000000;
    public ComponentName component;

    public Intent setComponent(ComponentName c) {
        component = c;

        return this;
    }

    public Intent addFlags(int value) {
        return this;
    }
}
