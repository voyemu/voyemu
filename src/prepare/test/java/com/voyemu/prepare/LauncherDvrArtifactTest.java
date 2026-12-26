package com.voyemu.prepare;

import com.android.apksig.ApkVerifier;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

public final class LauncherDvrArtifactTest {
    static final String PROFILE = "free-11-chinese-20260731-7.3.1";
    private static final String SIGNED_CHECKS =
            " steps plan/apply, navigation, iQIYI, BT, helpers and platform signing; SHA-256 ";

    static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    public static void main(String[] a) throws Exception {
        Path root = Path.of(a[0]).toRealPath();

        if (a.length == 3) {
            String bound = OemApkInputs.selectedProfileId();

            if (bound != null && !bound.equals(PROFILE)) {
                System.out.println("SKIP " + PROFILE + ": the selected kit is not this profile");
                System.exit(77);
            }

            run(root, Path.of(a[1]).toRealPath(), Path.of(a[2]).toAbsolutePath(), PROFILE);

            return;
        }

        Path work = Path.of(a[1]).toRealPath();
        // The operator-selected source mode of the fetch library or the exact originals directory:
        // the imported copies are never read in place of an explicit selection.
        boolean fetch =
                !System.getenv().getOrDefault("VOYEMU_FETCH_ROOT", "").isEmpty()
                        || !System.getenv().getOrDefault("VOYEMU_ORIGINALS_DIR", "").isEmpty();

        if (!fetch && !OemStockApksTest.hasSigningInputs(root)) {
            System.exit(77);
        }

        Path request = OemApkInputs.toolsRequest(root, work);
        int checked = 0;
        String bound = OemApkInputs.selectedProfileId();

        for (String id : List.of(a[2], a[3])) {
            if (bound != null && !bound.equals(id)) {
                System.out.println("SKIP " + id + ": the selected kit is not this profile");
                continue;
            }

            if (!fetch
                    && !Files.isRegularFile(
                            root.resolve(".local/profiles/" + id + "/originals/Launcher.apk"))) {
                System.out.println("SKIP " + id + ": Launcher absent");
                continue;
            }

            run(root, request, work.resolve(id), id);
            checked++;
        }

        if (checked == 0) {
            System.exit(77);
        }
    }

