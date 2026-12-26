package android.hardware.camera2;

import android.os.Handler;
import android.view.Surface;

import java.util.List;

public class CameraCaptureSession {
    public abstract static class StateCallback {
        public abstract void onConfigured(CameraCaptureSession session);

        public abstract void onConfigureFailed(CameraCaptureSession session);
    }

    final CameraDevice device;
    final List<Surface> outputs;
    public Surface repeating;

    CameraCaptureSession(CameraDevice device, List<Surface> outputs) {
        this.device = device;
        this.outputs = outputs;
    }

    public CameraDevice getDevice() {
        return device;
    }

    public void setRepeatingRequest(CaptureRequest request, Object callback, Handler handler) {
        if (request.template() != CameraDevice.TEMPLATE_PREVIEW
                || !outputs.contains(request.target())) {
            throw new AssertionError("Invalid preview");
        }

        repeating = request.target();
    }

    public void capture(CaptureRequest request, Object callback, Handler handler) {
        if (request.template() != CameraDevice.TEMPLATE_STILL_CAPTURE
                || !outputs.contains(request.target())) {
            throw new AssertionError("Invalid still");
        }

        request.target().capture();
    }

    public void close() {
        repeating = null;
    }
}
