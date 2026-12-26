package android.view;

public class Surface {
    public boolean isValid() {
        return true;
    }

    public void capture() {
        throw new AssertionError("Not a still surface");
    }
}
