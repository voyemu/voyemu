package com.voyemu.prepare;

import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.builder.MutableMethodImplementation;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.immutable.ImmutableMethod;

import java.util.Map;
import java.util.TreeMap;

/** Shared class and instruction lookups of the Passion API 30 DEX guards. */
final class PassionDexClasses {
    private PassionDexClasses() {}

    private static void require(boolean value) {
        Failure.require(value, "PASSION_DEX_CONTRACT", "Exact Passion DEX layout required", 3);
    }

    static Map<String, ClassDef> classes(byte[] bytes) {
        var out = new TreeMap<String, ClassDef>();

        for (var c : new DexBackedDexFile(Opcodes.forApi(30), bytes).getClasses()) {
            require(out.put(c.getType(), c) == null);
        }

        return out;
    }

    static int index(MutableMethodImplementation body, int address) {
        int offset = 0;

        for (int i = 0; i < body.getInstructions().size(); i++) {
            if (offset == address) {
                return i;
            }

            offset += body.getInstructions().get(i).getCodeUnits();
        }

        throw new Failure("PASSION_DEX_CONTRACT", "Exact instruction boundary required", 3);
    }

    static Method copy(Method m, MutableMethodImplementation body) {
        return new ImmutableMethod(
                m.getDefiningClass(),
                m.getName(),
                m.getParameters(),
                m.getReturnType(),
                m.getAccessFlags(),
                m.getAnnotations(),
                m.getHiddenApiRestrictions(),
                body);
    }
}
