package com.voyemu.prepare;

import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.builder.MutableMethodImplementation;
import org.jf.dexlib2.builder.instruction.BuilderInstruction10x;
import org.jf.dexlib2.builder.instruction.BuilderInstruction11x;
import org.jf.dexlib2.builder.instruction.BuilderInstruction21t;
import org.jf.dexlib2.builder.instruction.BuilderInstruction35c;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;
import org.jf.dexlib2.immutable.ImmutableClassDef;
import org.jf.dexlib2.immutable.ImmutableDexFile;
import org.jf.dexlib2.immutable.ImmutableMethod;
import org.jf.dexlib2.immutable.reference.ImmutableMethodReference;

import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;

/** Avoid restoring hardware group mute on a standard AudioControl HAL without that capability. */
final class PassionAudioGroupMuteGuard {
    static final String NAME = "passion-api30-audio-group-mute";
    static final String PIN = "3074e733100b4040bca2689faa997da0890cf8b8129c700283945ef9acbf1659";

    private static final String OWNER = "Lcom/android/car/audio/CarAudioService;";
    private static final String WRAPPER = "Lcom/android/car/audio/hal/AudioControlWrapper;";
    private static final String METHOD = "syncCacheMuteArrayStatus";

    private PassionAudioGroupMuteGuard() {}

    static byte[] process(int api, Path original, byte[] dex, boolean apply) throws Exception {
        need(api == 30 && dex != null && PIN.equals(FilesSupport.hash(original)));
        var source = new DexBackedDexFile(Opcodes.forApi(api), dex);
        var classes = new ArrayList<ClassDef>();
        boolean found = false;

        for (var type : source.getClasses()) {
            if (!type.getType().equals(OWNER)) {
                classes.add(type);
                continue;
            }

            var direct = new ArrayList<Method>();

            for (Method method : type.getDirectMethods()) {
                if (method.getName().equals(METHOD)) {
                    need(!found);
                    found = true;
                    validate(method);

                    if (apply) {
                        method = guard(method);
                    }
                }

                direct.add(method);
            }

            classes.add(
                    new ImmutableClassDef(
                            type.getType(),
                            type.getAccessFlags(),
                            type.getSuperclass(),
                            type.getInterfaces(),
                            type.getSourceFile(),
                            type.getAnnotations(),
                            type.getStaticFields(),
                            type.getInstanceFields(),
                            direct,
                            type.getVirtualMethods()));
        }

        need(found);

        return apply
                ? FrameworkDexMaterializer.serialize(
                        new ImmutableDexFile(source.getOpcodes(), classes))
                : dex;
    }

    private static void validate(Method method) {
        var body = method.getImplementation();

        need(
                method.getParameterTypes().isEmpty()
                        && method.getReturnType().equals("V")
                        && body != null
                        && body.getRegisterCount() == 7
                        && body.getTryBlocks().isEmpty());
        int units = 0;
        int muteCalls = 0;

        for (var instruction : body.getInstructions()) {
            if (instruction.getOpcode() == Opcode.INVOKE_INTERFACE
                    && instruction instanceof ReferenceInstruction reference
                    && reference
                            .getReference()
                            .toString()
                            .equals(WRAPPER + "->setGroupMute(IZ)I")) {
                need(units == 0x59);
                muteCalls++;
            }

            units += instruction.getCodeUnits();
        }

        need(units == 94 && muteCalls == 1);
    }

    private static Method guard(Method method) {
        var body = new MutableMethodImplementation(method.getImplementation());
        var original = body.newLabelForIndex(0);

        body.addInstruction(
                0,
                new BuilderInstruction35c(
                        Opcode.INVOKE_DIRECT,
                        1,
                        6,
                        0,
                        0,
                        0,
                        0,
                        new ImmutableMethodReference(
                                OWNER, "getAudioControlWrapperLocked", List.of(), WRAPPER)));
        body.addInstruction(1, new BuilderInstruction11x(Opcode.MOVE_RESULT_OBJECT, 0));
        body.addInstruction(
                2,
                new BuilderInstruction35c(
                        Opcode.INVOKE_INTERFACE,
                        1,
                        0,
                        0,
                        0,
                        0,
                        0,
                        new ImmutableMethodReference(
                                WRAPPER, "supportsExtFeature", List.of(), "Z")));
        body.addInstruction(3, new BuilderInstruction11x(Opcode.MOVE_RESULT, 0));
        body.addInstruction(4, new BuilderInstruction21t(Opcode.IF_NEZ, 0, original));
        body.addInstruction(5, new BuilderInstruction10x(Opcode.RETURN_VOID));

        return new ImmutableMethod(
                method.getDefiningClass(),
                method.getName(),
                method.getParameters(),
                method.getReturnType(),
                method.getAccessFlags(),
                method.getAnnotations(),
                method.getHiddenApiRestrictions(),
                body);
    }

    private static void need(boolean value) {
        Failure.require(
                value,
                "PASSION_AUDIO_GROUP_MUTE_CONTRACT",
                "Exact Passion audio hardware mute restore method required",
                3);
    }
}
