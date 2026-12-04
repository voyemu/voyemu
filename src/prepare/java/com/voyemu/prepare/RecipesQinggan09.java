package com.voyemu.prepare;

import org.jf.dexlib2.AccessFlags;
import org.jf.dexlib2.iface.ClassDef;

import java.util.List;
import java.util.Map;

/** API28 recipe handlers for the free A9 profiles. */
final class RecipesQinggan09 {
    static void shutdownRouter(
            String name,
            Map<String, Object> metadata,
            Map<String, Object> constants,
            Recipes.Target target)
            throws Exception {
        require(
                FilesSupport.hash(Recipes.output(target))
                        .equals(Json.str(constants, "INPUT_SHA256")),
                "Exact Android 28 ranchu init source required");
        Recipes.literalCalls(name, metadata, target);
    }

    static void phoneProvider(Recipes.Target target) throws Exception {
        require(
                target.originalSha256().equals(target.originalPin()),
                "Exact A9 Phone APK required");
        target.addPhoneProvider();
    }

    static void qgimeNatives(Recipes.Target target) throws Exception {
        target.removeEntry("lib/armeabi-v7a/libjni_qgHandWrite.so");
        target.removeEntry("lib/armeabi-v7a/libjni_qgime.so");
        target.putEntry(
                Recipes.use(target, "component:qgime-handwrite"),
                "lib/" + target.abi() + "/libjni_qgHandWrite.so");
        target.putEntry(
                Recipes.use(target, "component:qgime-pinyin"),
                "lib/" + target.abi() + "/libjni_qgime.so");
    }

    static void launcherRouting(Map<String, Object> constants, Recipes.Target target)
            throws Exception {
        target.addDex("src");

        for (Object item : Json.list(constants.get("ROUTING"))) {
            Recipes.method(target, DexEdits.MethodEdit.parse(Json.list(item)));
        }

        String bar = "Lcom/qinggan/mainlauncher/hiboard/HiboardBar;";
        DexClasses dex = target.dex();
        ClassDef type = DexEdits.addInterface(dex.get(bar), "Ljava/lang/Runnable;");
        type =
                DexEdits.field(
                        type,
                        "voyemuReleased",
                        "Z",
                        AccessFlags.PRIVATE.getValue() | AccessFlags.VOLATILE.getValue(),
                        true);
        type =
                DexEdits.field(
                        type,
                        "voyemuWirelessInitialized",
                        "Z",
                        AccessFlags.PRIVATE.getValue(),
                        true);
        type =
                DexEdits.field(
                        type,
                        "mCanBusManagerReady",
                        "Z",
                        AccessFlags.PRIVATE.getValue() | AccessFlags.VOLATILE.getValue(),
                        false);
        type =
                DexEdits.addMethod(
                        type,
                        "run()V",
                        AccessFlags.PUBLIC.getValue(),
                        2,
                        List.of(
                                "iget-boolean v0, p0, " + bar + "->voyemuReleased:Z",
                                "if-nez v0, :voyemu_wireless_done",
                                "iget-boolean v0, p0, " + bar + "->mCanBusManagerReady:Z",
                                "if-eqz v0, :voyemu_wireless_done",
                                "iget-boolean v0, p0, " + bar + "->voyemuWirelessInitialized:Z",
                                "if-nez v0, :voyemu_wireless_done",
                                "const/4 v0, 0x1",
                                "iput-boolean v0, p0, " + bar + "->voyemuWirelessInitialized:Z",
                                "invoke-direct {p0}, " + bar + "->setupWirelessCharging()V",
                                ":voyemu_wireless_done",
                                "return-void"));
        dex.replace(type);
        Recipes.method(
                target,
                bar + "->setupViews()V",
                DexEdits.Edit.replace(
                        List.of("invoke-direct {p0}, " + bar + "->setupWirelessCharging()V"),
                        List.of("nop")));
        Recipes.method(
                target,
                bar + "->release()V",
                DexEdits.Edit.before(
                        List.of("sget-object v0, " + bar + "->TAG:Ljava/lang/String;"),
                        List.of(
                                "const/4 v0, 0x1",
                                "iput-boolean v0, p0, " + bar + "->voyemuReleased:Z")));
        String listener = "Lcom/qinggan/mainlauncher/hiboard/HiboardBar$5;";
        Recipes.method(
                target,
                listener + "->onConnectStatusChange(Z)V",
                DexEdits.Edit.before(
                        List.of(
                                "iget-object p1, p0, " + listener + "->this$0:" + bar,
                                "invoke-static {p1}, "
                                        + bar
                                        + "->access$3300("
                                        + bar
                                        + ")Lcom/qinggan/canbus/CanBusListener;"),
                        List.of(
                                "iget-object v0, p0, " + listener + "->this$0:" + bar,
                                "invoke-static {v0}, "
                                        + bar
                                        + "->access$1300("
                                        + bar
                                        + ")Lcom/qinggan/launcher/base/thread/WorkerThread;",
                                "move-result-object v1",
                                "invoke-virtual {v1, v0},"
                                        + " Lcom/qinggan/launcher/base/thread/WorkerThread;"
                                        + "->postOnUiThread(Ljava/lang/Runnable;)V")));
    }

