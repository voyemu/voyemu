package com.voyemu.prepare;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import java.util.zip.ZipFile;

public final class SettingsManifestTest {
    static void check(boolean b, String s) {
        if (!b) {
            throw new AssertionError(s);
        }
    }

    interface Action {
        void run() throws Exception;
    }

    static void reject(Action a) throws Exception {
        boolean denied = false;

        try {
            a.run();
        } catch (Failure e) {
            check(e.code.equals("SETTINGS_MANIFEST"), "exact failure");
            denied = true;
        }

        check(denied, "inverse accepted");
    }

    public static void main(String[] a) throws Exception {
        Path apk = Path.of(a[0]), job = Path.of(a[1]);
        Map<String, Object> constants = Map.of(StepConstants.PINS, List.of(FilesSupport.hash(apk)));
        byte[] raw;

        try (var z = new ZipFile(apk.toFile())) {
            raw = z.getInputStream(z.getEntry("AndroidManifest.xml")).readAllBytes();
        }

        check(
                SettingsManifest.versionCode(new byte[16]) == -1,
                "foreign bytes have no versionCode");
        SettingsManifest.validateOriginal(constants, 30, apk, raw);

        // Builds with and without QGVehicle.jar map different framework library sets.
        for (List<String> libraries :
                List.of(List.of("QGAPI", "QGMOD"), List.of("QGAPI", "QGMOD", "QGVehicle"))) {
            byte[] mapped = ManifestLibraries.add(raw, libraries),
                    out = SettingsManifest.apply(constants, 30, apk, mapped);
            int at = SettingsManifest.versionCode(mapped);
            check(
                    at > 0
                            && at == SettingsManifest.versionCode(out)
                            && out.length == mapped.length
                            && ByteBuffer.wrap(mapped).order(ByteOrder.LITTLE_ENDIAN).getInt(at)
                                    == 1
                            && ByteBuffer.wrap(out).order(ByteOrder.LITTLE_ENDIAN).getInt(at) == 2,
                    "monotonic 1->2 for " + libraries);

            for (int i = 0; i < mapped.length; i++) {
                if (i != at) {
                    check(mapped[i] == out[i], "foreign manifest byte " + i);
                }
            }

            check(
                    Arrays.equals(
                            Arrays.copyOfRange(mapped, at + 1, at + 4),
                            Arrays.copyOfRange(out, at + 1, at + 4)),
                    "only one typed data byte changed");
            reject(() -> SettingsManifest.apply(constants, 29, apk, mapped));
            reject(() -> SettingsManifest.apply(constants, 30, apk, out));
            reject(() ->
                    SettingsManifest.apply(
                            constants, 30, apk.resolveSibling("SystemService.apk"), mapped));
        }

        String report =
                """
                mapped_v1_to_v2=PASS
                library_sets=2
                only_typed_version_data_byte_changed=1
                all_other_manifest_bytes_identical=true
                inverse_guards=7
                """;
        Files.writeString(job.resolve("manifest-regression-receipt.txt"), report);
        System.out.print(report);
    }
}
