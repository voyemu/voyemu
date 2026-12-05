package com.voyemu.prepare;

import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.immutable.ImmutableDexFile;

import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

/** Reconcile RENDER entries by the address and type used by the native policy registry. */
final class PassionAudioRenderMixGuard {
    static final String NAME = "passion-api30-audio-render-mix", DEX = "classes.dex";
    static final String PIN = "c6992cdc2a3e23d5aeb6ab77e7a7f6889cfcf5c262c6ed86825e6fcbf601681d";

    private static final String OWNER = "Lcom/android/server/audio/AudioService$AudioPolicyProxy;";
    private static final String LIST = "Ljava/util/ArrayList;";
    private static final String PARAMETERS = "(" + LIST + ")";
    private static final String UNREGISTER =
            "invoke-static {v1, v2}, Landroid/media/AudioSystem;->registerPolicyMixes"
                    + "("
                    + LIST
                    + "Z)I";
    private static final String REMOVE_MATCHES = "removeVoyemuRenderMixes(" + LIST + LIST + ")V";

    private PassionAudioRenderMixGuard() {}

    static byte[] process(int api, Path original, byte[] dex, boolean apply) throws Exception {
        Failure.require(
                api == 30 && dex != null && PIN.equals(FilesSupport.hash(original)),
                "PASSION_AUDIO_RENDER_MIX_CONTRACT",
                "Exact API 30 services archive required for RENDER compatibility",
                3);
        var source = new DexBackedDexFile(Opcodes.forApi(api), dex);
        var classes = new ArrayList<ClassDef>();
        boolean found = false;

        for (ClassDef type : source.getClasses()) {
            if (type.getType().equals(OWNER)) {
                found = true;
                type = DexEdits.apply(type, List.of(adapt("add"), adapt("remove")));
                type = DexEdits.addMethod(type, REMOVE_MATCHES, 0x000a, 9, removeMatches());
            }

            classes.add(type);
        }

        Failure.require(found, "PASSION_AUDIO_RENDER_MIX_CONTRACT", "AudioPolicyProxy required", 3);

        return apply
                ? FrameworkDexMaterializer.serialize(
                        new ImmutableDexFile(source.getOpcodes(), classes))
                : dex;
    }

    private static DexEdits.MethodEdit adapt(String operation) {
        var call = "invoke-virtual {p0, p1}, " + OWNER + "->" + operation + PARAMETERS + "V";

        return new DexEdits.MethodEdit(
                OWNER + "->" + operation + "Mixes" + PARAMETERS + "I",
                null,
                List.of(
                        DexEdits.Edit.replace(
                                List.of(UNREGISTER, call),
                                List.of(
                                        UNREGISTER,
                                        "invoke-static {v0, p1}, " + OWNER + "->" + REMOVE_MATCHES,
                                        call))));
    }

    private static List<String> removeMatches() {
        // p0 is the registered list and is already locked by addMixes/removeMixes.
        // The BUS and A2DP player mixes have one native entry per (type, address).
        return """
        invoke-virtual {p1}, Ljava/util/ArrayList;->iterator()Ljava/util/Iterator;
        move-result-object v0
        :requests
        invoke-interface {v0}, Ljava/util/Iterator;->hasNext()Z
        move-result v1
        if-eqz v1, :done
        invoke-interface {v0}, Ljava/util/Iterator;->next()Ljava/lang/Object;
        move-result-object v1
        check-cast v1, Landroid/media/audiopolicy/AudioMix;
        invoke-virtual {v1}, Landroid/media/audiopolicy/AudioMix;->getRouteFlags()I
        move-result v2
        const/4 v3, 0x1
        if-ne v2, v3, :requests
        invoke-virtual {v1}, Landroid/media/audiopolicy/AudioMix;->getRegistration()Ljava/lang/String;
        move-result-object v2
        if-eqz v2, :requests
        invoke-virtual {v2}, Ljava/lang/String;->isEmpty()Z
        move-result v3
        if-nez v3, :requests
        const/16 v3, 0x80
        invoke-virtual {v1, v3, v2}, Landroid/media/audiopolicy/AudioMix;->isRoutedToDevice(ILjava/lang/String;)Z
        move-result v5
        if-nez v5, :scan
        const v3, 0x1000000
        invoke-virtual {v1, v3, v2}, Landroid/media/audiopolicy/AudioMix;->isRoutedToDevice(ILjava/lang/String;)Z
        move-result v5
        if-eqz v5, :requests
        :scan
        invoke-virtual {p0}, Ljava/util/ArrayList;->iterator()Ljava/util/Iterator;
        move-result-object v4
        :entries
        invoke-interface {v4}, Ljava/util/Iterator;->hasNext()Z
        move-result v5
        if-eqz v5, :requests
        invoke-interface {v4}, Ljava/util/Iterator;->next()Ljava/lang/Object;
        move-result-object v5
        check-cast v5, Landroid/media/audiopolicy/AudioMix;
        invoke-virtual {v5}, Landroid/media/audiopolicy/AudioMix;->getRouteFlags()I
        move-result v6
        const/4 v1, 0x1
        if-ne v6, v1, :entries
        invoke-virtual {v5, v3, v2}, Landroid/media/audiopolicy/AudioMix;->isRoutedToDevice(ILjava/lang/String;)Z
        move-result v6
        if-eqz v6, :entries
        invoke-interface {v4}, Ljava/util/Iterator;->remove()V
        goto :entries
        :done
        return-void
        """
                .strip()
                .lines()
                .toList();
    }
}
