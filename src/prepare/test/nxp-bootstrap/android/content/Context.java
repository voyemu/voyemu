package android.content;

public abstract class Context {
    public static final String DISPLAY_SERVICE = "display";

    public abstract Object getSystemService(String name);
}
