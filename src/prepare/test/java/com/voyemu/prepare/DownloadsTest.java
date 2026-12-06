package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Map;

public final class DownloadsTest {
    public static void main(String[] args) throws Exception {
        // Only a gitiles text view is base64; a mirror of the same pinned bytes is served raw.
        StorageJsonTest.check(
                Downloads.gitilesText(
                        "https://android.googlesource.com/platform/prebuilts/build-tools/+/"
                                + "c0548a1a6126997440a0157f96c2c10c6623b1f0/linux-x86/bin/m4"
                                + "?format=TEXT"));
        StorageJsonTest.check(
                !Downloads.gitilesText(
                        "https://github.com/voyemu/voyemu-deps/releases/download/mirror-6/"
                                + "60bbcc7a2386-m4"));
        StorageJsonTest.check(!Downloads.gitilesText("https://example.invalid/file?format=TEXT"));
        Path root = Files.createTempDirectory("voyemu-downloads-test-").toRealPath();

        try {
            // The mirror holds no empty asset; an empty pin resolves without a request to its host.
            String empty = "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855";
            Path file =
                    Downloads.cached(
                            Map.of(
                                    "url",
                                    "https://fixture.invalid/" + empty + "-MODULE_LICENSE_MIT",
                                    "sha256",
                                    empty),
                            root.resolve("cache"),
                            1024,
                            false);
            StorageJsonTest.check(Files.isRegularFile(file) && Files.size(file) == 0);
        } finally {
            FilesSupport.removeOwnedTree(root);
        }

        System.out.println("Pinned download encoding and empty pins passed");
    }
}
