package com.voyemu.prepare;

import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.iface.instruction.Instruction;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;

import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.ZipFile;

/**
 * The media widget Bluetooth branch on the actual Launcher of both firmware versions: the pinned
 * anchor is found, exactly four instructions are inserted, every other method keeps its bytes and
 * repeated or mispinned application is rejected.
 */
public final class WidgetBtMusicGuardTest {
    static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    static Map<String, ClassDef> classes(byte[] source) {
        var out = new TreeMap<String, ClassDef>();

        for (var type : new DexBackedDexFile(Opcodes.forApi(30), source).getClasses()) {
            check(out.put(type.getType(), type) == null, "duplicate class");
        }

        return out;
    }

    static List<String> parameters(Method method) {
        var types = new ArrayList<String>();

        for (CharSequence type : method.getParameterTypes()) {
            types.add(type.toString());
        }

        return types;
    }

    static byte[] entry(Path apk) throws Exception {
        try (var zip = new ZipFile(apk.toFile())) {
            return zip.getInputStream(zip.getEntry("classes2.dex")).readAllBytes();
        }
    }

    static boolean rejects(Throwing call) throws Exception {
        try {
            call.run();
        } catch (Failure expected) {
            return true;
        }

        return false;
    }

    interface Throwing {
        void run() throws Exception;
    }

    // Arguments: PROFILE LAUNCHER_APK SECOND_LAUNCHER_APK; the profile argument is unused, the
    // step constants admit the APK by its pin.
    public static void main(String[] arguments) throws Exception {
        String[] args = java.util.Arrays.copyOfRange(arguments, 1, arguments.length);

        for (Path launcher : List.of(Path.of(args[0]), Path.of(args[1]))) {
            byte[] source = entry(launcher);
            Map<String, Object> constants =
                    Map.of(StepConstants.PINS, List.of(FilesSupport.hash(launcher)));

            WidgetBtMusicGuard.validate(constants, 30, "arm64-v8a", launcher, source);

            byte[] patched = WidgetBtMusicGuard.apply(constants, 30, "arm64-v8a", launcher, source);

            check(!java.util.Arrays.equals(patched, source), "widget dex unchanged");

            var before = classes(source);
            var after = classes(patched);
            check(before.keySet().equals(after.keySet()), "widget class set changed");

            for (var entry : before.entrySet()) {
                boolean owner =
                        entry.getKey()
                                .equals(
                                        "Lcom/pateo/voyah/mediaCard/home/h97cV2/BigMediaView97cV2;");
                int patchedCallbacks = 0;

                for (Method method : entry.getValue().getMethods()) {
                    Method changed = null;

                    for (Method candidate : after.get(entry.getKey()).getMethods()) {
                        if (candidate.getName().equals(method.getName())
                                && parameters(candidate).equals(parameters(method))
                                && candidate.getReturnType().equals(method.getReturnType())) {
                            changed = candidate;
                        }
                    }

                    check(changed != null, "method lost: " + method.getName());

                    boolean click =
                            owner
                                    && method.getName().equals("onItemClick")
                                    && parameters(method)
                                            .equals(
                                                    List.of(
                                                            "Lcom/pateo/voyah/mediaCard/home/inter/MediaBeanInter;"));

                    if (!click) {
                        check(
                                FrameworkDexMaterializer.semantic(method)
                                        .equals(FrameworkDexMaterializer.semantic(changed)),
                                "untouched method changed: " + method.getName());

                        continue;
                    }

                    int jumps = 0;
                    var changedCode = new ArrayList<Instruction>();

                    for (Instruction instruction : changed.getImplementation().getInstructions()) {
                        changedCode.add(instruction);
                    }

                    for (Instruction instruction : changedCode) {
                        if (instruction instanceof ReferenceInstruction reference
                                && reference
                                        .getReference()
                                        .toString()
                                        .contains(
                                                "BigMediaView97cV2;->openPage("
                                                    + "Lcom/qinggan/media/helper/MediaEnum;)V")) {
                            check(
                                    instruction.getOpcode() == org.jf.dexlib2.Opcode.INVOKE_VIRTUAL,
                                    "protected openPage requires a virtual invocation");
                            int index = changedCode.indexOf(instruction);
                            var skip =
                                    (org.jf.dexlib2.iface.instruction.OffsetInstruction)
                                            changedCode.get(index - 1);
                            check(
                                    skip.getOpcode() == org.jf.dexlib2.Opcode.IF_NE
                                            && skip.getCodeOffset()
                                                    == skip.getCodeUnits()
                                                            + instruction.getCodeUnits()
                                                            + 1
                                            && changedCode.get(index + 1).getOpcode()
                                                    == org.jf.dexlib2.Opcode.RETURN_VOID
                                            && changedCode.get(index + 2).getOpcode()
                                                    == org.jf.dexlib2.Opcode.SGET_OBJECT,
                                    "non-Bluetooth selection must resume at the context load");
                            jumps++;
                        }
                    }

                    int beforeSize = 0;

                    for (Instruction ignored : method.getImplementation().getInstructions()) {
                        beforeSize++;
                    }

                    check(changedCode.size() == beforeSize + 4, "widget callback size");
                    check(jumps == 1, "widget callback page jumps: " + jumps);
                    patchedCallbacks++;
                }

                check(!owner || patchedCallbacks == 1, "owner method count: " + patchedCallbacks);
            }

            check(
                    rejects(() ->
                            WidgetBtMusicGuard.validate(
                                    constants, 30, "arm64-v8a", launcher, patched)),
                    "repeated widget patch accepted");
            check(
                    rejects(() ->
                            WidgetBtMusicGuard.validate(
                                    Map.of(StepConstants.PINS, List.of("dead")),
                                    30,
                                    "arm64-v8a",
                                    launcher,
                                    source)),
                    "wrong widget pin accepted");
            check(
                    rejects(() ->
                            WidgetBtMusicGuard.validate(
                                    constants, 29, "arm64-v8a", launcher, source)),
                    "wrong API accepted");
            check(
                    rejects(() ->
                            WidgetBtMusicGuard.validate(constants, 30, "x86_64", launcher, source)),
                    "wrong ABI accepted");
        }

        System.out.println("widget Bluetooth branch verified");
    }
}
