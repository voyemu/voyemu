package android.hardware.camera2;

import android.os.Handler;
import android.view.Surface;

import java.util.List;

public class CameraDevice {
    public static final int TEMPLATE_PREVIEW = 1, TEMPLATE_STILL_CAPTURE = 2;
    public final String id;
    public boolean closed;
    public CameraCaptureSession session;

    CameraDevice(String id) {
        this.id = id;
    }

    public abstract static class StateCallback {
        public abstract void onOpened(CameraDevice camera);

        public abstract void onError(CameraDevice camera, int error);

        public abstract void onDisconnected(CameraDevice camera);
    }

    public CaptureRequest.Builder createCaptureRequest(int template) {
        return new CaptureRequest.Builder(template);
    }

    public void createCaptureSession(
            List<Surface> outputs, CameraCaptureSession.StateCallback callback, Handler handler) {
        session = new CameraCaptureSession(this, outputs);
        callback.onConfigured(session);
    }

    public void close() {
        closed = true;
    }
}