    private static void run(Path root, Path request, Path work, String id) throws Exception {
        var selected = Json.obj(Json.object(Json.parse(Files.readString(request))), "tools");
        var sign = Json.obj(selected, "signing");
        var platform = Json.obj(selected, "platform");
        var registry = new ProfileRegistry(root, id);
        var profile = registry.get(id);
        boolean pinned = id.equals(PROFILE);
        var steps =
                pinned
                        ? List.of(
                                "framework-libraries.json",
                                "api30-launcher-power.json",
                                "api30-aqy-provider.json",
                                "api30-launcher-canbus.json",
                                LauncherDvrGuard.NAME + ".json",
                                WidgetBtMusicGuard.NAME + ".json",
                                NavigationOwnerGuard.NAME + ".json")
                        : List.of(
                                "api30-launcher-power.json",
                                "api30-aqy-provider.json",
                                LauncherDvrGuard.NAME + ".json",
                                "api30-launcher-canbus.json",
                                WidgetBtMusicGuard.NAME + ".json",
                                NavigationOwnerGuard.NAME + ".json");

        check(
                Json.obj(Json.obj(profile.data(), "patches"), "Launcher")
                        .get("steps")
                        .equals(steps),
                "exact Launcher recipe chain");
        var storage =
                new Storage(
                        root.resolve(".local"),
                        work.resolve("config"),
                        work.resolve("cache"),
                        work.resolve("state"),
                        work.resolve("run"),
                        work.resolve("logs"));
        var tools =
                new Toolchains(
                        storage,
                        Json.object(
                                Json.parse(
                                        Files.readString(root.resolve("src/app/toolchain.json")))),
                        Path.of(Json.str(selected, "sdk")),
                        Path.of(Json.str(sign, "key")),
                        Path.of(Json.str(sign, "certificate")),
                        Path.of(Json.str(platform, "file")));
        var log = new ArrayList<String>();
        var artifacts =
                new Artifacts(
                        new Artifacts.PatchedProfile(
                                profile, ProfileRegistry.patchMetadata(profile)),
                        storage,
                        tools,
                        root.resolve("profiles/" + id),
                        work,
                        p -> {
                            throw new AssertionError("unexpected Android read " + p);
                        },
                        log::add);
        Path originals = OemApkInputs.originals(root, profile);
        artifacts.useOriginal("Launcher", originals);
        Path apk = artifacts.resolve("patched:Launcher");
        var expected = new ArrayList<String>();

        for (int pass = 0; pass < 2; pass++) {
            for (var step : steps) {
                expected.add("Applying patch Launcher: " + step);
            }
        }

        check(log.equals(expected), "two pass recipe plan/apply");
        var entries = NativeCore.entries(apk);
        byte[] dexBytes = entries.get("classes2.dex");

        if (!pinned) {
            String select = LauncherDvrGuard.HELPER + "->select(I)I";
            check(
                    LauncherDvrRecomputedTest.calls(
                                            dexBytes, LauncherDvrGuard.OWNER, "generateApp", select)
                                    == 2
                            && LauncherDvrRecomputedTest.calls(
                                            dexBytes,
                                            LauncherDvrGuard.OWNER,
                                            "generateHomeCardApp",
                                            select)
                                    == 1
                            && LauncherDvrRecomputedTest.calls(
                                            dexBytes,
                                            LauncherDvrGuard.ROUTE,
                                            "startAppBySubType",
                                            LauncherDvrGuard.HELPER
                                                    + "->useService(Ljava/lang/Object;)Z")
                                    == 1,
                    "DVR selectors and service route");
        } else {
            var classes = LauncherDvrGuard.classes(dexBytes);

            for (String name : LauncherDvrGuard.Pinned.METHODS) {
                long calls = 0;

                for (var i :
                        LauncherDvrGuard.Pinned.method(classes, name)
                                .getImplementation()
                                .getInstructions()) {
                    if (i instanceof org.jf.dexlib2.iface.instruction.ReferenceInstruction r
                            && r.getReference()
                                    .toString()
                                    .equals(LauncherDvrGuard.HELPER + "->select(I)I")) {
                        calls++;
                    }
                }

                check(calls == 1, "DVR selector missing");
            }
        }

        boolean helper = false;

        for (var e : entries.entrySet()) {
            if (e.getKey().matches("classes[0-9]+\\.dex")) {
                var dex = LauncherDvrGuard.classes(e.getValue());

                if (dex.containsKey(LauncherDvrGuard.HELPER)) {
                    helper = true;
                }
            }
        }

        check(helper, "compiled helper missing");
        var navigation = LauncherDvrGuard.classes(entries.get("classes5.dex"));
        check(
                navigation.containsKey("Lcom/voyemu/output/NavigationOwner;")
                        && navigation.containsKey("Lcom/voyemu/output/ActivitySnapshot;"),
                "navigation owner helper missing");
        byte[] original = LauncherCanbusGuard.original(originals.resolve("Launcher.apk"));
        SignedNavigationTest.verify(original, dexBytes);
        SignedWidgetTest.check(original, dexBytes);
        Api30AqyProviderGuardTest.verify(
                AqyProviderGuard.method(original), AqyProviderGuard.method(dexBytes));
        var verified =
                new ApkVerifier.Builder(apk.toFile())
                        .setMinCheckedPlatformVersion(30)
                        .build()
                        .verify();
        check(
                verified.isVerified()
                        && verified.getSignerCertificates().size() == 1
                        && NativeCore.hash(verified.getSignerCertificates().get(0).getEncoded())
                                .equals(
                                        "c8a2e9bccf597c2fb6dc66bee293fc13f2fc47ec77bc6b2b0d52c11f51192ab8"),
                "platform signature");
        System.out.println(
                "PASS "
                        + id
                        + " Launcher 2 x "
                        + steps.size()
                        + SIGNED_CHECKS
                        + FilesSupport.hash(apk));
    }
}
