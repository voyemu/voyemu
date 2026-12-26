package android.hardware.camera2;

import java.util.LinkedHashMap;
import java.util.Map;

public class CameraManager {
    public final Map<String, CameraCharacteristics> cameras = new LinkedHashMap<>();

    public CameraDevice opened;

    public void openCamera(
            String id, CameraDevice.StateCallback callback, android.os.Handler handler) {
        opened = new CameraDevice(id);
        callback.onOpened(opened);
    }

    public String[] getCameraIdList() throws CameraAccessException {
        return cameras.keySet().toArray(new String[0]);
    }

    public CameraCharacteristics getCameraCharacteristics(String id) {
        return cameras.get(id);
    }
}
