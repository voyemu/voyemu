package com.voyemu.prepare;

import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.iface.instruction.Instruction;
import org.jf.dexlib2.iface.instruction.OneRegisterInstruction;
import org.jf.dexlib2.iface.instruction.TwoRegisterInstruction;
import org.jf.dexlib2.immutable.ImmutableClassDef;
import org.jf.dexlib2.immutable.ImmutableDexFile;
import org.jf.dexlib2.immutable.ImmutableField;
import org.jf.dexlib2.immutable.ImmutableMethod;
import org.jf.dexlib2.immutable.ImmutableMethodImplementation;
import org.jf.dexlib2.immutable.ImmutableMethodParameter;
import org.jf.dexlib2.immutable.instruction.ImmutableInstruction;
import org.jf.dexlib2.immutable.instruction.ImmutableInstruction10x;
import org.jf.dexlib2.immutable.instruction.ImmutableInstruction11x;
import org.jf.dexlib2.immutable.instruction.ImmutableInstruction21c;
import org.jf.dexlib2.immutable.instruction.ImmutableInstruction35c;
import org.jf.dexlib2.immutable.reference.ImmutableFieldReference;
import org.jf.dexlib2.immutable.reference.ImmutableMethodReference;
import org.jf.dexlib2.immutable.value.ImmutableNullEncodedValue;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;

/**
 * The media widget Bluetooth branch against a synthetic Launcher: the structural anchor accepts
 * both pinned register layouts, inserts exactly four instructions before the untouched flow and
 * every anchor drift, a repeated branch and a missing same-view page method are rejected.
 */
public final class WidgetBtMusicSyntheticTest {
    static final String OWNER = "Lcom/pateo/voyah/mediaCard/home/h97cV2/BigMediaView97cV2;",
            BEAN = "Lcom/pateo/voyah/mediaCard/home/inter/MediaBeanInter;",
            ENUM = "Lcom/qinggan/media/helper/MediaEnum;",
            CONTEXT_CLASS = "Lcom/qinggan/app/service/utils/ContextUtils;",
            CONTEXT = "Landroid/content/Context;";

    static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    private static ImmutableInstruction read(int register) {
        return new ImmutableInstruction35c(
                Opcode.INVOKE_INTERFACE,
                1,
                register,
                0,
                0,
                0,
                0,
                new ImmutableMethodReference(BEAN, "getMediaEnum", List.of(), ENUM));
    }

    private static ImmutableInstruction constant() {
        return new ImmutableInstruction21c(
                Opcode.SGET_OBJECT,
                0,
                new ImmutableFieldReference(CONTEXT_CLASS, "context", CONTEXT));
    }

    private static ImmutableMethod callback(
            int registers, int bean, List<ImmutableInstruction> flow) {
        var code = new ArrayList<ImmutableInstruction>();

        code.add(read(bean));
        code.add(new ImmutableInstruction11x(Opcode.MOVE_RESULT_OBJECT, bean));
        code.addAll(flow);
        code.add(new ImmutableInstruction10x(Opcode.RETURN_VOID));

        return new ImmutableMethod(
                OWNER,
                "onItemClick",
                List.of(new ImmutableMethodParameter(BEAN, Set.of(), null)),
                "V",
                0x1,
                Set.of(),
                Set.of(),
                new ImmutableMethodImplementation(registers, code, List.of(), List.of()));
    }

    private static ImmutableMethod page(String name) {
        return new ImmutableMethod(
                OWNER,
                name,
                List.of(new ImmutableMethodParameter(ENUM, Set.of(), null)),
                "V",
                0x4,
                Set.of(),
                Set.of(),
                new ImmutableMethodImplementation(
                        3,
                        List.of(new ImmutableInstruction10x(Opcode.RETURN_VOID)),
                        List.of(),
                        List.of()));
    }

    private static byte[] serialize(
            int registers, int bean, List<ImmutableInstruction> flow, List<Method> ownerMethods) {
        var methods = new ArrayList<Method>(ownerMethods);
        var callback = callback(registers, bean, flow);

        methods.removeIf(method -> method.getName().equals(callback.getName()));
        methods.add(callback);

        var classes =
                List.<ClassDef>of(
                        new ImmutableClassDef(
                                BEAN,
                                0x601,
                                null,
                                List.of(),
                                null,
                                List.of(),
                                List.of(),
                                List.of(
                                        new ImmutableMethod(
                                                BEAN,
                                                "getMediaEnum",
                                                List.of(),
                                                ENUM,
                                                0x401,
                                                Set.of(),
                                                Set.of(),
                                                null))),
                        new ImmutableClassDef(
                                ENUM,
                                0x1,
                                "Ljava/lang/Enum;",
                                List.of(),
                                null,
                                List.of(),
                                List.of(
                                        new ImmutableField(
                                                ENUM,
                                                "BT_MUSIC",
                                                ENUM,
                                                0x19,
                                                ImmutableNullEncodedValue.INSTANCE,
                                                List.of(),
                                                Set.of())),
                                List.of()),
                        new ImmutableClassDef(
                                CONTEXT_CLASS,
                                0x1,
                                "Ljava/lang/Object;",
                                List.of(),
                                null,
                                List.of(),
                                List.of(
                                        new ImmutableField(
                                                CONTEXT_CLASS,
                                                "context",
                                                CONTEXT,
                                                0x19,
                                                ImmutableNullEncodedValue.INSTANCE,
                                                List.of(),
                                                Set.of())),
                                List.of()),
                        new ImmutableClassDef(
                                OWNER,
                                0x1,
                                "Ljava/lang/Object;",
                                List.of(),
                                null,
                                List.of(),
                                List.of(),
                                methods));

        try {
            return FrameworkDexMaterializer.serialize(
                    new ImmutableDexFile(Opcodes.forApi(30), classes));
        } catch (Exception failure) {
            throw new AssertionError(failure);
        }
    }

