package com.voyemu.prepare;

import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.iface.instruction.Instruction;
import org.jf.dexlib2.iface.instruction.OffsetInstruction;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;

/**
 * Both vehicle guard modes on the real OEM payload JAR of one profile: the QGVehicle class rewrite
 * of the firmware that ships the jar, and the QGAPI NVRAM wrapper rewrite of the firmware that
 * keeps the car type reader in its Navi APK. Foreign pins, ABIs, inputs and reapply are rejected.
 */
public class OriginalNaviVehicleGuardTest {
    static void check(boolean x, String s) {
        if (!x) {
            throw new AssertionError(s);
        }
    }

    static boolean rejects(String input, String pin, int api, String abi, Path jar, byte[] dex)
            throws Exception {
        try {
            OriginalNaviVehicleGuard.apply(input, pin, api, abi, jar, dex);
        } catch (RuntimeException e) {
            return true;
        }

        return false;
    }

    static void checkVehicleShape(List<Instruction> x, List<Instruction> y) throws Exception {
        check(y.size() == x.size() + 5, "size");
        check(
                y.get(0).getOpcode() == Opcode.SGET
                        && y.get(1).getOpcode() == Opcode.IF_EQZ
                        && y.get(2).getOpcode() == Opcode.RETURN,
                "cached return");
        check(
                y.get(3) instanceof ReferenceInstruction
                        && ((ReferenceInstruction) y.get(3))
                                .getReference()
                                .toString()
                                .equals(OriginalNaviVehicleGuard.HELPER + "->lookup()I"),
                "helper");
        check(
                y.get(4).getOpcode() == Opcode.MOVE_RESULT
                        && y.get(5).getOpcode() == Opcode.IF_EQZ
                        && y.get(6).getOpcode() == Opcode.SPUT
                        && y.get(7).getOpcode() == Opcode.RETURN
                        && y.get(8).getOpcode() == Opcode.CONST_16,
                "branch shape");
        int pc = 0, first = -1, second = -1, helper = -1, original = -1;

        for (int i = 0; i < y.size(); i++) {
            if (i == 1) {
                first = pc + ((OffsetInstruction) y.get(i)).getCodeOffset();
            }

            if (i == 3) {
                helper = pc;
            }

            if (i == 5) {
                second = pc + ((OffsetInstruction) y.get(i)).getCodeOffset();
            }

            if (i == 8) {
                original = pc;
            }

            pc += y.get(i).getCodeUnits();
        }

        check(first == helper && second == original, "branch targets");

        for (int i = 3; i < x.size(); i++) {
            check(
                    FrameworkDexMaterializer.semantic(x.get(i))
                            .equals(FrameworkDexMaterializer.semantic(y.get(i + 5))),
                    "original branch drift at " + i);
        }
    }

    static void checkNvramShape(List<Instruction> x, List<Instruction> y) throws Exception {
        if (y.size() != x.size() + 8) {
            var dump = new StringBuilder();

            for (Instruction i : y) {
                dump.append(i.getOpcode()).append(' ');
            }

            throw new AssertionError("size " + y.size() + " vs " + (x.size() + 8) + ": " + dump);
        }

        check(
                y.get(0).getOpcode() == Opcode.CONST_16
                        && y.get(1).getOpcode() == Opcode.IF_NE
                        && y.get(2) instanceof ReferenceInstruction
                        && ((ReferenceInstruction) y.get(2))
                                .getReference()
                                .toString()
                                .equals(OriginalNaviVehicleGuard.HELPER + "->lookup()I")
                        && y.get(3).getOpcode() == Opcode.MOVE_RESULT
                        && y.get(4).getOpcode() == Opcode.IF_EQZ
                        && y.get(5) instanceof ReferenceInstruction
                        && ((ReferenceInstruction) y.get(5))
                                .getReference()
                                .toString()
                                .equals("Ljava/lang/String;->valueOf(I)Ljava/lang/String;")
                        && y.get(6).getOpcode() == Opcode.MOVE_RESULT_OBJECT
                        && y.get(7).getOpcode() == Opcode.RETURN_OBJECT,
                "guard prologue");
        int pc = 0, keySkip = -1, emptySkip = -1, original = -1;

        for (int i = 0; i < y.size(); i++) {
            if (i == 1) {
                keySkip = pc + ((OffsetInstruction) y.get(i)).getCodeOffset();
            }

            if (i == 4) {
                emptySkip = pc + ((OffsetInstruction) y.get(i)).getCodeOffset();
            }

            if (i == 8) {
                original = pc;
            }

            pc += y.get(i).getCodeUnits();
        }

        check(keySkip == original && emptySkip == original, "branch targets");

        for (int i = 0; i < x.size(); i++) {
            check(
                    FrameworkDexMaterializer.semantic(x.get(i))
                            .equals(FrameworkDexMaterializer.semantic(y.get(i + 8))),
                    "original branch drift at " + i);
        }
    }

