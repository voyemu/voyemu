package android.view;

import java.util.ArrayList;
import java.util.List;

public final class WindowManager implements ViewParent {
    public static class InvalidDisplayException extends RuntimeException {}

    public static class LayoutParams extends ViewGroup.LayoutParams {
        public int memoryType, type, x, y, gravity, format, flags;
        private CharSequence title;

        public void setTitle(CharSequence name) {
            title = name;
        }

        public CharSequence getTitle() {
            return title;
        }
    }

    public static final List<String> EVENTS = new ArrayList<>();
    public final int id;
    public boolean invalid;

    private WindowManager(int display) {
        id = display;
    }

    public static WindowManager create(int display) {
        return new WindowManager(display);
    }

    public void addView(View view, ViewGroup.LayoutParams params) {
        if (invalid) {
            throw new InvalidDisplayException();
        }

        if (view.parent != null) {
            throw new AssertionError("duplicate attach");
        }

        view.parent = this;
        record("add", params);
    }

    private void record(String action, ViewGroup.LayoutParams params) {
        LayoutParams p = (LayoutParams) params;

        EVENTS.add(action + ":" + id + ":" + p.type + ":" + p.getTitle() + ":" + p.memoryType);
    }

    public void updateViewLayout(View view, ViewGroup.LayoutParams params) {
        if (view.parent != this) {
            throw new AssertionError("update on wrong manager");
        }

        record("update", params);
    }

    public void removeView(View view) {
        if (view.parent == null) {
            throw new IllegalArgumentException();
        }

        if (view.parent != this) {
            throw new AssertionError("remove on wrong manager");
        }

        EVENTS.add("remove:" + id);
        view.parent = null;
    }

    public void removeViewImmediate(View view) {
        removeView(view);
    }
}
