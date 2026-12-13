package com.voyemu.prepare;

import static com.voyemu.prepare.TestProfiles.SYNTHETIC;

import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.Method;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.zip.ZipFile;

/** Exercise the composed services DEX and the selection made when SystemServer boots. */
public final class PassionInputManagerTest {
    private static void check(boolean condition) {
        if (!condition) {
            throw new AssertionError("Unexpected multi-client input method selection");
        }
    }

    private static List<String> instructions(Method method) {
        var code = method.getImplementation();

        return DexEdits.render(
                code, new DexText.Frame(code.getRegisterCount(), DexEdits.parameters(method)));
    }

    public static void main(String[] args) throws Exception {
        Path jar = Path.of(args[0]);
        byte[] source;

        try (ZipFile file = new ZipFile(jar.toFile())) {
            source = file.getInputStream(file.getEntry("classes.dex")).readAllBytes();
        }

        // Navigation is prepared independently in classes2.dex.
        byte[] power = PassionDisplayPowerGuard.apply(SYNTHETIC, 30, jar, source);
        byte[] input = PassionInputManagerGuard.process(30, jar, power, true);
        byte[] composed = PassionAudioRenderMixGuard.process(30, jar, input, true);
        Files.write(Path.of(args[1]), composed);

        boolean found = false;
        boolean selector = false;

        for (var type : new DexBackedDexFile(Opcodes.forApi(30), composed).getClasses()) {
            if (!type.getType().equals("Lcom/android/server/SystemServer;")) {
                continue;
            }

            for (Method method : type.getMethods()) {
                if (method.getName().equals("useMultiClientIme")) {
                    var lines = instructions(method);
                    check(lines.get(2).contains("\"voyah_enable_multi_client_ime\""));
                    check(lines.get(3).equals("const/4 v2, 0x0"));
                    check(
                            lines.get(4)
                                    .startsWith(
                                            "invoke-static {v0, v1, v2, v2},"
                                                + " Landroid/provider/Settings$Secure;->getIntForUser("));
                    check(
                            lines.get(5).equals("move-result v0")
                                    && lines.get(6).equals("const/4 v1, 0x1"));
                    check(
                            lines.get(7).startsWith("if-eq v0, v1, ")
                                    && lines.get(8).endsWith("->MULTI_CLIENT_IME_ENABLED:Z"));
                    check(lines.get(9).equals("return v0") && lines.get(10).equals("return v2"));
                    selector = true;
                }

                if (method.getName().equals("startOtherServices")) {
                    var lines = instructions(method);
                    int select =
                            lines.indexOf(
                                    "invoke-static {v0},"
                                        + " Lcom/android/server/SystemServer;->useMultiClientIme(Landroid/content/Context;)Z");
                    check(
                            select > 0
                                    && lines.get(select - 1)
                                            .endsWith(
                                                    "->mSystemContext:Landroid/content/Context;"));
                    check(
                            lines.get(select + 1).equals("move-result v0")
                                    && lines.get(select + 2).startsWith("if-eqz v0, "));
                    check(
                            lines.get(select + 4)
                                    .contains("/MultiClientInputMethodManagerService$Lifecycle;"));
                    check(lines.get(select + 8).contains("/InputMethodManagerService$Lifecycle;"));
                    found = true;
                }
            }
        }

        check(found && selector);

        try {
            PassionInputManagerGuard.process(30, jar, input, false);
            throw new AssertionError("Previously patched input must be rejected");
        } catch (Failure expected) {
            check(expected.code.startsWith("DEX_EDIT"));
        }
    }
}
