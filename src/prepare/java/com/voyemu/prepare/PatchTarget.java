package com.voyemu.prepare;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.security.NoSuchAlgorithmException;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeSet;

/** Recipe target over one patched artifact step: DEX classes, APK entries and helper DEX. */
final class PatchTarget implements Recipes.Target {
    /** State shared by every step of one patched artifact. */
    record Patch(
            ProfileRegistry.Profile profile,
            int api,
            String abi,
            Toolchains tools,
            String type,
            String reference,
            Path input,
            Path dir,
            Path decoded,
            Map<String, Path> uses,
            Map<String, byte[]> entries,
            DexClasses dex,
            Map<String, Set<String>> classSets,
            List<Path> added,
            Map<String, byte[]> donorSlots) {}

    private final ProfileRegistry.Profile profile;
    private final int api;
    private final String abi;
    private final Toolchains tools;
    private final String type, reference;
    private final Path input, dir, decoded, stepRoot;
    private final Map<String, Path> uses;
    private final Map<String, byte[]> entries;
    private final DexClasses dex;
    private final Map<String, Set<String>> classSets;
    private final List<Path> added;
    private final Map<String, byte[]> donorSlots;
    private final Map<String, Object> constants;
    private final boolean planValidation;

    PatchTarget(Patch patch, Path stepRoot, Map<String, Object> constants, boolean planValidation) {
        profile = patch.profile();
        api = patch.api();
        abi = patch.abi();
        tools = patch.tools();
        type = patch.type();
        reference = patch.reference();
        input = patch.input();
        dir = patch.dir();
        decoded = patch.decoded();
        uses = patch.uses();
        entries = patch.entries();
        dex = patch.dex();
        classSets = patch.classSets();
        added = patch.added();
        donorSlots = patch.donorSlots();
        this.stepRoot = stepRoot;
        this.constants = Map.copyOf(constants);
        this.planValidation = planValidation;
    }

    @Override
    public String profile() {
        return profile.referenceProfile();
    }

    @Override
    public Map<String, Object> constants() {
        return constants;
    }

    @Override
    public int api() {
        return api;
    }

    @Override
    public String abi() {
        return abi;
    }

    @Override
    public Path work() {
        return decoded;
    }

    @Override
    public DexClasses dex() {
        Failure.require(
                dex != null, "PATCH_OPERATION_UNSUPPORTED", "Method edits require API28 DEX", 5);

        return dex;
    }

    @Override
    public Path output() {
        return type.equals("file") ? decoded.resolve("output") : null;
    }

    @Override
    public Map<String, Path> uses() {
        return uses;
    }

    @Override
    public Path stepRoot() {
        return stepRoot;
    }

    @Override
    public String originalSha256() {
        try {
            return FilesSupport.hash(input);
        } catch (IOException | NoSuchAlgorithmException error) {
            throw new Failure("PATCH_INPUT", "Could not verify original artifact", 5);
        }
    }

    @Override
    public String originalPin() {
        return originalPin(reference);
    }

    @Override
    public String originalPin(String artifact) {
        Failure.require(
                artifact.startsWith("original:"),
                "PATCH_SOURCE",
                "Profile original reference required",
                3);
        Object original =
                Json.obj(profile.data(), "original").get(artifact.substring("original:".length()));
        Failure.require(
                original instanceof Map<?, ?>, "PATCH_SOURCE", "Unknown profile original", 3);

        return Json.str(Json.object(original), "sha256");
    }

    @Override
    public boolean derivedInput() {
        return reference.startsWith("component:") || reference.startsWith("patched:");
    }

    @Override
    public void addDex(String relative) throws Exception {
        Path source = Storage.confined(stepRoot, relative);
        Path output =
                GuestJava.dex(
                        new GuestJava.Unit(source, api),
                        tools.platform(),
                        dir.resolve("helper-" + added.size()));

        added.addAll(FilesSupport.tree(output).values());
    }

    @Override
    public void putEntry(Path source, String name) throws Exception {
        NativeCore.safeEntry(name);
        Failure.require(
                !name.endsWith(".dex")
                        && !name.equals("AndroidManifest.xml")
                        && !name.equals("resources.arsc")
                        && !name.startsWith("res/")
                        && !DexOperations.signatureEntry(name),
                "PATCH_ENTRY_FORBIDDEN",
                "Protected APK entry",
                5);

        if (name.startsWith("lib/")) {
            Artifacts.elf(source, abi);
        } else {
            Failure.require(
                    name.equals("assets/voyemu-camera-capabilities.json")
                            && Files.size(source) <= 4096,
                    "PATCH_ENTRY_FORBIDDEN",
                    "Only the registered camera contract asset is" + " supported",
                    5);
        }

        entries.put(name, Files.readAllBytes(source));
    }

    @Override
    public void addTranslatedQingganRuntime(String inputReference, boolean apply) throws Exception {
        var android = Json.obj(profile.data(), "android");

        if (!Json.str(android, "package").endsWith(";x86_64")) {
            return;
        }

        var target = Json.obj(profile.data(), "target");
        String entry = "lib/arm64-v8a/libqg_runtime.so";
        Path library = uses.get("component:qg-runtime-arm64");
        Failure.require(
                api == 30
                        && profile.platform().equals("qinggan11")
                        && profile.board().equals("8155")
                        && type.equals("apk")
                        && reference.equals(inputReference)
                        && abi.equals("arm64-v8a")
                        && abi.equals(target.get("oemRecipeAbi"))
                        && "x86_64".equals(target.get("guestAbi"))
                        && "android-30-x86_64".equals(android.get("native_bridge"))
                        && library != null
                        && entries.keySet().stream()
                                .noneMatch(n -> n.endsWith("/libqg_runtime.so")),
                "PATCH_NATIVE_RUNTIME",
                "Expected the pinned translated OEM APK and its ARM64 runtime",
                5);
        Artifacts.elf(library, abi);

        if (apply) {
            putEntry(library, entry);
        }
    }

    @Override
    public void verifyPinnedEntry(String name, String pin) throws Exception {
        Artifacts.verifyPinnedNativeEntry(entries, name, pin);
    }

    @Override
    public void removeEntry(String name) {
        Failure.require(
                name.startsWith("lib/") && entries.containsKey(name),
                "PATCH_ENTRY_FORBIDDEN",
                "Expected removable native entry",
                5);
        entries.remove(name);
    }

    @Override
    public void addNxpPhoneProvider() throws Exception {
        Failure.require(
                api == 28,
                "PATCH_PROFILE_UNSUPPORTED",
                "NXP Phone provider requires Android API 28",
                5);
        entries.put("AndroidManifest.xml", PhoneManifest.add(entries.get("AndroidManifest.xml")));
        addDex("nxp-phone-provider/src");
    }

    @Override
    public void addPhoneProvider() throws Exception {
        Failure.require(
                api == 28,
                "PATCH_PROFILE_UNSUPPORTED",
                "A9 Phone provider requires Android API 28",
                5);
        entries.put(
                "classes.dex",
                Api28PhoneCallWindowGuard.apply(
                        profile.referenceProfile(), api, input, entries.get("classes.dex")));
        entries.put("AndroidManifest.xml", PhoneManifest.add(entries.get("AndroidManifest.xml")));
        addDex("phone-provider/src");
    }

