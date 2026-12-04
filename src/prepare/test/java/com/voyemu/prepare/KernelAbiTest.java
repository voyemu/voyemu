package com.voyemu.prepare;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.List;
import java.util.Map;

/**
 * The guest ABI of the API 28 development kernel recipe: its own without a stock base, the one of
 * the pinned stock kernel of the base otherwise, with the stock configuration, the enabled options
 * and the release name of that ABI. The synthetic recipe proves the selection; the real recipe of
 * the Android 9 generation proves the facts its x86_64 build relies on.
 */
public final class KernelAbiTest {
    private static void expect(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }

    private static Path write(Path file, String text) throws Exception {
        Files.createDirectories(file.getParent());
        Files.writeString(file, text, StandardCharsets.ISO_8859_1);

        return file;
    }

    private static String sha(Path file) throws Exception {
        return FilesSupport.hash(file);
    }

    private static void refused(Path recipe, Path base, String message) throws Exception {
        try {
            NativeCanKernel.describe(recipe, base);
        } catch (Failure expected) {
            expect(
                    expected.code.equals("NATIVE_CAN_KERNEL")
                            && expected.getMessage().contains(message),
                    "Unexpected failure: " + expected.getMessage());

            return;
        }

        throw new AssertionError("A stock base that differs from the pins selected an ABI");
    }

    public static void main(String[] args) throws Exception {
        Path root = Path.of(args[0]).toAbsolutePath();
        Path work = Path.of(args[1]).toAbsolutePath();
        Path recipe = Files.createDirectories(work.resolve("recipe"));
        Path base = Files.createDirectories(work.resolve("base"));
        Path arm = write(base.resolve("arm64-stock"), "arm64 stock kernel bytes\n");
        Path x86 = write(base.resolve("x86_64-stock"), "x86_64 stock kernel bytes\n");

        write(recipe.resolve("stock-embedded.config"), "CONFIG_A=y\n");
        write(recipe.resolve("stock-embedded-x86_64.config"), "CONFIG_B=y\n");
        String component =
                Json.write(
                        Map.of(
                                "schema",
                                1,
                                "kind",
                                "development-kernel-source",
                                "android_api",
                                28,
                                "abi",
                                "arm64-v8a",
                                "release_name",
                                "synthetic-09",
                                "freeze_pending",
                                false,
                                "source",
                                Map.of("commit", "0000000000000000000000000000000000000000"),
                                "stock",
                                Map.of(
                                        "arm64-v8a",
                                        Map.of(
                                                "kernel_sha256", sha(arm),
                                                "ramdisk_sha256",
                                                        sha(
                                                                write(
                                                                        base.resolve("ramdisk.img"),
                                                                        "initrd\n")),
                                                "config", "stock-embedded.config"),
                                        "x86_64",
                                        Map.of(
                                                "kernel_sha256", sha(x86),
                                                "config", "stock-embedded-x86_64.config",
                                                "enable", List.of("VIRTIO_INPUT")))));
        write(recipe.resolve("component.json"), component + "\n");

        // Without a base the recipe builds its own ABI from its own stock configuration.
        var own = NativeCanKernel.describe(recipe, null);
        expect(
                own.get("abi").equals("arm64-v8a")
                        && own.get("stock_config").equals("stock-embedded.config")
                        && own.get("release_name").equals("synthetic-09")
                        && ((List<?>) own.get("enable")).isEmpty(),
                "The recipe without a base must keep its own ABI: " + own);

        // The pinned stock kernel of the base selects the ABI, its configuration, its enabled
        // options and the release name with the ABI; a ramdisk pin is checked when declared.
        Files.copy(x86, base.resolve("kernel-ranchu"), StandardCopyOption.REPLACE_EXISTING);
        var selected = NativeCanKernel.describe(recipe, base);
        expect(
                selected.get("abi").equals("x86_64")
                        && selected.get("stock_config").equals("stock-embedded-x86_64.config")
                        && selected.get("release_name").equals("synthetic-09-x86_64")
                        && selected.get("enable").equals(List.of("VIRTIO_INPUT")),
                "The x86_64 stock kernel must select its ABI: " + selected);
        Files.copy(arm, base.resolve("kernel-ranchu"), StandardCopyOption.REPLACE_EXISTING);
        expect(
                NativeCanKernel.describe(recipe, base).get("release_name").equals("synthetic-09"),
                "The arm64 stock kernel must keep the release without an ABI suffix");
        write(base.resolve("ramdisk.img"), "another initrd\n");
        refused(recipe, base, "Stock ramdisk differs");

        // A stock kernel of another image selects nothing.
        write(base.resolve("kernel-ranchu"), "another stock kernel\n");
        refused(recipe, base, "Stock kernel differs");

        // The real recipe of the Android 9 generation: the arm64 stock kernel is the one the
        // profiles pin as their clean base, and the x86_64 stock configuration carries what the
        // A9 deviations and the profile's virtio input need.
        Path real = root.resolve("profiles/common-qinggan-09/components/kernel");
        var realComponent =
                Json.object(Json.parse(Files.readString(real.resolve("component.json"))));
        var stock = Json.obj(realComponent, "stock");

        for (var profile :
                List.of("free-09-chinese-20260106-6.0.3", "free-09-chinese-20221230-nxp-rc45")) {
            var definition =
                    Json.object(
                            Json.parse(
                                    Files.readString(
                                            root.resolve(
                                                    "profiles/" + profile + "/profile.json"))));
            // The stock kernel of the recipe is the stock kernel of the profiles' clean base.
            String cleanKernel =
                    Json.obj(Json.obj(Json.obj(definition, "android"), "clean_base"), "boot_files")
                            .get("kernel-ranchu")
                            .toString();
            expect(
                    cleanKernel.equals(
                            Json.str(Json.object(stock.get("arm64-v8a")), "kernel_sha256")),
                    "The arm64 stock kernel of the recipe differs from the clean base of "
                            + profile);
        }

        String x86Config = Files.readString(real.resolve("stock-embedded-x86_64.config"));
        String armConfig = Files.readString(real.resolve("stock-embedded.config"));

        for (String line : x86Config.lines().toList()) {
            expect(
                    line.isEmpty() || line.startsWith("#") || line.matches("CONFIG_[A-Z0-9_]+=.*"),
                    "Unexpected x86_64 stock configuration line: " + line);
        }

        for (String required :
                List.of(
                        "CONFIG_CRYPTO_USER=y",
                        "CONFIG_SECURITY_SELINUX=y",
                        "CONFIG_MODVERSIONS=y",
                        "CONFIG_SCSI=y",
                        "CONFIG_BLK_DEV_SD=y",
                        "CONFIG_USB_STORAGE=y",
                        "CONFIG_BINFMT_MISC=y",
                        "# CONFIG_VIRTIO_INPUT is not set")) {
            expect(x86Config.contains("\n" + required + "\n"), "x86_64 stock lacks " + required);
        }

        expect(armConfig.contains("\nCONFIG_VIRTIO_INPUT=y\n"), "arm64 stock has virtio input");
        expect(
                Json.list(Json.object(stock.get("x86_64")).get("enable"))
                        .equals(List.of("VIRTIO_INPUT")),
                "The x86_64 recipe enables the virtio input the arm64 stock kernel has");
        System.out.println("kernel ABI selection and the Android 9 stock configurations passed");
    }
}
