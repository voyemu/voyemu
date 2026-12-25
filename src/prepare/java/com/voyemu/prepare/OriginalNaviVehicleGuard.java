package com.voyemu.prepare;

import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.builder.MutableMethodImplementation;
import org.jf.dexlib2.builder.instruction.BuilderInstruction10x;
import org.jf.dexlib2.builder.instruction.BuilderInstruction11x;
import org.jf.dexlib2.builder.instruction.BuilderInstruction21c;
import org.jf.dexlib2.builder.instruction.BuilderInstruction21s;
import org.jf.dexlib2.builder.instruction.BuilderInstruction21t;
import org.jf.dexlib2.builder.instruction.BuilderInstruction22t;
import org.jf.dexlib2.builder.instruction.BuilderInstruction35c;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.iface.instruction.NarrowLiteralInstruction;
import org.jf.dexlib2.iface.instruction.OneRegisterInstruction;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;
import org.jf.dexlib2.immutable.ImmutableClassDef;
import org.jf.dexlib2.immutable.ImmutableDexFile;
import org.jf.dexlib2.immutable.ImmutableMethod;
import org.jf.dexlib2.immutable.reference.ImmutableFieldReference;
import org.jf.dexlib2.immutable.reference.ImmutableMethodReference;

import java.nio.file.Files;
import java.nio.file.Path;
import java.security.MessageDigest;
import java.util.ArrayList;
import java.util.HexFormat;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

public class OriginalNaviVehicleGuard {
    static final String VEHICLE = "Lcom/qinggan/vehicle/VehicleConfigHelper;",
            API = "Lcom/qinggan/os/SystemProperties;",
            HELPER = "Lcom/voyemu/qgapi/VehicleBroker;";

    static void need(boolean b, String s) {
        Failure.require(b, "ORIGINAL_NAVI_VEHICLE", s, 3);
    }

