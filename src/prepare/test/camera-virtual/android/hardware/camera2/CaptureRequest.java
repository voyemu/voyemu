package android.hardware.camera2;

import android.view.Surface;

public record CaptureRequest(int template, Surface target) {
    public static class Builder {
        final int template;
        Surface target;

        Builder(int template) {
            this.template = template;
        }

        public void addTarget(Surface surface) {
            if (target != null) {
                throw new AssertionError("Unexpected second target");
            }

            target = surface;
        }

        public CaptureRequest build() {
            return new CaptureRequest(template, target);
        }
    }
}
