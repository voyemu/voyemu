package com.voyemu.camera;

import static com.voyemu.camera.BackCameraProbeTest.camera;
import static com.voyemu.camera.BackCameraProbeTest.check;

import android.hardware.camera2.CameraManager;
import android.media.CamcorderProfile;
import android.media.ImageReader;
import android.view.Surface;

import androidx.camera.video.Quality;

import com.voyemu.camera.BackCameraProbeTest.Info;
import com.voyemu.passion.dvr.PassionDvrCamera;

import java.awt.image.BufferedImage;
import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.util.List;

import javax.imageio.ImageIO;

public final class DvrPreviewTest {
    private int status = -1;

    public void onPreStatusChange(int state) {
        status = state;
    }

    static void run(CameraManager manager) throws Exception {
        var client = new DvrPreviewTest();
        var preview = new Surface();
        var front = new Info("0");
        var back = new Info("7");
        var original = List.of(front);
        var empty = List.of();
        var jpeg = new ByteArrayOutputStream();

        ImageIO.setUseCache(false);
        check(ImageIO.write(new BufferedImage(16, 16, BufferedImage.TYPE_INT_RGB), "jpeg", jpeg));
        ImageReader.frame = jpeg.toByteArray();
        CamcorderProfile.cameraId = 7;
        CamcorderProfile.hd = true;

        for (boolean reverse : List.of(false, true)) {
            manager.cameras.clear();

            if (reverse) {
                manager.cameras.put("7", camera(1, true));
            }

            manager.cameras.put("0", camera(0, true));
            manager.cameras.put("3", camera(1, false));

            if (!reverse) {
                manager.cameras.put("7", camera(1, true));
            }

            var candidates = reverse ? List.of(back, front) : List.of(front, back);
            check(BackCameraProbe.selectId("0").equals("7"));
            check(BackCameraProbe.preferredQuality(Quality.FHD) == Quality.HD);
            check(DvrBackCamera.capability(-1) == 1);
            check(DvrBackCamera.select(candidates, empty).equals(List.of(back)));
            check(DvrBackCamera.select(candidates, original) == original);
            check(DvrBackCamera.select(List.of(back, back), empty) == empty);
            check(PassionDvrCamera.takePicture(client) == null);
            client.status = -1;
            check(PassionDvrCamera.startPreview(client, preview));
            var device = manager.opened;
            check(
                    client.status == 1
                            && device.id.equals("7")
                            && device.session.repeating == preview);
            byte[] picture = PassionDvrCamera.takePicture(client);
            check(java.util.Arrays.equals(picture, ImageReader.frame));
            check(ImageIO.read(new ByteArrayInputStream(picture)).getWidth() == 16);
            check(PassionDvrCamera.stopPreview(client));
            check(
                    device.closed
                            && device.session.repeating == null
                            && PassionDvrCamera.takePicture(client) == null);
        }

        for (String first : List.of("7", "8")) {
            manager.cameras.clear();
            manager.cameras.put(first, camera(1, true));
            manager.cameras.put(first.equals("7") ? "8" : "7", camera(1, true));
            check(BackCameraProbe.isSupported());
            check(DvrBackCamera.capability(-1) == -1);
            check(DvrBackCamera.select(List.of(front, back), empty) == empty);
            manager.opened = null;
            client.status = -1;

            if (PassionDvrCamera.startPreview(client, preview)) {
                throw new AssertionError("Ambiguous BACK opened: " + manager.opened.id);
            }

            check(client.status == 0 && manager.opened == null);
            check(PassionDvrCamera.takePicture(client) == null);
        }

        manager.cameras.clear();
        manager.cameras.put("0", camera(0, true));

        for (boolean noJpeg : List.of(false, true)) {
            if (noJpeg) {
                manager.cameras.put("3", camera(1, false));
            }

            client.status = -1;
            check(!BackCameraProbe.isSupported());
            check(DvrBackCamera.capability(-1) == -1);
            check(!PassionDvrCamera.startPreview(client, preview) && client.status == 0);
            check(manager.opened == null && PassionDvrCamera.takePicture(client) == null);
        }

        manager.cameras.clear();
        manager.cameras.put("7", camera(1, true));
        check(PassionDvrCamera.startPreview(client, preview) && client.status == 1);
        check(manager.opened.id.equals("7") && PassionDvrCamera.stopPreview(client));
        System.out.println(
                "PASS synthetic BACK 7, HD, DVR selector, Passion preview requests, JPEG, stop and"
                        + " no stream");
    }
}
