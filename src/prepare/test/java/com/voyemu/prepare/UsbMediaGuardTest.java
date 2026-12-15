package com.voyemu.prepare;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;
import java.util.zip.ZipFile;

/**
 * The Free 6.11.1 USB delta: the four dependent recipes exist with the exact OEM pins of the
 * profile inputs, the free731 USB guard validates and applies to the real QGAPI, Video and Gallery
 * of both firmware versions through the per-profile original pin, and foreign layouts, repeated
 * application, payload mismatches and foreign profile pins are all rejected. The recipes stay
 * unmounted in the steps of the Free 6.11.1 profile until the Navi delta lands: without the profile
 * opt-ins the preparation wiring keeps refusing them.
 */
public final class UsbMediaGuardTest {
    private static final String F611 = "free-11-chinese-20250710-6.11.1",
            F731 = "free-11-chinese-20260731-7.3.1";

    static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    private record Case(
            String profile,
            Path qgapi,
            Path video,
            Path gallery,
            String qgapiPin,
            String videoPin,
            String galleryPin) {

        String pin(Free731UsbGuard.Layout layout) {
            return switch (layout) {
                case QGAPI -> qgapiPin;
                case VIDEO -> videoPin;
                default -> galleryPin;
            };
        }

        Path file(Free731UsbGuard.Layout layout) {
            return switch (layout) {
                case QGAPI -> qgapi;
                case VIDEO -> video;
                default -> gallery;
            };
        }
    }

    private static byte[] slot(Path archive, String name) throws Exception {
        try (var zip = new ZipFile(archive.toFile())) {
            var entry = zip.getEntry(name);

            check(entry != null, "Missing " + name + " in " + archive);

            return zip.getInputStream(entry).readAllBytes();
        }
    }

    private static byte[] raw(Free731UsbGuard.Layout layout, Path file) throws Exception {
        return slot(
                file, layout == Free731UsbGuard.Layout.GALLERY ? "classes2.dex" : "classes.dex");
    }

    private static final class Input {
        final String pin;
        final String hash;
        final byte[] raw;

        Input(String pin, String hash, byte[] raw) {
            this.pin = pin;
            this.hash = hash;
            this.raw = raw;
        }
    }

    /** A profile-shaped wiring target over one pinned OEM input file. */
    private static class UsbTarget implements Recipes.Target {
        private final String pin;
        private final Input input;
        private final Free731UsbGuard.Layout expected;
        private final boolean derived;
        private byte[] patched;

        UsbTarget(String pin, Input input, Free731UsbGuard.Layout expected, boolean derived) {
            this.pin = pin;
            this.input = input;
            this.expected = expected;
            this.derived = derived;
        }

        @Override
        public int api() {
            return 30;
        }

        @Override
        public String abi() {
            return "arm64-v8a";
        }

        @Override
        public Path work() {
            throw new AssertionError("USB recipes never build artifacts");
        }

        @Override
        public Path output() {
            return null;
        }

        @Override
        public Map<String, Path> uses() {
            return Map.of();
        }

        @Override
        public void addDex(String source) {
            throw new AssertionError("USB recipes never add DEX sources");
        }

        @Override
        public void putEntry(Path source, String name) {
            throw new AssertionError("USB recipes never replace entries");
        }

        @Override
        public void removeEntry(String name) {
            throw new AssertionError("USB recipes never remove entries");
        }

        @Override
        public void useLibraries(List<String> names) {
            throw new AssertionError("USB recipes never request shared libraries");
        }

        @Override
        public String originalSha256() {
            return input.hash;
        }

        @Override
        public String originalPin() {
            return pin;
        }

        @Override
        public boolean derivedInput() {
            // 7.3.1 chains the visibility step onto the derived patched:services artifact;
            // 6.11.1 applies it to the direct Android system file pinned by its recipe.
            return derived;
        }