    private static byte[] widget(
            int registers, int bean, List<ImmutableInstruction> flow, String page) {
        return serialize(
                registers, bean, flow, List.of(page(page), callback(registers, bean, flow)));
    }

    private static Path pin(byte[] dex) throws Exception {
        Path file = Files.createTempFile("widget-bt-music", ".dex");

        Files.write(file, dex);
        file.toFile().deleteOnExit();

        return file;
    }

    private static boolean rejects(byte[] dex) throws Exception {
        Path apk = pin(dex);
        Map<String, Object> constants = Map.of(StepConstants.PINS, List.of(FilesSupport.hash(apk)));

        try {
            WidgetBtMusicGuard.validate(constants, 30, "arm64-v8a", apk, dex);

            return false;
        } catch (Failure expected) {
            return true;
        }
    }

    // Arguments: ROOT NEW (both unused, the synthetic dex is built in memory).
    public static void main(String[] arguments) throws Exception {
        List<ImmutableInstruction> original = List.of(constant());

        for (int[] layout : new int[][] {{4, 3}, {5, 4}}) {
            byte[] dex = widget(layout[0], layout[1], original, "openPage");
            Path apk = pin(dex);
            byte[] patched =
                    WidgetBtMusicGuard.apply(
                            Map.of(StepConstants.PINS, List.of(FilesSupport.hash(apk))),
                            30,
                            "arm64-v8a",
                            apk,
                            dex);
            var classes = new TreeMap<String, ClassDef>();

            for (var type : new DexBackedDexFile(Opcodes.forApi(30), patched).getClasses()) {
                classes.put(type.getType(), type);
            }

            Method click = null;

            for (Method method : classes.get(OWNER).getMethods()) {
                if (method.getName().equals("onItemClick")) {
                    click = method;
                }
            }

            List<Instruction> code = new ArrayList<>();

            for (Instruction instruction : click.getImplementation().getInstructions()) {
                code.add(instruction);
            }

            int anchor = -1;

            for (int i = 0; i < code.size(); i++) {
                if (code.get(i).getOpcode() == Opcode.INVOKE_INTERFACE) {
                    anchor = i;
                }
            }

            check(anchor == 0, "anchor moved: " + anchor);
            check(code.get(1).getOpcode() == Opcode.MOVE_RESULT_OBJECT, "result moved");
            check(code.get(2).getOpcode() == Opcode.SGET_OBJECT, "no branch constant");
            check(code.get(3).getOpcode() == Opcode.IF_NE, "no source check");
            check(code.get(4).getOpcode() == Opcode.INVOKE_VIRTUAL, "no page jump");
            check(code.get(5).getOpcode() == Opcode.RETURN_VOID, "no early return");
            check(
                    ((OneRegisterInstruction) code.get(2)).getRegisterA() == 0
                            && ((TwoRegisterInstruction) code.get(3)).getRegisterB() == layout[1],
                    "branch registers");
            check(code.get(6).getOpcode() == Opcode.SGET_OBJECT, "original flow changed");
            var jump = (org.jf.dexlib2.iface.instruction.OffsetInstruction) code.get(3);
            check(
                    jump.getCodeOffset()
                            == code.subList(3, 6).stream()
                                    .mapToInt(Instruction::getCodeUnits)
                                    .sum(),
                    "non-Bluetooth branch skips original instructions: " + jump.getCodeOffset());
            check(code.size() == 8, "patched size: " + code.size());
            check(rejects(patched), "repeated patch accepted");
        }

        check(rejects(widget(4, 2, original, "openPage")), "off-layout source register accepted");
        check(
                rejects(
                        widget(
                                4,
                                3,
                                List.of(
                                        read(3),
                                        new ImmutableInstruction11x(Opcode.MOVE_RESULT_OBJECT, 3)),
                                "openPage")),
                "double anchor accepted");
        check(rejects(widget(4, 3, List.of(), "openPage")), "drifted resume flow accepted");
        check(rejects(widget(4, 3, original, "openMediaPage")), "foreign page method accepted");

        System.out.println("synthetic widget branch verified");
    }
}
