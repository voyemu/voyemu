package android.hardware.camera2.params;

import android.graphics.ImageFormat;
import android.util.Size;

public class StreamConfigurationMap {
    public boolean jpeg;

    public Size[] getOutputSizes(int i) {
        return jpeg && i == ImageFormat.JPEG ? new Size[] {new Size(16, 16)} : null;
    }
}