        @Override
        public void guardFree731Usb(Free731UsbGuard.Layout layout, boolean apply) throws Exception {
            check(layout == expected, "USB layout mismatch: " + layout + " vs " + expected);

            if (apply) {
                patched = Free731UsbGuard.apply(input.raw, layout);
            } else {
                Free731UsbGuard.checkInput(input.raw, layout);
            }
        }
    }

    private static Map<String, Object> recipe(Path root, String profile, String name)
            throws Exception {
        var path = root.resolve("profiles/" + profile + "/patches/" + name);
        var data = Json.object(Json.parse(Files.readString(path)));

        data.put("sourceSha256", FilesSupport.hash(path));

        return data;
    }

    private static Input input(Free731UsbGuard.Layout layout, Case item) throws Exception {
        var file = item.file(layout);
        var raw = raw(layout, file);

        return new Input(item.pin(layout), FilesSupport.hash(file), raw);
    }

    private static void checkLayoutRecipe(Path root, Case item, Free731UsbGuard.Layout layout)
            throws Exception {
        String recipe =
                switch (layout) {
                    case QGAPI -> "usb-port-metadata.json";
                    case VIDEO -> "usb-video-port-metadata.json";
                    default -> "usb-gallery-port-metadata.json";
                };
        String operation =
                switch (layout) {
                    case QGAPI -> "guardFree731UsbPort";
                    case VIDEO -> "guardFree731UsbVideoPort";
                    default -> "guardFree731UsbGalleryPort";
                };
        var data = recipe(root, item.profile, recipe);
        var calls = Json.list(data.get("calls"));

        check(Json.integer(data, "api") == 30, "USB recipe API");
        check(calls.size() == 1, "One USB call required");

        var call = Json.object(calls.getFirst());

        check(
                Json.str(call, "operation").equals(operation)
                        && Json.list(call.get("args")).isEmpty(),
                "Exact USB operation required");

        var pins = StepConstants.pins(Json.obj(data, "constants"));

        check(
                pins.size() == 1 && pins.getFirst().equals(item.pin(layout)),
                "Exact USB input pin required");

        var source = input(layout, item);
        var target = new UsbTarget(item.pin(layout), source, layout, false);

        check(source.hash.equals(source.pin), "Actual payload differs from its pin");
        Free731UsbGuard.checkInput(source.raw, layout);
        Recipes.apply(recipe, data, target);

        var patched = target.patched;

        check(
                patched != null && !java.util.Arrays.equals(patched, source.raw),
                "USB patch changed nothing");
        check(
                new String(patched, StandardCharsets.ISO_8859_1).contains("VoyemuUsbPort"),
                "USB port helper reference missing");

        for (var foreign :
                List.of(
                        Free731UsbGuard.Layout.QGAPI,
                        Free731UsbGuard.Layout.VIDEO,
                        Free731UsbGuard.Layout.GALLERY)) {
            if (foreign == layout) {
                continue;
            }

            try {
                Free731UsbGuard.checkInput(source.raw, foreign);
                check(false, "Foreign USB layout accepted: " + foreign);
            } catch (Failure allowed) {
                check(!allowed.getMessage().isEmpty(), "Foreign layout rejection");
            }
        }

        try {
            Free731UsbGuard.checkInput(patched, layout);
            check(false, "Repeated USB patch accepted");
        } catch (Failure allowed) {
            check(!allowed.getMessage().isEmpty(), "Repeated patch rejection");
        }

        try {
            Recipes.apply(
                    recipe,
                    data,
                    new UsbTarget(
                            "0000000000000000000000000000000000000000000000000000000000000000",
                            source,
                            layout,
                            false));
            check(false, "Foreign profile pin accepted");
        } catch (Failure allowed) {
            check(!allowed.getMessage().isEmpty(), "Foreign pin rejection");
        }
    }