    @Override
    public void useLibraries(List<String> names) throws Exception {
        entries.put(
                "AndroidManifest.xml",
                ManifestLibraries.add(entries.get("AndroidManifest.xml"), names));
    }

    @Override
    public void guardPhoneProvider(boolean apply) throws Exception {
        Path source = PhoneProviderGuard.source(profile, constants);
        byte[] manifest =
                PhoneProviderGuard.manifest(
                        constants, api, abi, input, entries.get("AndroidManifest.xml"));

        if (!apply) {
            PhoneCallWindowGuard.validateOriginal(
                    constants, api, input, entries.get("classes.dex"));
        }

        if (apply) {
            byte[] window =
                    PhoneCallWindowGuard.apply(constants, api, input, entries.get("classes.dex"));
            entries.put("classes.dex", PhoneDisconnectGuard.apply(constants, api, input, window));
            entries.put("AndroidManifest.xml", manifest);
            Path dex =
                    PhoneProviderGuard.compile(
                            source, tools.platform(), dir.resolve("phone-provider-helper"));
            added.addAll(FilesSupport.tree(dex).values());
        }
    }

    @Override
    public void guardAudioPolicy(boolean apply) throws Exception {
        Path helper = AudioPolicyGuard.helperSource();

        AudioPolicyGuard.validateHelperSources(helper);
        AudioPolicyGuard.require(entries.containsKey("lib/armeabi/libqg_audio_jni.so"));

        if (apply) {
            entries.put(
                    "classes.dex",
                    AudioPolicyGuard.apply(constants, api, abi, input, entries.get("classes.dex")));
            entries.remove("lib/armeabi/libqg_audio_jni.so");
            Path output =
                    GuestJava.dex(
                            new GuestJava.Unit(helper, api),
                            tools.platform(),
                            dir.resolve("audio-helper-java"));
            added.addAll(FilesSupport.tree(output).values());
        } else {
            AudioPolicyGuard.validate(constants, api, abi, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardAudioConsumer(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    AudioPolicyConsumerGuard.apply(
                            constants, api, abi, input, entries.get("classes.dex")));
        } else {
            AudioPolicyConsumerGuard.validate(
                    constants, api, abi, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardIvokaBoot(boolean apply) throws Exception {
        String helper = "api30-ivoka-boot/src";
        var names = List.of("classes2.dex", "classes3.dex");

        Failure.require(
                profile.platform().equals("qinggan11")
                        && api == 30
                        && Set.of("arm64-v8a", "x86_64").contains(abi)
                        && type.equals("apk")
                        && reference.equals("original:Ivoka")
                        && entries.keySet().containsAll(names)
                        && FilesSupport.tree(Storage.confined(stepRoot, helper))
                                .keySet()
                                .equals(Set.of("com/voyemu/ivoka/BootNotice.java")),
                "PATCH_SOURCE",
                "Ivoka boot DEX and helper required",
                3);
        var classes = new DexClasses(entries, names, api);
        String hook = "Lcom/voyemu/ivoka/BootNotice;->";
        classes.edit(
                List.of(
                        new DexEdits.MethodEdit(
                                "Lcom/qinggan/ivoka/VoiceApplication;->onCreate()V",
                                null,
                                List.of(
                                        DexEdits.Edit.after(
                                                List.of(
                                                        "invoke-static {p0},"
                                                            + " Lcom/qinggan/ivoka/utils/BaseUtil;->startWindowService(Landroid/content/Context;)V"),
                                                List.of(
                                                        "invoke-static {}, "
                                                                + hook
                                                                + "requested()V")))),
                        new DexEdits.MethodEdit(
                                "Lcom/qinggan/ivoka/VoiceApplication$BootCompleteReceiver;->onReceive(Landroid/content/Context;Landroid/content/Intent;)V",
                                null,
                                List.of(
                                        DexEdits.Edit.before(
                                                List.of("return-void"),
                                                List.of(
                                                        "invoke-static {p2}, "
                                                                + hook
                                                                + "received(Landroid/content/Intent;)V")))),
                        new DexEdits.MethodEdit(
                                "Lcom/qinggan/ivoka/service/WindowService;->onCreate()V",
                                null,
                                List.of(
                                        DexEdits.Edit.after(
                                                List.of(
                                                        "invoke-super {p0},"
                                                            + " Landroid/app/Service;->onCreate()V"),
                                                List.of(
                                                        "invoke-static {p0}, "
                                                                + hook
                                                                + "created(Landroid/app/Service;)V")))),
                        new DexEdits.MethodEdit(
                                "Lcom/qinggan/qingai/ivoka/adapter/IvokaAdapter;->startServiceForeground(Landroid/app/Service;)V",
                                null,
                                List.of(
                                        new DexEdits.Edit(
                                                List.of(
                                                        "const-string v1, \"40\"",
                                                        "if-eqz v0, :cond_3c",
                                                        "new-instance v2,"
                                                            + " Landroid/app/NotificationChannel;",
                                                        "const/4 v3, 0x3",
                                                        "const-string v4, \"WindowService"
                                                                + " Service\"",
                                                        "invoke-direct {v2, v1, v4, v3},"
                                                            + " Landroid/app/NotificationChannel;-><init>(Ljava/lang/String;Ljava/lang/CharSequence;I)V",
                                                        "invoke-virtual {v0, v2},"
                                                            + " Landroid/app/NotificationManager;->createNotificationChannel(Landroid/app/NotificationChannel;)V",
                                                        "new-instance v2,"
                                                            + " Landroid/app/Notification$Builder;",
                                                        "invoke-direct {v2, p1, v1},"
                                                            + " Landroid/app/Notification$Builder;-><init>(Landroid/content/Context;Ljava/lang/String;)V",
                                                        "move-object v1, v2",
                                                        "const/4 v2, 0x2",
                                                        "invoke-virtual {v1},"
                                                            + " Landroid/app/Notification$Builder;->build()Landroid/app/Notification;",
                                                        "move-result-object v3",
                                                        "invoke-virtual {p1, v2, v3},"
                                                            + " Landroid/app/Service;->startForeground(ILandroid/app/Notification;)V"),
                                                11,
                                                0,
                                                List.of(
                                                        "invoke-static {p1, v1}, "
                                                                + hook
                                                                + "prepare(Landroid/app/Service;Landroid/app/Notification$Builder;)V"),
                                                false)))));

        if (apply) {
            addDex(helper);
            classes.write(entries);
        }
    }

    @Override
    public void guardMediaNotification(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes2.dex",
                    MediaNotificationGuard.apply(
                            constants, api, abi, input, entries.get("classes2.dex")));
        } else {
            MediaNotificationGuard.validate(
                    constants, api, abi, input, entries.get("classes2.dex"));
        }
    }

    @Override
    public void guardDvrCameraVirtual(boolean apply) throws Exception {
        Path source = Storage.confined(stepRoot, DvrCameraVirtualGuard.HELPER_ROOT);

        Failure.require(
                FilesSupport.tree(source)
                        .keySet()
                        .equals(Set.of(DvrCameraVirtualGuard.HELPER_SOURCE)),
                "DVR_CAMERA_VIRTUAL",
                "Exact DVR camera helper source required",
                3);
        byte[] patched =
                DvrCameraVirtualGuard.patch(
                        constants, api, abi, input, entries.get("classes2.dex"), apply);

        if (apply) {
            entries.put("classes2.dex", patched);
            addDex(DvrCameraVirtualGuard.HELPER_ROOT);
        }
    }

    @Override
    public void guardCameraVirtual(boolean apply) throws Exception {
        Path source = Storage.confined(stepRoot, CameraVirtualGuard.HELPER_ROOT);
        var files = FilesSupport.tree(source);

        Failure.require(
                files.keySet().equals(Set.of("com/voyemu/camera/BackCameraProbe.java")),
                "CAMERA_VIRTUAL",
                "Exact Camera helper source required",
                3);

        if (apply) {
            entries.put(
                    "classes.dex",
                    CameraVirtualGuard.apply(
                            constants, api, abi, input, entries.get("classes.dex")));
            addDex(CameraVirtualGuard.HELPER_ROOT);
        } else {
            CameraVirtualGuard.validate(constants, api, abi, input, entries.get("classes.dex"));
        }
    }

    private boolean originalNaviOemJar(String expected) {
        return api == 30
                && abi.equals("arm64-v8a")
                && type.equals("jar")
                && reference.equals(expected)
                && profile.originalNavi()
                && "qinggan11".equals(profile.platform())
                && "8155".equals(profile.board())
                && originalPin().equals(originalSha256());
    }

    @Override
    public void guardOriginalNaviVin(boolean apply) throws Exception {
        String root = "api30-original-navi-identity/vin-src",
                relative = "com/voyemu/qgapi/BrokerVin.java";
        Path source = Storage.confined(stepRoot, root);
        var files = FilesSupport.tree(source);

        Failure.require(
                files.keySet().equals(Set.of(relative)) && originalNaviOemJar("original:QGAPI"),
                "ORIGINAL_NAVI_VIN",
                "Exact helper required",
                3);

        if (apply) {
            byte[] result =
                    OriginalNaviVinGuard.apply(
                            originalPin(), api, abi, input, entries.get("classes.dex"));
            entries.put("classes.dex", result);
            addDex(root);
        } else {
            OriginalNaviVinGuard.validateInput(
                    originalPin(), api, abi, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardOriginalNaviVehicle(boolean apply) throws Exception {
        String root = "api30-original-navi-identity/vehicle-src",
                relative = "com/voyemu/qgapi/VehicleBroker.java";
        Path source = Storage.confined(stepRoot, root);
        var files = FilesSupport.tree(source);

        Failure.require(
                files.keySet().equals(Set.of(relative))
                        && (originalNaviOemJar("original:QGVehicle")
                                || originalNaviOemJar("original:QGAPI")),
                "ORIGINAL_NAVI_VEHICLE",
                "Exact helper required",
                3);
        byte[] result =
                OriginalNaviVehicleGuard.apply(
                        reference, originalPin(), api, abi, input, entries.get("classes.dex"));

        if (apply) {
            entries.put("classes.dex", result);
            addDex(root);
        }
    }

    // Framework and services belong to the SDK, not to the translated OEM application.
    boolean originalNaviSdkJar(String predecessor) {
        if (api != 30
                || !type.equals("jar")
                || !Set.of(
                                "component:view-observation",
                                "android:/system/framework/services.jar",
                                "patched:api30-secondary-navigation")
                        .contains(predecessor)
                || !reference.equals(predecessor)
                || !profile.originalNavi()
                || !"qinggan11".equals(profile.platform())
                || !"8155".equals(profile.board())) {
            return false;
        }

        var data = profile.data();
        var android = Json.obj(data, "android");

        if (!("system-images;android-30;default;" + abi).equals(android.get("package"))) {
            return false;
        }

        boolean arm = abi.equals("arm64-v8a") && !android.containsKey("native_bridge");

        if (!data.containsKey("target")) {
            return arm;
        }

        var target = Json.obj(data, "target");

        if (!abi.equals(target.get("guestAbi")) || !"sdk".equals(target.get("preparation"))) {
            return false;
        }

        if (arm) {
            return !target.containsKey("oemRecipeAbi") && !target.containsKey("androidBase");
        }

        return abi.equals("x86_64")
                && "android-30-x86_64".equals(target.get("androidBase"))
                && "android-30-x86_64".equals(android.get("native_bridge"))
                && "arm64-v8a".equals(target.get("oemRecipeAbi"));
    }

    @Override
    public void guardOriginalNaviEgl(boolean apply) throws Exception {
        Path source = Storage.confined(stepRoot, "original-navi-egl/src");
        var files = FilesSupport.tree(source);

        Failure.require(
                files.keySet()
                                .equals(
                                        Set.of(
                                                "com/voyemu/egl/ScopedEgl.java",
                                                "com/voyemu/egl/ScopedEglHook.java",
                                                "com/voyemu/navi/OwnContext.java"))
                        && originalNaviSdkJar("component:view-observation"),
                "ORIGINAL_NAVI_EGL",
                "Exact helper and ABI required",
                3);
        byte[] result =
                OriginalNaviEglGuard.apply(
                        profile.referenceProfile(), api, entries.get("classes4.dex"));

        if (apply) {
            entries.put("classes4.dex", result);
            addDex("original-navi-egl/src");
        }
    }

    private String servicesInput() {
        return Json.obj(profile.data(), "original").containsKey("QGVehicle")
                ? "patched:api30-secondary-navigation"
                : "android:/system/framework/services.jar";
    }

    @Override
    public void guardFree731Usb(Free731UsbGuard.Layout layout, boolean apply) throws Exception {
        boolean visibility = layout == Free731UsbGuard.Layout.SERVICES;
        boolean media =
                layout == Free731UsbGuard.Layout.VIDEO || layout == Free731UsbGuard.Layout.GALLERY;
        String required =
                switch (layout) {
                    case SERVICES -> servicesInput();
                    case QGAPI -> "original:QGAPI";
                    case VIDEO -> "original:Video";
                    case GALLERY -> "original:Gallery";
                };
        String helper = visibility ? "usb-mount-visibility/src" : "usb-port-metadata/src";
        String slot = layout == Free731UsbGuard.Layout.GALLERY ? "classes2.dex" : "classes.dex";
        Set<String> files =
                visibility
                        ? Set.of(
                                "com/voyemu/storage/UsbMountVisibility.java",
                                "compile-only/android/os/storage/VolumeInfo.java",
                                "compile-only/android/os/storage/DiskInfo.java")
                        : Set.of("com/voyemu/qgapi/VoyemuUsbPort.java");

        Failure.require(
                "qinggan11".equals(profile.platform())
                        && "8155".equals(profile.board())
                        && profile.originalNavi()
                        && (visibility ? originalNaviSdkJar(required) : abi.equals("arm64-v8a"))
                        && api == 30
                        && type.equals(media ? "apk" : "jar")
                        && reference.equals(required)
                        && profile.data().get("features") instanceof Map<?, ?> features
                        && Boolean.TRUE.equals(features.get("usb_test_volume_visibility"))
                        && FilesSupport.tree(Storage.confined(stepRoot, helper))
                                .keySet()
                                .equals(files),
                "FREE731_USB",
                "Exact USB profile scope, framework input and helper required",
                3);
        byte[] raw = entries.get(slot);

        if (apply) {
            entries.put(slot, Free731UsbGuard.apply(raw, layout));
            addDex(helper);
        } else {
            Free731UsbGuard.checkInput(raw, layout);
        }
    }

    @Override
    public void guardOriginalNaviLibraries(boolean apply) throws Exception {
        boolean vehicle = Json.obj(profile.data(), "original").containsKey("QGVehicle");
        var patches = Json.obj(profile.data(), "patches");
        String predecessor = servicesInput();
        boolean usb =
                Boolean.TRUE.equals(
                        Json.obj(profile.data(), "features").get("usb_test_volume_visibility"));
        boolean usbServices = false;

        if (patches.get("original-navi-services") instanceof Map<?, ?> services
                && services.get("steps") instanceof List<?> steps) {
            usbServices =
                    steps.size() >= 2
                            && "usb-mount-visibility.json".equals(steps.get(steps.size() - 1));
        }

        Path source = Storage.confined(stepRoot, "original-navi-libraries/src");
        var files = FilesSupport.tree(source);

        Failure.require(
                files.keySet()
                                .equals(
                                        Set.of(
                                                "com/android/server/pm/parsing/library/QgLibraries.java",
                                                "compile-only/com/android/server/pm/parsing/pkg/ParsedPackage.java",
                                                "compile-only/com/android/server/pm/parsing/library/PackageSharedLibraryUpdater.java"))
                        && originalNaviSdkJar(predecessor)
                        && patches.containsKey("api30-secondary-navigation") == vehicle
                        && (vehicle || !usb || usbServices),
                "ORIGINAL_NAVI_LIBRARIES",
                "Exact helper and ABI required",
                3);
        byte[] result = OriginalNaviLibrariesGuard.apply(api, entries.get("classes.dex"), vehicle);

        if (apply) {
            entries.put("classes.dex", result);
            Path helper =
                    GuestJava.dex(
                            new GuestJava.Unit(source, api),
                            tools.platform(),
                            dir.resolve("helper-" + added.size()));
            added.addAll(FilesSupport.tree(helper).values());
        }
    }

    @Override
    public void guardMediaCloudAvailability(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "AndroidManifest.xml",
                    MediaCloudManifestGuard.apply(
                            constants, api, abi, input, entries.get("AndroidManifest.xml")));
            entries.put(
                    "classes3.dex",
                    MediaCloudConfigGuard.apply(
                            constants, api, abi, input, entries.get("classes3.dex")));
        } else {
            MediaCloudManifestGuard.validate(
                    constants, api, abi, input, entries.get("AndroidManifest.xml"));
            MediaCloudConfigGuard.validate(constants, api, abi, input, entries.get("classes3.dex"));
        }
    }

    @Override
    public void guardApi28UsbPlayer() throws Exception {
        Path source = Storage.confined(stepRoot, "api28-usb-player/src");

        Api28UsbPlayerGuard.validateSource(source);
        Api28UsbPlayerGuard.adaptClasses(profile.referenceProfile(), api, abi, input, dex());
        added.add(
                Api28UsbPlayerGuard.compileHelper(
                        profile.referenceProfile(),
                        api,
                        abi,
                        input,
                        source,
                        tools.platform(),
                        dir.resolve("helper-" + added.size())));
    }

    @Override
    public void guardUsbPlayer(boolean apply) throws Exception {
        Path source = Storage.confined(stepRoot, "api30-usb-player/src");

        UsbPlayerGuard.validateSource(source);

        String entry =
                constants.containsKey("usb_player_dex")
                        ? StepConstants.text(constants, "usb_player_dex")
                        : "classes3.dex";
        Failure.require(
                entry.equals("classes2.dex") || entry.equals("classes3.dex"),
                "PATCH_SOURCE",
                "Unexpected USB player DEX entry",
                3);

        if (apply) {
            entries.put(
                    entry, UsbPlayerGuard.apply(constants, api, abi, input, entries.get(entry)));
            added.add(
                    UsbPlayerGuard.compileHelper(
                            constants,
                            api,
                            abi,
                            input,
                            source,
                            tools.platform(),
                            dir.resolve("helper-" + added.size())));
        } else if (planValidation) {
            UsbPlayerGuard.validateOriginal(constants, api, abi, input, entries.get(entry));
        } else {
            UsbPlayerGuard.validatePrepared(constants, api, abi, input, entries.get(entry));
        }
    }

    @Override
    public void guardMusicFullscreen(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    MusicFullscreenGuard.apply(constants, api, input, entries.get("classes.dex")));
        } else if (planValidation) {
            MusicFullscreenGuard.validateOriginalChain(
                    constants, api, input, entries.get("classes.dex"));
        } else {
            MusicFullscreenGuard.validate(constants, api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardGalleryArm64(boolean apply) throws Exception {
        var archives =
                uses.entrySet().stream()
                        .filter(e ->
                                e.getKey().startsWith("component:")
                                        && e.getKey().endsWith("-arm64-libraries"))
                        .toList();

        Failure.require(
                archives.size() == 1,
                "PATCH_DEPENDENCY_MISSING",
                "One ARM64 library archive component required",
                3);
        Path component = archives.get(0).getValue();
        var next =
                GalleryArm64Libraries.add(
                        constants,
                        api,
                        abi,
                        input,
                        entries,
                        component,
                        component.getParent().resolve("source"));

        if (apply) {
            entries.clear();
            entries.putAll(next);
        }
    }

    @Override
    public void guardMusicPage(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    MusicPageGuard.apply(constants, api, input, entries.get("classes.dex")));
        } else {
            MusicPageGuard.validate(constants, api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardAqyProvider(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes2.dex",
                    AqyProviderGuard.apply(constants, api, input, entries.get("classes2.dex")));
        } else {
            AqyProviderGuard.validateOriginal(constants, api, input);
        }
    }

    @Override
    public void guardLauncherDvr(boolean apply) throws Exception {
        Path source = Storage.confined(stepRoot, LauncherDvrGuard.HELPER_ROOT);
        var files = FilesSupport.tree(source);

        Failure.require(
                files.keySet().equals(Set.of("com/voyemu/launcher/DvrAvailability.java")),
                "LAUNCHER_DVR",
                "Exact Launcher DVR helper source required",
                3);

        if (apply) {
            entries.put(
                    "classes2.dex",
                    LauncherDvrGuard.apply(
                            constants, api, abi, input, entries.get("classes2.dex")));
            addDex(LauncherDvrGuard.HELPER_ROOT);
        } else if (planValidation) {
            LauncherDvrGuard.validateOriginalChain(
                    constants, api, abi, input, entries.get("classes2.dex"));
        } else {
            LauncherDvrGuard.validate(constants, api, abi, input, entries.get("classes2.dex"));
        }
    }

    @Override
    public void guardLauncherCanbus(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes2.dex",
                    LauncherCanbusGuard.apply(
                            constants, api, abi, input, entries.get("classes2.dex")));
        } else {
            LauncherCanbusGuard.validate(constants, api, abi, input, entries.get("classes2.dex"));
        }
    }

    @Override
    public void guardNavigationOwner(boolean apply) throws Exception {
        String root = NavigationOwnerGuard.HELPER_ROOT;

        Failure.require(
                FilesSupport.tree(Storage.confined(stepRoot, root))
                        .keySet()
                        .equals(
                                Set.of(
                                        "com/voyemu/output/NavigationOwner.java",
                                        "com/voyemu/output/ActivitySnapshot.java")),
                "PATCH_SOURCE",
                "Exact navigation owner sources required",
                3);
        byte[] source = entries.get("classes2.dex");

        if (apply) {
            entries.put("classes2.dex", NavigationOwnerGuard.apply(input, source));
            addDex(root);
        } else {
            NavigationOwnerGuard.validate(input, source);
        }
    }

    @Override
    public void guardWidgetBtMusic(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes2.dex",
                    WidgetBtMusicGuard.apply(
                            constants, api, abi, input, entries.get("classes2.dex")));
        } else {
            WidgetBtMusicGuard.validate(constants, api, abi, input, entries.get("classes2.dex"));
        }
    }

    @Override
    public void guardLauncherPower(boolean apply) throws Exception {
        for (String entry : List.of("classes.dex", "classes2.dex")) {
            if (apply) {
                entries.put(
                        entry,
                        LauncherPowerGuard.apply(constants, api, input, entries.get(entry), entry));
            } else {
                LauncherPowerGuard.validate(constants, api, input, entries.get(entry), entry);
            }
        }
    }

    @Override
    public void guardSettingsVoiceMute(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    SettingsVoiceMuteGuard.apply(
                            constants, api, input, entries.get("classes.dex")));
        } else if (planValidation) {
            SettingsVoiceMuteGuard.validateOriginalChain(
                    constants, api, input, entries.get("classes.dex"));
        } else {
            SettingsVoiceMuteGuard.validate(constants, api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardSettingsVoiceClone(boolean apply) throws Exception {
        boolean soundBalance = SettingsVoiceCloneGuard.soundBalance(constants);

        if (apply) {
            byte[] dex =
                    SettingsVoiceCloneGuard.apply(
                            constants, api, input, entries.get("classes.dex"));

            if (!soundBalance) {
                entries.put("classes.dex", dex);

                return;
            }

            entries.put("classes.dex", SoundBalanceGuard.apply(api, dex));
        } else {
            SettingsVoiceCloneGuard.validate(constants, api, input, entries.get("classes.dex"));

            if (!soundBalance) {
                return;
            }

            SoundBalanceGuard.validate(api, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardLoginStrPower(boolean apply) throws Exception {
        String entry = "classes11.dex";

        Failure.require(
                api == 30
                        && type.equals("apk")
                        && reference.equals("original:UserCenter")
                        && entries.containsKey(entry),
                "STR_POWER_CONTRACT",
                "UserCenter STR receiver DEX required",
                3);
        var classes = new DexClasses(entries, List.of(entry), api);
        String listener =
                "Lcom/qinggan/app/loginstr/-$$Lambda$LoginStrReceiver$RCjTLjgIKL_3Be0NdMa17qsRB5I;";
        String manager = StrPowerGuard.MANAGER;
        var boundary =
                List.of(
                        "const-string v1, \"power\"",
                        "invoke-virtual {v0, v1},"
                            + " Landroid/car/Car;->getCarManager(Ljava/lang/String;)Ljava/lang/Object;",
                        "move-result-object v1",
                        "check-cast v1, " + manager,
                        "new-instance v2, " + listener,
                        "invoke-direct {v2, p1}, "
                                + listener
                                + "-><init>(Landroid/content/Context;)V",
                        "invoke-virtual {v1, v2}, "
                                + manager
                                + "->setListener(Landroid/car/hardware/power/CarPowerManager$CarPowerStateListener;)V",
                        "return-void");
        // Without CarService the query can return a plain Object. Reuse the listener's dead
        // register and the action mismatch return; leave the typed registration untouched.
        var noCar = DexEdits.Edit.before(boundary, List.of("if-eqz v0, :cond_2c"));
        var guard =
                new DexEdits.Edit(
                        boundary,
                        3,
                        0,
                        List.of("instance-of v2, v1, " + manager, "if-eqz v2, :cond_2c"),
                        true);
        classes.edit(
                List.of(
                        new DexEdits.MethodEdit(
                                "Lcom/qinggan/app/loginstr/LoginStrReceiver;->onReceive(Landroid/content/Context;Landroid/content/Intent;)V",
                                null,
                                List.of(noCar, guard))));

        if (apply) {
            classes.write(entries);
        }
    }

    @Override
    public void guardStrPower(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes2.dex",
                    StrPowerGuard.apply(constants, api, input, entries.get("classes2.dex")));
        } else {
            StrPowerGuard.validate(constants, api, input, entries.get("classes2.dex"));
        }
    }

    @Override
    public void guardPassionMcuProperty(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes16.dex",
                    PassionMcuPropertyGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes16.dex")));
            entries.put(
                    "AndroidManifest.xml",
                    PassionMcuManifest.add(entries.get("AndroidManifest.xml")));
            added.add(
                    PassionMcuPropertyGuard.compileHelper(
                            profile.referenceProfile(),
                            api,
                            input,
                            Storage.confined(stepRoot, "passion-api30-mcu-property/src"),
                            tools.platform(),
                            dir.resolve("helper-" + added.size())));
        } else {
            PassionMcuPropertyGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes16.dex"));
            PassionMcuManifest.add(entries.get("AndroidManifest.xml"));
        }
    }

    @Override
    public void guardPassionNavigationReady(boolean apply) throws Exception {
        PassionNavigationReadyGuard.validateHelperSource(
                Storage.confined(stepRoot, "passion-api30-navigation-ready/src"));

        if (apply) {
            entries.put(
                    "classes3.dex",
                    PassionNavigationReadyGuard.applyPrepared(
                            profile.referenceProfile(), api, input, entries.get("classes3.dex")));
            addDex("passion-api30-navigation-ready/src");
        } else if (planValidation) {
            PassionNavigationReadyGuard.validateOriginalChain(
                    profile.referenceProfile(), api, input, entries.get("classes3.dex"));
        } else {
            PassionNavigationReadyGuard.validatePrepared(
                    profile.referenceProfile(), api, input, entries.get("classes3.dex"));
        }
    }

    @Override
    public void guardPassionStatusReady(boolean apply) throws Exception {
        PassionStatusReadyGuard.validateHelperSource(
                Storage.confined(stepRoot, "passion-api30-status-ready/src"));

        if (apply) {
            entries.put(
                    "classes3.dex",
                    PassionStatusReadyGuard.applyPrepared(
                            profile.referenceProfile(), api, input, entries.get("classes3.dex")));
            addDex("passion-api30-status-ready/src");
        } else if (planValidation) {
            PassionStatusReadyGuard.validateOriginalChain(
                    profile.referenceProfile(), api, input, entries.get("classes3.dex"));
        } else {
            PassionStatusReadyGuard.validatePrepared(
                    profile.referenceProfile(), api, input, entries.get("classes3.dex"));
        }
    }

    @Override
    public void guardPassionEcuHardware(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes2.dex",
                    PassionGuestNullGuards.applyPrepared(
                            profile.referenceProfile(),
                            api,
                            input,
                            entries.get("classes2.dex"),
                            PassionGuestNullGuards.ECU));
        } else if (planValidation) {
            PassionGuestNullGuards.validateOriginalChain(
                    profile.referenceProfile(),
                    api,
                    input,
                    entries.get("classes2.dex"),
                    PassionGuestNullGuards.ECU);
        } else {
            PassionGuestNullGuards.validatePrepared(
                    profile.referenceProfile(),
                    api,
                    input,
                    entries.get("classes2.dex"),
                    PassionGuestNullGuards.ECU);
        }
    }

    @Override
    public void guardPassionAvmNexus(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes2.dex",
                    PassionGuestNullGuards.applyPrepared(
                            profile.referenceProfile(),
                            api,
                            input,
                            entries.get("classes2.dex"),
                            PassionGuestNullGuards.AVM));
        } else if (planValidation) {
            PassionGuestNullGuards.validateOriginalChain(
                    profile.referenceProfile(),
                    api,
                    input,
                    entries.get("classes2.dex"),
                    PassionGuestNullGuards.AVM);
        } else {
            PassionGuestNullGuards.validatePrepared(
                    profile.referenceProfile(),
                    api,
                    input,
                    entries.get("classes2.dex"),
                    PassionGuestNullGuards.AVM);
        }
    }

    @Override
    public void guardPassionDisplayPower(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    PassionDisplayPowerGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes.dex")));
            addDex("passion-api30-display-power/src");
        } else {
            PassionDisplayPowerGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardPassionNexusPower(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    PassionNexusPowerGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes.dex")));
            addDex("passion-api30-nexus-power/src");
        } else {
            PassionNexusPowerGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardStockStatusBar(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    StockStatusBarGuard.apply(constants, api, input, entries.get("classes.dex")));
            addDex("api30-stock-statusbar/src");
        } else {
            StockStatusBarGuard.validate(constants, api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardPassionStatusBar(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    PassionStatusBarGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes.dex")));
            addDex("passion-api30-statusbar/src");
        } else {
            PassionStatusBarGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardPassionMusicDayDrawables(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "resources.arsc",
                    PassionMusicDayDrawableGuard.apply(
                            profile.referenceProfile(), api, input, entries));
        } else {
            PassionMusicDayDrawableGuard.validate(profile.referenceProfile(), api, input, entries);
        }
    }

    @Override
    public void guardPassionMusicInsets(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes2.dex",
                    PassionMusicInsetsGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes2.dex")));
        } else if (planValidation) {
            PassionMusicInsetsGuard.validateOriginalChain(
                    profile.referenceProfile(), api, input, entries.get("classes2.dex"));
        } else {
            PassionMusicInsetsGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes2.dex"));
        }
    }

    @Override
    public void guardPassionUsbMediaSession(boolean apply) throws Exception {
        Path source = Storage.confined(stepRoot, "passion-api30-usb-media-session/src");

        PassionUsbMediaSessionGuard.validateSource(source);

        if (apply) {
            entries.put(
                    "classes2.dex",
                    PassionUsbMediaSessionGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes2.dex")));
            added.add(
                    PassionUsbMediaSessionGuard.compileHelper(
                            profile.referenceProfile(),
                            api,
                            input,
                            source,
                            tools.platform(),
                            dir.resolve("helper-" + added.size())));
        } else if (planValidation) {
            PassionUsbMediaSessionGuard.validateOriginalChain(
                    profile.referenceProfile(), api, input, entries.get("classes2.dex"));
        } else {
            PassionUsbMediaSessionGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes2.dex"));
        }
    }

    @Override
    public void guardPassionCarSettingsRecycler(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes4.dex",
                    PassionCarSettingsRecyclerGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes4.dex")));
        } else {
            PassionCarSettingsRecyclerGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes4.dex"));
        }
    }

    @Override
    public void guardPassionSettingsBluetoothRole(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes6.dex",
                    PassionSettingsBluetoothRoleGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes6.dex")));
        } else {
            PassionSettingsBluetoothRoleGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes6.dex"));
        }
    }

    @Override
    public void guardPassionCameraVirtual(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes2.dex",
                    PassionCameraVirtualGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes2.dex")));
        } else if (planValidation) {
            PassionCameraVirtualGuard.validateOriginalChain(
                    profile.referenceProfile(), api, input, entries.get("classes2.dex"));
        } else {
            PassionCameraVirtualGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes2.dex"));
        }
    }

    @Override
    public void guardPassionDvrVirtual(boolean apply) throws Exception {
        Failure.require(
                FilesSupport.tree(Storage.confined(stepRoot, PassionDvrVirtualGuard.HELPER_ROOT))
                        .keySet()
                        .equals(Set.of(PassionDvrVirtualGuard.HELPER_SOURCE)),
                "PASSION_DVR_CONTRACT",
                "Exact Drive recorder helper source required",
                3);
        byte[] client = entries.get(PassionDvrVirtualGuard.CLIENT_DEX),
                preview = entries.get(PassionDvrVirtualGuard.PREVIEW_DEX);

        if (apply) {
            var result = PassionDvrVirtualGuard.apply(api, input, client, preview);
            entries.put(PassionDvrVirtualGuard.CLIENT_DEX, result.get(0));
            entries.put(PassionDvrVirtualGuard.PREVIEW_DEX, result.get(1));
            addDex(PassionDvrVirtualGuard.HELPER_ROOT);
        } else {
            PassionDvrVirtualGuard.validate(api, input, client, preview);
        }
    }

    @Override
    public void guardPassionPhone(boolean apply) throws Exception {
        PassionPhoneGuard.validateHelperSource(
                Storage.confined(stepRoot, PassionPhoneGuard.HELPER_ROOT));
        // The plan pass reads the original manifest. The apply pass has run
        // useLibraries.
        byte[] manifest =
                PassionPhoneGuard.dialerManifest(
                        entries.get("AndroidManifest.xml"), !planValidation);

        if (apply) {
            entries.put(
                    "classes2.dex",
                    PassionPhoneGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes2.dex")));
            entries.put("AndroidManifest.xml", manifest);
            addDex(PassionPhoneGuard.HELPER_ROOT);
        } else {
            PassionPhoneGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes2.dex"));
        }
    }

    @Override
    public void guardPassionSettingsUnits(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes5.dex",
                    PassionSettingsUnitsGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes5.dex")));
        } else if (planValidation) {
            PassionSettingsUnitsGuard.validateOriginalChain(
                    profile.referenceProfile(), api, input, entries.get("classes5.dex"));
        } else {
            PassionSettingsUnitsGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes5.dex"));
        }
    }

    @Override
    public void guardPassionSettingsSound(boolean apply) throws Exception {
        Path soundSource = Storage.confined(stepRoot, "passion-api30-settings-sound/src");

        PassionSettingsSoundGuard.validateSource(soundSource);

        if (apply) {
            entries.put(
                    "classes5.dex",
                    PassionSettingsSoundGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes5.dex")));
            added.add(
                    PassionSettingsSoundGuard.compileHelper(
                            profile.referenceProfile(),
                            api,
                            input,
                            soundSource,
                            tools.platform(),
                            dir.resolve("helper-" + added.size())));
        } else {
            PassionSettingsSoundGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes5.dex"));
        }
    }

    @Override
    public void guardPassionAmbientLight(boolean apply) throws Exception {
        for (String dex : List.of("classes2.dex", "classes3.dex")) {
            if (apply) {
                entries.put(
                        dex,
                        PassionAmbientLightGuard.apply(
                                profile.referenceProfile(), api, input, entries.get(dex)));
            } else if (planValidation) {
                PassionAmbientLightGuard.validateOriginalChain(
                        profile.referenceProfile(), api, input, dex, entries.get(dex));
            } else {
                PassionAmbientLightGuard.validate(
                        profile.referenceProfile(), api, input, entries.get(dex));
            }
        }
    }

    @Override
    public void guardPassionLauncherAudio(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes3.dex",
                    PassionLauncherAudioGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes3.dex")));
        } else if (planValidation) {
            PassionLauncherAudioGuard.validateOriginalChain(
                    profile.referenceProfile(), api, input, entries.get("classes3.dex"));
        } else {
            PassionLauncherAudioGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes3.dex"));
        }
    }

    @Override
    public void guardPassionBluetoothVolume(boolean apply) throws Exception {
        String dex =
                FilesSupport.hash(input).equals(PassionBluetoothVolumeGuard.VIDEO)
                        ? "classes2.dex"
                        : "classes3.dex";

        if (apply) {
            entries.put(
                    dex,
                    PassionBluetoothVolumeGuard.apply(
                            profile.referenceProfile(), api, input, entries.get(dex)));
        } else if (planValidation) {
            PassionBluetoothVolumeGuard.validateOriginalChain(
                    profile.referenceProfile(), api, input, entries.get(dex));
        } else {
            PassionBluetoothVolumeGuard.validate(
                    profile.referenceProfile(), api, input, entries.get(dex));
        }
    }

    @Override
    public void guardPassionVehicleAnimation(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes3.dex",
                    PassionVehicleAnimationGuard.applyPrepared(
                            profile.referenceProfile(), api, input, entries.get("classes3.dex")));
        } else if (planValidation) {
            PassionVehicleAnimationGuard.validateOriginalChain(
                    profile.referenceProfile(), api, input, entries.get("classes3.dex"));
        } else {
            PassionVehicleAnimationGuard.validatePrepared(
                    profile.referenceProfile(), api, input, entries.get("classes3.dex"));
        }
    }

    @Override
    public void guardPassionVehicleAudio(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes3.dex",
                    PassionVehicleAudioGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes3.dex")));
        } else {
            PassionVehicleAudioGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes3.dex"));
        }
    }

    @Override
    public void guardPassionAudioGroupMute(boolean apply) throws Exception {
        byte[] dex =
                PassionAudioGroupMuteGuard.process(api, input, entries.get("classes3.dex"), apply);

        if (apply) {
            entries.put("classes3.dex", dex);
        }
    }

    @Override
    public void guardPassionInputMethod(boolean apply) throws Exception {
        Failure.require(
                api == 30
                        && profile.platform().equals("passion")
                        && type.equals("apk")
                        && reference.equals("original:VoyahInputMethod")
                        && (abi.equals("arm64-v8a") || abi.equals("x86_64")),
                "PASSION_IME_LIBRARIES",
                "Expected the Passion system input method APK",
                3);
        PassionInputMethodGuard.libraries(entries, uses, this::originalPin, apply);
    }

    @Override
    public void guardPassionInputManager(boolean apply) throws Exception {
        Failure.require(
                profile.platform().equals("passion")
                        && type.equals("jar")
                        && reference.equals("android:/system/framework/services.jar")
                        && profile.data().get("target") instanceof Map<?, ?> selected
                        && abi.equals(selected.get("guestAbi"))
                        && "sdk".equals(selected.get("preparation")),
                "PASSION_INPUT_MANAGER",
                "Expected the Passion SDK services JAR",
                3);
        byte[] output =
                PassionInputManagerGuard.process(api, input, entries.get("classes.dex"), apply);

        if (apply) {
            entries.put("classes.dex", output);
        }
    }

    @Override
    public void guardPassionAudioRenderMix(boolean apply) throws Exception {
        Failure.require(
                ("arm64-v8a".equals(abi) || "x86_64".equals(abi))
                        && profile.data().get("target") instanceof Map<?, ?> selected
                        && abi.equals(selected.get("guestAbi"))
                        && "sdk".equals(selected.get("preparation"))
                        && "jar".equals(type)
                        && "android:/system/framework/services.jar".equals(reference),
                "PASSION_AUDIO_RENDER_MIX_CONTRACT",
                "Exact Passion SDK services input required",
                3);
        String dex = PassionAudioRenderMixGuard.DEX;
        byte[] output = PassionAudioRenderMixGuard.process(api, input, entries.get(dex), apply);

        if (apply) {
            entries.put(dex, output);
        }
    }

    @Override
    public void guardPassionVehicleBluetooth(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes2.dex",
                    PassionVehicleBluetoothGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes2.dex")));
            entries.put(
                    "classes.dex",
                    PassionVehicleBluetoothGuard.applySettings(
                            profile.referenceProfile(), api, input, entries.get("classes.dex")));
        } else {
            PassionVehicleBluetoothGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes2.dex"));
            PassionVehicleBluetoothGuard.validateSettings(
                    profile.referenceProfile(), api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardPassionBluetoothRole(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    PassionBluetoothRoleGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes.dex")));
        } else {
            PassionBluetoothRoleGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardPassionSidebars(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes3.dex",
                    PassionSidebarGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes3.dex")));
            addDex("passion-api30-sidebars/src");
        } else {
            PassionSidebarGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes3.dex"));
        }
    }

    @Override
    public void guardPassionDiagnostics(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes15.dex",
                    PassionDiagnosticsGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes15.dex")));
        } else {
            PassionDiagnosticsGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes15.dex"));
        }
    }

    @Override
    public void routeSystemUi(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    SystemUiRouting.apply(constants, api, input, entries.get("classes.dex")));
            addDex("systemui-routing/src");
        } else {
            SystemUiRouting.validate(constants, api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardHiboardStartup(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    HiboardStartupGuard.apply(constants, api, input, entries.get("classes.dex")));
        } else if (planValidation) {
            HiboardStartupGuard.validateOriginalChain(
                    constants, api, input, entries.get("classes.dex"));
        } else {
            HiboardStartupGuard.validateRouted(constants, api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void routeHiboard(boolean apply) throws Exception {
        var files = FilesSupport.tree(Storage.confined(stepRoot, "api30-hiboard-routing/src"));

        Failure.require(
                files.keySet().equals(Set.of("com/voyemu/output/HiboardRouter.java")),
                "HIBOARD_ROUTING",
                "Exact Hiboard helper required",
                3);

        if (apply) {
            entries.put(
                    "classes.dex",
                    HiboardRouting.apply(constants, api, input, entries.get("classes.dex")));
            addDex("api30-hiboard-routing/src");
        } else {
            HiboardRouting.validate(constants, api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void routeRearScreen(boolean apply) throws Exception {
        var files = FilesSupport.tree(Storage.confined(stepRoot, "api30-thirdscreen-rear/src"));

        Failure.require(
                files.keySet()
                        .equals(
                                Set.of(
                                        "com/voyemu/output/RearScreen.java",
                                        "compile-only/android/app/ActivityThread.java",
                                        "compile-only/android/app/IOnTouchListener.java",
                                        "compile-only/android/view/InputChannel.java",
                                        "compile-only/android/view/InputEventReceiver.java",
                                        "compile-only/android/view/InputMonitor.java")),
                "THIRDSCREEN_ROUTING",
                "Exact ThirdScreen helper required",
                3);

        if (apply) {
            entries.put(
                    ThirdScreenRouting.DEX,
                    ThirdScreenRouting.apply(
                            constants, api, input, entries.get(ThirdScreenRouting.DEX)));
            addDex("api30-thirdscreen-rear/src");
        } else {
            ThirdScreenRouting.validate(constants, api, input, entries.get(ThirdScreenRouting.DEX));
        }
    }

    @Override
    public void guardSecondaryNavigationDecorated(boolean apply) throws Exception {
        byte[] dex = entries.get("classes2.dex");

        if ("x86_64".equals(abi)) {
            Failure.require(
                    api == 30
                            && profile.data().get("target") instanceof Map<?, ?> target
                            && abi.equals(target.get("guestAbi"))
                            && "sdk".equals(target.get("preparation"))
                            && "jar".equals(type)
                            && "android:/system/framework/services.jar".equals(reference),
                    "LEGACY_ACTIVITY_RESUME_CONTRACT",
                    "Resolved x86_64 SDK services input required",
                    3);
            dex = LegacyActivityResumeGuard.run(dex, apply);
        }

        if (apply) {
            entries.put(
                    "classes2.dex",
                    PassionSecondaryNavigationGuard.apply(
                            profile.referenceProfile(), api, input, dex));
        } else {
            PassionSecondaryNavigationGuard.validate(profile.referenceProfile(), api, input, dex);
        }
    }

    @Override
    public void guardSecondaryNavigationSuppressed(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes2.dex",
                    SecondaryNavigationGuard.apply(
                            profile.referenceProfile(), api, input, entries.get("classes2.dex")));
        } else {
            SecondaryNavigationGuard.validate(
                    profile.referenceProfile(), api, input, entries.get("classes2.dex"));
        }
    }

    @Override
    public void guardHiboardTopGesture(boolean apply) throws Exception {
        Path source = Storage.confined(stepRoot, "api30-hiboard-top-gesture");

        if (apply) {
            byte[] helper =
                    HiboardTopGestureGuard.buildHelper(
                            profile.referenceProfile(),
                            api,
                            input,
                            source,
                            tools.platform(),
                            dir.resolve("hiboard-top-gesture"));
            entries.put(
                    "classes2.dex",
                    HiboardTopGestureGuard.apply(
                            profile.referenceProfile(),
                            api,
                            input,
                            entries.get("classes2.dex"),
                            helper));
        } else {
            HiboardTopGestureGuard.validateOriginal(profile.referenceProfile(), api, input, source);
        }
    }

    @Override
    public void guardInterguestStartup(boolean apply) throws Exception {
        Path source = Storage.confined(stepRoot, InterguestStartupGuard.NAME + "/src");

        if (apply) {
            Path dex =
                    GuestJava.dex(
                            new GuestJava.Unit(source, api),
                            tools.platform(),
                            dir.resolve(InterguestStartupGuard.NAME));
            entries.put(
                    "classes.dex",
                    InterguestStartupGuard.rewritePrimary(entries.get("classes.dex")));
            entries.put(
                    "classes2.dex",
                    InterguestStartupGuard.addHelper(
                            entries.get("classes2.dex"),
                            java.nio.file.Files.readAllBytes(dex.resolve("classes.dex"))));
        } else {
            InterguestStartupGuard.validate(
                    profile.platform(), api, input, source, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardKeyManager(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    KeyManagerGuard.apply(constants, api, input, entries.get("classes.dex")));
        } else {
            KeyManagerGuard.validate(constants, api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void guardSystemPolicyHardware(boolean apply) throws Exception {
        List<String> names =
                entries.keySet().stream()
                        .filter(entry -> entry.matches("classes(?:[2-9]|[1-9][0-9]+)?\\.dex"))
                        .sorted()
                        .toList();
        DexClasses classes = new DexClasses(entries, names, api);

        SystemPolicyHardwareGuard.apply(constants, api, originalSha256(), classes);

        if (apply) {
            classes.write(entries);
        }
    }

    @Override
    public void guardKeyIngress(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    KeyManagerIngressGuard.apply(
                            constants, api, input, entries.get("classes.dex")));
        } else {
            KeyManagerIngressGuard.validateOriginal(constants, api, input);
        }
    }

    @Override
    public void guardNetwork(boolean apply) throws Exception {
        if (apply) {
            entries.put(
                    "classes.dex",
                    NetworkGuard.apply(constants, api, input, entries.get("classes.dex")));
        } else {
            NetworkGuard.validate(constants, api, input, entries.get("classes.dex"));
        }
    }

    @Override
    public void useServices(List<String> names) throws Exception {
        entries.put(
                "AndroidManifest.xml",
                ManifestLibraries.addServices(entries.get("AndroidManifest.xml"), names));
    }

    @Override
    public void mergeClasses(String reference, Map<String, Object> pins) throws Exception {
        Path adapter = uses.get(reference);

        Failure.require(
                adapter != null
                        && Set.of("component:media", "component:media-callbacks")
                                .contains(reference),
                "PATCH_DEPENDENCY_MISSING",
                "Registered donor adapter is missing",
                5);
        Artifacts.mergeAdapterClasses(dex(), adapter, pins, classSets, api);
    }

    @Override
    public void donorSlot(String reference, Map<String, Object> pins) throws Exception {
        Path adapter = uses.get(reference);

        Failure.require(
                adapter != null
                        && Set.of(
                                        "component:media-callbacks",
                                        "component:settings-runtime",
                                        "component:settings-managers",
                                        "component:systemui-runtime-a",
                                        "component:systemui-runtime-b",
                                        "component:systemui-runtime-c")
                                .contains(reference),
                "PATCH_DEPENDENCY_MISSING",
                "Registered donor adapter is missing",
                5);
        Set<String> requested = new TreeSet<>();

        for (var selected : pins.entrySet()) {
            Failure.require(
                    selected.getValue() == null,
                    "PATCH_CLASS_INVALID",
                    "Unmodified donor classes required",
                    5);
            requested.add("L" + selected.getKey().replace('.', '/') + ";");
        }

        Failure.require(
                NxpSettingsLibrary.slot(profile.referenceProfile(), api, reference, requested),
                "PATCH_CLASS_INVALID",
                "Exact NXP SystemUI donor scope required",
                5);
        donorSlots.put(
                reference,
                DexOperations.donorSlot(
                        adapter,
                        requested,
                        dir.resolve("slot-" + reference.substring(reference.indexOf(':') + 1)),
                        api));
    }
}