    static String hash(byte[] b) throws Exception {
        return HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(b));
    }

    static Map<String, ClassDef> classes(byte[] raw) {
        var a = new TreeMap<String, ClassDef>();

        for (ClassDef c : new DexBackedDexFile(Opcodes.forApi(30), raw).getClasses()) {
            need(a.put(c.getType(), c) == null, "duplicate");
        }

        return a;
    }

    static Method vehicleMethod(ClassDef c) {
        Method found = null;

        for (Method m : c.getMethods()) {
            if (m.getName().equals("getVehicleTypeID")
                    && m.getParameterTypes().isEmpty()
                    && m.getReturnType().equals("I")) {
                need(found == null, "duplicate");
                found = m;
            }
        }

        need(
                found != null
                        && found.getAccessFlags() == 9
                        && found.getImplementation() != null
                        && found.getImplementation().getRegisterCount() == 10,
                "signature");

        return found;
    }

    static Method nvramMethod(ClassDef c) {
        Method found = null;

        for (Method m : c.getMethods()) {
            if (m.getName().equals("nvramRead")
                    && m.getParameterTypes().equals(List.of("I"))
                    && m.getReturnType().equals("Ljava/lang/String;")) {
                need(found == null, "duplicate");
                found = m;
            }
        }

        need(
                found != null
                        && found.getAccessFlags() == 9
                        && found.getImplementation() != null
                        && found.getImplementation().getRegisterCount() == 3,
                "signature");

        return found;
    }

    static byte[] encode(Map<String, ClassDef> before, ClassDef owner, Method changed, byte[] raw)
            throws Exception {
        Map<String, ClassDef> out = new TreeMap<>();

        for (var c : before.values()) {
            if (!c.getType().equals(owner.getType())) {
                out.put(c.getType(), ImmutableClassDef.of(c));
                continue;
            }

            List<Method> d = new ArrayList<>(), v = new ArrayList<>();

            for (Method x : c.getDirectMethods()) {
                d.add(
                        x.getName().equals(changed.getName())
                                        && types(x).equals(types(changed))
                                        && x.getReturnType().equals(changed.getReturnType())
                                ? changed
                                : x);
            }

            for (Method x : c.getVirtualMethods()) {
                v.add(x);
            }

            out.put(
                    c.getType(),
                    new ImmutableClassDef(
                            c.getType(),
                            c.getAccessFlags(),
                            c.getSuperclass(),
                            c.getInterfaces(),
                            c.getSourceFile(),
                            c.getAnnotations(),
                            c.getStaticFields(),
                            c.getInstanceFields(),
                            d,
                            v));
        }

        byte[] encoded =
                FrameworkDexMaterializer.serialize(
                        new ImmutableDexFile(Opcodes.forApi(30), out.values()));
        encoded = HiddenApiOffsets.fix(raw, encoded);
        var after = classes(encoded);
        need(after.keySet().equals(out.keySet()), "classes");

        for (var e : out.entrySet()) {
            if (!FrameworkDexMaterializer.semantic(e.getValue())
                    .equals(FrameworkDexMaterializer.semantic(after.get(e.getKey())))) {
                throw new Failure("ORIGINAL_NAVI_VEHICLE", "semantic drift " + e.getKey(), 3);
            }
        }

        return encoded;
    }

    static byte[] vehicle(byte[] raw) throws Exception {
        var before = classes(raw);
        ClassDef owner = before.get(VEHICLE);

        need(owner != null, "owner");
        Method m = vehicleMethod(owner);
        var b = new MutableMethodImplementation(m.getImplementation());
        var ins = b.getInstructions();
        need(
                ins.size() > 5
                        && ins.get(0).getOpcode() == Opcode.SGET
                        && ins.get(1).getOpcode() == Opcode.IF_EQZ
                        && ins.get(2).getOpcode() == Opcode.RETURN
                        && ins.get(3).getOpcode() == Opcode.CONST_16
                        && ((OneRegisterInstruction) ins.get(3)).getRegisterA() == 0
                        && ((NarrowLiteralInstruction) ins.get(3)).getNarrowLiteral() == 43,
                "shape");
        need(
                ((ReferenceInstruction) ins.get(0))
                        .getReference()
                        .toString()
                        .equals(VEHICLE + "->sVehicleID:I"),
                "cache");
        b.replaceInstruction(
                3,
                new BuilderInstruction35c(
                        Opcode.INVOKE_STATIC,
                        0,
                        0,
                        0,
                        0,
                        0,
                        0,
                        new ImmutableMethodReference(HELPER, "lookup", List.of(), "I")));
        b.addInstruction(4, new BuilderInstruction11x(Opcode.MOVE_RESULT, 0));
        b.addInstruction(5, new BuilderInstruction10x(Opcode.NOP));
        b.addInstruction(
                6,
                new BuilderInstruction21c(
                        Opcode.SPUT, 0, new ImmutableFieldReference(VEHICLE, "sVehicleID", "I")));
        b.addInstruction(7, new BuilderInstruction11x(Opcode.RETURN, 0));
        b.addInstruction(8, new BuilderInstruction21s(Opcode.CONST_16, 0, 43));
        b.replaceInstruction(5, new BuilderInstruction21t(Opcode.IF_EQZ, 0, b.newLabelForIndex(8)));
        Method changed =
                new ImmutableMethod(
                        m.getDefiningClass(),
                        m.getName(),
                        m.getParameters(),
                        m.getReturnType(),
                        m.getAccessFlags(),
                        m.getAnnotations(),
                        m.getHiddenApiRestrictions(),
                        b);

        return encode(before, owner, changed, raw);
    }

    static byte[] nvram(byte[] raw) throws Exception {
        var before = classes(raw);
        ClassDef owner = before.get(API);

        need(owner != null, "owner");
        Method m = nvramMethod(owner);
        var b = new MutableMethodImplementation(m.getImplementation());
        var ins = b.getInstructions();
        // The OEM wrapper keeps one product branch and one fallthrough around the two private
        // NvramNative delegates; anything else is a different build.
        need(
                ins.size() == 14
                        && ins.get(0).getOpcode() == Opcode.SGET_OBJECT
                        && ins.get(1).getOpcode() == Opcode.CONST_STRING
                        && ins.get(2).getOpcode() == Opcode.INVOKE_VIRTUAL
                        && ins.get(3).getOpcode() == Opcode.MOVE_RESULT
                        && ins.get(4).getOpcode() == Opcode.IF_EQZ
                        && ins.get(5).getOpcode() == Opcode.CONST_STRING
                        && ins.get(6).getOpcode() == Opcode.CONST_STRING
                        && ins.get(7).getOpcode() == Opcode.INVOKE_STATIC
                        && ins.get(8).getOpcode() == Opcode.INVOKE_STATIC
                        && ins.get(9).getOpcode() == Opcode.MOVE_RESULT_OBJECT
                        && ins.get(10).getOpcode() == Opcode.RETURN_OBJECT
                        && ins.get(11).getOpcode() == Opcode.INVOKE_STATIC
                        && ins.get(12).getOpcode() == Opcode.MOVE_RESULT_OBJECT
                        && ins.get(13).getOpcode() == Opcode.RETURN_OBJECT,
                "shape");
        need(
                reference(ins.get(8)).equals(API + "->native_nvramread64(I)Ljava/lang/String;")
                        && reference(ins.get(11))
                                .equals(API + "->native_nvramread(I)Ljava/lang/String;"),
                "native wrappers");
        // Key 43 takes the broker path first; a caller that is not the map package keeps the
        // original OEM behavior. v0 and v1 are scratch registers of this three-register method,
        // and v2 holds the key parameter.
        b.addInstruction(0, new BuilderInstruction21s(Opcode.CONST_16, 0, 43));
        b.addInstruction(1, new BuilderInstruction10x(Opcode.NOP));
        b.addInstruction(
                2,
                new BuilderInstruction35c(
                        Opcode.INVOKE_STATIC,
                        0,
                        0,
                        0,
                        0,
                        0,
                        0,
                        new ImmutableMethodReference(HELPER, "lookup", List.of(), "I")));
        b.addInstruction(3, new BuilderInstruction11x(Opcode.MOVE_RESULT, 0));
        b.addInstruction(4, new BuilderInstruction10x(Opcode.NOP));
        b.addInstruction(
                5,
                new BuilderInstruction35c(
                        Opcode.INVOKE_STATIC,
                        1,
                        0,
                        0,
                        0,
                        0,
                        0,
                        new ImmutableMethodReference(
                                "Ljava/lang/String;",
                                "valueOf",
                                List.of("I"),
                                "Ljava/lang/String;")));
        b.addInstruction(6, new BuilderInstruction11x(Opcode.MOVE_RESULT_OBJECT, 0));
        b.addInstruction(7, new BuilderInstruction11x(Opcode.RETURN_OBJECT, 0));
        b.replaceInstruction(
                1, new BuilderInstruction22t(Opcode.IF_NE, 2, 0, b.newLabelForIndex(8)));
        b.replaceInstruction(4, new BuilderInstruction21t(Opcode.IF_EQZ, 0, b.newLabelForIndex(8)));
        Method changed =
                new ImmutableMethod(
                        m.getDefiningClass(),
                        m.getName(),
                        m.getParameters(),
                        m.getReturnType(),
                        m.getAccessFlags(),
                        m.getAnnotations(),
                        m.getHiddenApiRestrictions(),
                        b);

        return encode(before, owner, changed, raw);
    }

    static String reference(org.jf.dexlib2.iface.instruction.Instruction i) {
        return ((ReferenceInstruction) i).getReference().toString();
    }

    // Method.getParameterTypes() of an ImmutableMethod is an unsafe cast of getParameters(), so
    // the two sides hold MethodParameter objects, not strings; compare the rendered types.
    static List<String> types(Method m) {
        var out = new ArrayList<String>();

        for (CharSequence t : m.getParameterTypes()) {
            out.add(t.toString());
        }

        return out;
    }

    static byte[] apply(String input, String pin, int api, String abi, Path jar, byte[] raw)
            throws Exception {
        need(api == 30 && "arm64-v8a".equals(abi), "profile");
        need(pin != null && pin.equals(hash(Files.readAllBytes(jar))) && raw != null, "pin");

        if ("original:QGVehicle".equals(input)) {
            return vehicle(raw);
        }

        if ("original:QGAPI".equals(input)) {
            return nvram(raw);
        }

        need(false, "input");

        return raw;
    }
}