    static void run(String input, String owner, String mode, String pin, Path jar, byte[] orig)
            throws Exception {
        byte[] out = OriginalNaviVehicleGuard.apply(input, pin, 30, "arm64-v8a", jar, orig);
        Method old = method(classes(orig).get(owner), mode),
                now = method(classes(out).get(owner), mode);
        List<Instruction> x = new ArrayList<>(), y = new ArrayList<>();

        old.getImplementation().getInstructions().forEach(x::add);
        now.getImplementation().getInstructions().forEach(y::add);

        if (mode.equals("vehicle")) {
            checkVehicleShape(x, y);
        } else {
            checkNvramShape(x, y);
        }

        for (byte[] b : List.of(out, java.util.Arrays.copyOf(orig, orig.length - 1))) {
            check(rejects(input, pin, 30, "arm64-v8a", jar, b), "bad dex accepted");
        }

        check(rejects(input, pin, 29, "arm64-v8a", jar, orig), "bad API");
        check(rejects(input, pin, 30, "x86_64", jar, orig), "bad ABI");
        check(rejects(input, "0".repeat(64), 30, "arm64-v8a", jar, orig), "bad pin");
        check(rejects("original:Other", pin, 30, "arm64-v8a", jar, orig), "bad input");
    }

    static Map<String, org.jf.dexlib2.iface.ClassDef> classes(byte[] raw) {
        return OriginalNaviVehicleGuard.classes(raw);
    }

    static Method method(org.jf.dexlib2.iface.ClassDef c, String mode) {
        return mode.equals("vehicle")
                ? OriginalNaviVehicleGuard.vehicleMethod(c)
                : OriginalNaviVehicleGuard.nvramMethod(c);
    }

    public static void main(String[] a) throws Exception {
        check(a.length == 4, "ROOT PROFILE JAR WORK required");
        Path root = Path.of(a[0]).toRealPath(), jar = Path.of(a[2]).toRealPath();
        String profile = a[1];
        var definition =
                Json.object(
                        Json.parse(
                                Files.readString(
                                        root.resolve("profiles/" + profile + "/profile.json"))));
        var original = Json.obj(definition, "original");
        boolean external = original.containsKey("QGVehicle");
        String input = external ? "original:QGVehicle" : "original:QGAPI";
        String pin =
                Json.str(Json.object(original.get(external ? "QGVehicle" : "QGAPI")), "sha256");
        check(
                pin.equals(OriginalNaviVehicleGuard.hash(Files.readAllBytes(jar))),
                "jar pin differs");
        byte[] orig = NativeCore.entries(jar).get("classes.dex");

        run(
                input,
                external ? OriginalNaviVehicleGuard.VEHICLE : OriginalNaviVehicleGuard.API,
                external ? "vehicle" : "nvram",
                pin,
                jar,
                orig);
        System.out.println(
                "PASS vehicle guard on the "
                        + (external ? "QGVehicle class rewrite" : "QGAPI wrapper rewrite")
                        + " for "
                        + profile);
    }
}
