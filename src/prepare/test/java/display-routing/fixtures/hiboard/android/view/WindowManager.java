package android.view;

import java.util.ArrayList;
import java.util.IdentityHashMap;
import java.util.Map;

public class WindowManager implements ViewParent {
    public static class InvalidDisplayException extends RuntimeException {}

    public static class LayoutParams extends ViewGroup.LayoutParams {
        public int type,
                memoryType,
                flags = 0x1234,
                x = -826,
                y = 17,
                gravity = 8388627,
                format = -3;
        public float dimAmount = 0.3f;
        private String title;

        public void setTitle(String t) {
            title = t;
        }

        public CharSequence getTitle() {
            return title;
        }
    }

    public final int id;
    public final Map<View, ViewGroup.LayoutParams> attached = new IdentityHashMap<>();
    public final ArrayList<View> addOrder = new ArrayList<>();
    public View rejectOnce;
    public int adds, removes, updates, immediates;

    public static WindowManager create(int id) {
        return new WindowManager(id);
    }

    public WindowManager(int i) {
        id = i;
    }

    public void addView(View v, ViewGroup.LayoutParams p) {
        if (v.parent != null) {
            throw new IllegalArgumentException("already attached");
        }

        if (v == rejectOnce) {
            rejectOnce = null;

            throw new InvalidDisplayException();
        }

        attached.put(v, p);
        v.parent = this;
        addOrder.add(v);
        adds++;
    }

    public void updateViewLayout(View v, ViewGroup.LayoutParams p) {
        if (!attached.containsKey(v)) {
            throw new IllegalArgumentException("not attached");
        }

        attached.put(v, p);
        updates++;
    }

    public void removeView(View v) {
        if (attached.remove(v) == null) {
            throw new IllegalArgumentException("already removed");
        }

        v.parent = null;
        removes++;
    }

    public void removeViewImmediate(View v) {
        immediates++;
        removeView(v);
    }

    public void platformDisplayRemoval() {
        for (View v : attached.keySet()) {
            v.parent = null;
        }

        attached.clear();
    }
}