    static void mediaCardMusic(Recipes.Target target) throws Exception {
        String utils = "Lcom/qinggan/media/helper/app/MediaJumpUtils;";
        String wecar = utils + "->toWeCarFlowPage(Ljava/lang/String;Z)V",
                music = utils + "->toMusicPage(Ljava/lang/String;Z)V";

        Recipes.method(
                target,
                "Lcom/pateo/voyah/mediaCard/home/view/HomeBaseView;->toMediaHomePage()V",
                DexEdits.Edit.replace(
                        List.of("invoke-static {v1, v0}, " + wecar),
                        List.of("invoke-static {v1, v0}, " + music)));
        Recipes.method(
                target,
                "Lcom/qinggan/launcher/base/utils/AppLauncher;->openMusicPage(Ljava/lang/String;Z)V",
                DexEdits.Edit.replace(
                        List.of(
                                "invoke-static {p0, p1}, " + wecar,
                                "goto :goto_79",
                                "sget-object v1, Lcom/qinggan/media/helper/MediaEnum;"
                                        + "->USB_MUSIC:Lcom/qinggan/media/helper/MediaEnum;"),
                        List.of(
                                "invoke-static {p0, p1}, " + music,
                                "goto :goto_79",
                                "sget-object v1, Lcom/qinggan/media/helper/MediaEnum;"
                                        + "->USB_MUSIC:Lcom/qinggan/media/helper/MediaEnum;")),
                DexEdits.Edit.replace(
                        List.of(
                                "invoke-static {p0, p1}, " + wecar,
                                "goto :goto_79",
                                "invoke-static {p0, p1}, " + music),
                        List.of(
                                "invoke-static {p0, p1}, " + music,
                                "goto :goto_79",
                                "invoke-static {p0, p1}, " + music)));
        Recipes.method(
                target,
                utils
                        + "->toMediaHomePage(Landroid/content/Context;"
                        + "Lcom/qinggan/media/helper/MediaEnum;Z)V",
                DexEdits.Edit.replace(
                        List.of("invoke-static {v3, p2}, " + wecar),
                        List.of("invoke-static {v3, p2}, " + music)));
    }

    static void usercenterNetwork(Recipes.Target target) throws Exception {
        target.addDex("src");
        Recipes.network(target, "util", 1);
        Recipes.network(target, "tsp/util", 0);
        String add =
                "(Landroid/content/IntentFilter;I[Landroid/content/ComponentName;"
                        + "Landroid/content/ComponentName;)V";
        Recipes.method(
                target,
                "Lcom/qinggan/app/common/utils/AppUtils;->changeLauncherToDefault(Landroid/content/Context;)V",
                DexEdits.Edit.replace(
                        List.of(
                                "invoke-virtual {v0, v1, v4, v3, v2},"
                                    + " Landroid/content/pm/PackageManager;->addPreferredActivity"
                                        + add),
                        List.of(
                                "invoke-static {v0, v1, v4, v3, v2},"
                                        + " Lcom/voyemu/oem/HomePreference;->add("
                                        + "Landroid/content/pm/PackageManager;"
                                        + add.substring(1))));
    }

    static void settingNetworkGaps(String name, Map<String, Object> metadata, Recipes.Target target)
            throws Exception {
        Recipes.literalCalls(name, metadata, target);
        String manager = "Lcom/qinggan/setting/netlib/utils/NetworkMgr;->",
                wifi = "Landroid/net/wifi/WifiManager;->";
        Recipes.method(
                target,
                manager + "<clinit>()V",
                Recipes.guardedCall(
                        "invoke-virtual {v1, v3, v2}, "
                                + wifi
                                + "registerSoftApCallback(Landroid/net/wifi/WifiManager$SoftApCallback;"
                                + "Landroid/os/Handler;)V",
                        "register"));
        Recipes.method(
                target,
                manager + "destroy()V",
                Recipes.guardedCall(
                        "invoke-virtual {v0, v1}, "
                                + wifi
                                + "unregisterSoftApCallback(Landroid/net/wifi/WifiManager$SoftApCallback;)V",
                        "unregister"));
    }

    static void usbPlayer(
            Map<String, Object> metadata, Map<String, Object> constants, Recipes.Target target)
            throws Exception {
        require(
                target.api() == 28
                        && target.abi().equals("arm64-v8a")
                        && target.originalSha256().equals(Api28UsbPlayerGuard.PIN)
                        && constants.isEmpty()
                        && Json.list(metadata.get("calls")).isEmpty(),
                "Exact A9 USB decoder operation required");
        target.guardApi28UsbPlayer();
    }

    static void systemServiceFramework(Recipes.Target target) throws Exception {
        for (String lib : List.of("qgapi", "qgmod", "qgvehicle")) {
            Recipes.use(target, "component:framework-" + lib);
        }

        target.useLibraries(List.of("QGAPI", "QGMOD", "QGVehicle"));
    }

    private static void require(boolean condition, String message) {
        Recipes.require(condition, message);
    }
}