    private static void checkServicesRecipe(Path root, Case item) throws Exception {
        var data = recipe(root, item.profile, "usb-mount-visibility.json");
        var calls = Json.list(data.get("calls"));

        check(Json.integer(data, "api") == 30, "USB recipe API");
        check(calls.size() == 1, "One USB call required");

        var call = Json.object(calls.getFirst());

        check(
                Json.str(call, "operation").equals("guardFree731UsbVisibility")
                        && Json.list(call.get("args")).isEmpty(),
                "Exact USB visibility operation required");
        // 7.3.1 chains the step onto the derived patched:services artifact and pins nothing;
        // 6.11.1 pins the direct Android system services file of the installed SDK base.
        var servicesPins = StepConstants.pins(Json.obj(data, "constants"));

        check(
                item.profile().endsWith("7.3.1")
                        ? servicesPins.isEmpty()
                        : servicesPins.equals(
                                java.util.List.of(
                                        "c6992cdc2a3e23d5aeb6ab77e7a7f6889cfcf5c262c6ed86825e6fcbf601681d")),
                "Exact services input pin policy required");

        var mount =
                FilesSupport.tree(
                                root.resolve(
                                        "profiles/"
                                                + item.profile()
                                                + "/patches/usb-mount-visibility/src"))
                        .keySet();

        check(
                mount.equals(
                        java.util.Set.of(
                                "com/voyemu/storage/UsbMountVisibility.java",
                                "compile-only/android/os/storage/DiskInfo.java",
                                "compile-only/android/os/storage/VolumeInfo.java")),
                "Exact USB mount helper files required");

        var port =
                FilesSupport.tree(
                                root.resolve(
                                        "profiles/"
                                                + item.profile()
                                                + "/patches/usb-port-metadata/src"))
                        .keySet();

        check(
                port.equals(java.util.Set.of("com/voyemu/qgapi/VoyemuUsbPort.java")),
                "Exact USB port helper files required");
    }

    private static void checkServicesBytes(Path root, Case item, Path services) throws Exception {
        boolean derived = item.profile().endsWith("7.3.1");
        var input =
                new Input(
                        "",
                        FilesSupport.hash(services),
                        NativeCore.entries(services).get("classes.dex"));
        var data = recipe(root, item.profile, "usb-mount-visibility.json");
        var target = new UsbTarget("", input, Free731UsbGuard.Layout.SERVICES, derived);

        Free731UsbGuard.checkInput(input.raw, Free731UsbGuard.Layout.SERVICES);
        Recipes.apply("usb-mount-visibility.json", data, target);

        var patched = target.patched;

        check(
                patched != null && !java.util.Arrays.equals(patched, input.raw),
                "USB visibility patch changed nothing");
        check(
                new String(patched, StandardCharsets.ISO_8859_1).contains("UsbMountVisibility"),
                "USB visibility helper reference missing");

        for (var foreign :
                List.of(
                        Free731UsbGuard.Layout.QGAPI,
                        Free731UsbGuard.Layout.VIDEO,
                        Free731UsbGuard.Layout.GALLERY)) {
            try {
                Free731UsbGuard.checkInput(input.raw, foreign);
                check(false, "Foreign USB layout accepted by services: " + foreign);
            } catch (Failure allowed) {
                check(!allowed.getMessage().isEmpty(), "Foreign services layout rejection");
            }
        }

        try {
            Free731UsbGuard.checkInput(patched, Free731UsbGuard.Layout.SERVICES);
            check(false, "Repeated USB visibility patch accepted");
        } catch (Failure allowed) {
            check(!allowed.getMessage().isEmpty(), "Repeated visibility patch rejection");
        }

        // A direct Android system input must never pass with an empty or foreign pin allowlist.
        if (!derived) {
            var foreignRaw =
                    new Input(
                            "",
                            item.pin(Free731UsbGuard.Layout.QGAPI),
                            input(Free731UsbGuard.Layout.QGAPI, item).raw);

            try {
                Recipes.apply(
                        "usb-mount-visibility.json",
                        data,
                        new UsbTarget("", foreignRaw, Free731UsbGuard.Layout.SERVICES, false));
                check(false, "Foreign services input accepted");
            } catch (Failure allowed) {
                check(
                        allowed.getMessage().contains("API30 original APK pin mismatch"),
                        "Foreign services input rejection: " + allowed.getMessage());
            }

            var constants = Json.object(data.get("constants"));

            for (var allowlist :
                    List.of(
                            java.util.List.of(),
                            java.util.List.of(
                                    "0000000000000000000000000000000000000000000000000000000000000000"))) {
                var mutable = new java.util.LinkedHashMap<String, Object>(data);
                var pinned = new java.util.LinkedHashMap<String, Object>(constants);

                pinned.put("original_sha256_allowlist", allowlist);
                mutable.put("constants", pinned);

                try {
                    Recipes.apply(
                            "usb-mount-visibility.json",
                            Json.object(mutable),
                            new UsbTarget("", input, Free731UsbGuard.Layout.SERVICES, false));
                    check(false, "Untrusted services input with " + allowlist + " accepted");
                } catch (Failure allowed) {
                    check(
                            allowed.getMessage().contains("API30 original APK pin mismatch"),
                            "Direct services pin mismatch rejection: " + allowed.getMessage());
                }
            }
        }
    }

