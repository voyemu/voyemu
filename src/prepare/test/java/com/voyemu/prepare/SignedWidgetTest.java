package com.voyemu.prepare;

import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.iface.instruction.Instruction;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;
import org.jf.dexlib2.iface.instruction.formats.Instruction21c;
import org.jf.dexlib2.iface.instruction.formats.Instruction22t;
import org.jf.dexlib2.iface.instruction.formats.Instruction35c;
import org.jf.dexlib2.immutable.instruction.ImmutableInstruction22t;
import org.jf.dexlib2.immutable.instruction.ImmutableInstruction35c;

import java.util.ArrayList;
import java.util.List;

/** Check the signed callback independently of the producer's widget rewrite. */
final class SignedWidgetTest {
    private static final String OWNER = "Lcom/pateo/voyah/mediaCard/home/h97cV2/BigMediaView97cV2;";
    private static final String ENUM = "Lcom/qinggan/media/helper/MediaEnum;";
    private static final String BEAN = "Lcom/pateo/voyah/mediaCard/home/inter/MediaBeanInter;";

    private record Callback(int registers, List<Instruction> code) {}

    private static Callback callback(byte[] dex) {
        var owner = WidgetBtMusicGuardTest.classes(dex).get(OWNER);

        for (var method : owner.getMethods()) {
            if (method.getName().equals("onItemClick")
                    && WidgetBtMusicGuardTest.parameters(method).equals(List.of(BEAN))) {
                var body = method.getImplementation();
                var code = new ArrayList<Instruction>();
                body.getInstructions().forEach(code::add);

                return new Callback(body.getRegisterCount(), code);
            }
        }

        throw new AssertionError("Missing widget callback");
    }

    static void check(byte[] original, byte[] signed) throws Exception {
        var before = callback(original);
        var after = callback(signed);
        int start = -1;

        for (int i = 0; i < before.code().size(); i++) {
            if (before.code().get(i) instanceof ReferenceInstruction ref
                    && ref.getReference().toString().equals(BEAN + "->getMediaEnum()" + ENUM)) {
                start = i + 2;
            }
        }

        if (start < 0 || !valid(before, after, start)) {
            throw new AssertionError("Invalid signed Bluetooth widget branch or OEM continuation");
        }

        var code = new ArrayList<>(after.code());
        var mutant = new Callback(after.registers(), code);
        var call = (Instruction35c) code.get(start + 2);
        code.set(
                start + 2,
                new ImmutableInstruction35c(
                        Opcode.INVOKE_DIRECT,
                        2,
                        call.getRegisterC(),
                        call.getRegisterD(),
                        0,
                        0,
                        0,
                        call.getReference()));

        if (valid(before, mutant, start)) {
            throw new AssertionError("Accepted direct call to protected openPage");
        }

        code.set(start + 2, call);
        var branch = (Instruction22t) code.get(start + 1);
        code.set(
                start + 1,
                new ImmutableInstruction22t(
                        Opcode.IF_NE,
                        branch.getRegisterA(),
                        branch.getRegisterB(),
                        branch.getCodeOffset() + code.get(start + 4).getCodeUnits()));

        if (valid(before, mutant, start)) {
            throw new AssertionError("Accepted jump past OEM context load");
        }

        code.set(start + 1, branch);
        code.set(start + 4, code.get(start + 3));

        if (valid(before, mutant, start) || valid(before, before, start)) {
            throw new AssertionError("Accepted lost OEM continuation or omitted widget branch");
        }
    }

    private static boolean valid(Callback before, Callback after, int start) throws Exception {
        var code = after.code();
        int selected = before.registers() - 1;

        if (after.registers() != before.registers()
                || code.size() != before.code().size() + 4
                || !(code.get(start) instanceof Instruction21c source)
                || source.getOpcode() != Opcode.SGET_OBJECT
                || source.getRegisterA() != 0
                || !source.getReference().toString().equals(ENUM + "->BT_MUSIC:" + ENUM)
                || !(code.get(start + 1) instanceof Instruction22t branch)
                || branch.getOpcode() != Opcode.IF_NE
                || branch.getRegisterA() != 0
                || branch.getRegisterB() != selected
                || !(code.get(start + 2) instanceof Instruction35c call)
                || call.getOpcode() != Opcode.INVOKE_VIRTUAL
                || call.getRegisterCount() != 2
                || call.getRegisterC() != selected - 1
                || call.getRegisterD() != selected
                || !call.getReference().toString().equals(OWNER + "->openPage(" + ENUM + ")V")
                || code.get(start + 3).getOpcode() != Opcode.RETURN_VOID
                || branch.getCodeOffset() != branch.getCodeUnits() + call.getCodeUnits() + 1) {
            return false;
        }

        var resumed = new ArrayList<>(code);
        resumed.subList(start, start + 4).clear();

        return FrameworkDexMaterializer.semantic(before.code())
                .equals(FrameworkDexMaterializer.semantic(resumed));
    }
}
