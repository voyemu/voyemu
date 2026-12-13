package com.voyemu.prepare;

import org.jf.dexlib2.AccessFlags;
import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.immutable.ImmutableDexFile;

import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

/** Select the API 30 input manager at boot, including Passion's user-zero override. */
final class PassionInputManagerGuard {
    static final String NAME = "passion-api30-input-manager";
    private static final String SERVER = "Lcom/android/server/SystemServer;";
    private static final String SELECT = "useMultiClientIme(Landroid/content/Context;)Z";
    private static final String ENABLED =
            "sget-boolean v0,"
                + " Lcom/android/server/inputmethod/InputMethodSystemProperty;->MULTI_CLIENT_IME_ENABLED:Z";

    private PassionInputManagerGuard() {}

    static byte[] process(int api, Path original, byte[] dex, boolean apply) throws Exception {
        Failure.require(
                api == 30
                        && dex != null
                        && Api30SecondaryNavigationPolicy.PIN.equals(FilesSupport.hash(original)),
                "PASSION_INPUT_MANAGER",
                "Expected the SDK API 30 services archive",
                3);
        var source = new DexBackedDexFile(Opcodes.forApi(api), dex);
        var classes = new ArrayList<ClassDef>();
        boolean found = false;

        for (ClassDef type : source.getClasses()) {
            if (type.getType().equals(SERVER)) {
                found = true;
                var edit =
                        DexEdits.Edit.replace(
                                List.of(ENABLED),
                                List.of(
                                        "iget-object v0, v6, "
                                                + SERVER
                                                + "->mSystemContext:Landroid/content/Context;",
                                        "invoke-static {v0}, " + SERVER + "->" + SELECT,
                                        "move-result v0"));
                type =
                        DexEdits.apply(
                                type,
                                List.of(
                                        new DexEdits.MethodEdit(
                                                SERVER
                                                        + "->startOtherServices(Lcom/android/server/utils/TimingsTraceAndSlog;)V",
                                                null,
                                                List.of(edit))));
                type =
                        DexEdits.addMethod(
                                type,
                                SELECT,
                                AccessFlags.PRIVATE.getValue() | AccessFlags.STATIC.getValue(),
                                4,
                                selection());
            }

            classes.add(type);
        }

        Failure.require(found, "PASSION_INPUT_MANAGER", "Missing SystemServer", 3);

        return apply
                ? FrameworkDexMaterializer.serialize(
                        new ImmutableDexFile(source.getOpcodes(), classes))
                : dex;
    }

    private static List<String> selection() {
        // The OEM setting has inverted polarity. Only 1 selects the ordinary manager.
        return List.of(
                "invoke-virtual {p0},"
                    + " Landroid/content/Context;->getContentResolver()Landroid/content/ContentResolver;",
                "move-result-object v0",
                "const-string/jumbo v1, \"voyah_enable_multi_client_ime\"",
                "const/4 v2, 0x0",
                "invoke-static {v0, v1, v2, v2},"
                    + " Landroid/provider/Settings$Secure;->getIntForUser(Landroid/content/ContentResolver;Ljava/lang/String;II)I",
                "move-result v0",
                "const/4 v1, 0x1",
                "if-eq v0, v1, :ordinary",
                ENABLED,
                "return v0",
                ":ordinary",
                "return v2");
    }
}