    // Arguments: ROOT NEW QGAPI611 VIDEO611 GALLERY611 QGAPI731 VIDEO731 GALLERY731
    // [SERVICES]; the NEW directory token is unused, the OEM inputs are read directly from
    // their pinned names. SERVICES is optional: the services.jar of the installed
    // android-30 SDK base, extracted by the ordinary ANDROID token flow of run.cmake.
    public static void main(String[] arguments) throws Exception {
        Path root = Path.of(arguments[0]).toRealPath();
        var cases =
                List.of(
                        new Case(
                                F611,
                                Path.of(arguments[2]),
                                Path.of(arguments[3]),
                                Path.of(arguments[4]),
                                "e46d3e5db0cf932cd3a39654a2f95620f2668ada8fb32b904c1684f936eca510",
                                "ecc612fe82a008a91382ccdf993cd72c44840e186d0a00af9f0dbf9f2fbf2ae3",
                                "f716384510601971d1dc80a45304aac09e03530e5073c1497255b2cb810aae30"),
                        new Case(
                                F731,
                                Path.of(arguments[5]),
                                Path.of(arguments[6]),
                                Path.of(arguments[7]),
                                Free731UsbGuard.QGAPI_PIN,
                                Free731UsbGuard.VIDEO_PIN,
                                Free731UsbGuard.GALLERY_PIN));

        for (var item : cases) {
            for (var layout :
                    List.of(
                            Free731UsbGuard.Layout.QGAPI,
                            Free731UsbGuard.Layout.VIDEO,
                            Free731UsbGuard.Layout.GALLERY)) {
                checkLayoutRecipe(root, item, layout);
            }

            checkServicesRecipe(root, item);

            if (arguments.length >= 9) {
                checkServicesBytes(root, item, Path.of(arguments[8]));
            }
        }

        for (var mine : cases) {
            for (var other : cases) {
                if (mine.profile.equals(other.profile)) {
                    continue;
                }

                for (var layout :
                        List.of(
                                Free731UsbGuard.Layout.QGAPI,
                                Free731UsbGuard.Layout.VIDEO,
                                Free731UsbGuard.Layout.GALLERY)) {
                    var recipe =
                            switch (layout) {
                                case QGAPI -> "usb-port-metadata.json";
                                case VIDEO -> "usb-video-port-metadata.json";
                                default -> "usb-gallery-port-metadata.json";
                            };
                    var data = recipe(root, mine.profile, recipe);

                    check(
                            !StepConstants.admits(
                                    Json.obj(data, "constants"),
                                    FilesSupport.hash(other.file(layout))),
                            "Recipe admits the other version input");
                }
            }
        }

        System.out.println("Free USB recipes and guards verified for both firmware versions");
    }
}
