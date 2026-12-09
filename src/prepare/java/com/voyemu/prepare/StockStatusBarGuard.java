package com.voyemu.prepare;

import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.builder.MutableMethodImplementation;
import org.jf.dexlib2.builder.instruction.BuilderInstruction35c;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.iface.instruction.FiveRegisterInstruction;
import org.jf.dexlib2.iface.instruction.Instruction;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;
import org.jf.dexlib2.immutable.ImmutableClassDef;
import org.jf.dexlib2.immutable.ImmutableDexFile;
import org.jf.dexlib2.immutable.ImmutableMethod;
import org.jf.dexlib2.immutable.reference.ImmutableMethodReference;

import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;

/** Only the pinned AOSP status-bar window is collapsed; OEM bars retain their own lifecycle. */
final class StockStatusBarGuard {
    static final String NAME = "api30-stock-statusbar";
    static final String OWNER = "Lcom/android/systemui/statusbar/phone/StatusBarWindowController;",
            ROUTER = "Lcom/voyemu/output/StockStatusBarWindow;";
    static final Set<String> METHODS = Set.of("attach", "apply");
    // The stock navigation bar asks the window manager whether its display has one; only the
    // default display keeps the AOSP bar.
    static final String
            NAVIGATION_OWNER = "Lcom/android/systemui/statusbar/NavigationBarController;",
            NAVIGATION_ROUTER = "Lcom/voyemu/output/StockNavigationBarWindow;",
            NAVIGATION_METHOD = "createNavigationBar",
            NAVIGATION_QUERY = "Landroid/view/IWindowManager;->hasNavigationBar(I)Z";

    private static void require(boolean b) {
        Failure.require(
                b,
                "STOCK_STATUSBAR_CONTRACT",
                "Exact qinggan11 AOSP status-bar window contract required",
                3);
    }

    static boolean target(Method m) {
        return METHODS.contains(m.getName())
                && m.getParameterTypes()
                        .equals(
                                m.getName().equals("attach")
                                        ? List.of()
                                        : List.of(
                                                OWNER.substring(0, OWNER.length() - 1) + "$State;"))
                && m.getReturnType().equals("V");
    }

    static List<Method> methods(byte[] dex) {
        var out = new ArrayList<Method>();

        for (var c : new DexBackedDexFile(Opcodes.forApi(30), dex).getClasses()) {
            if (c.getType().equals(OWNER)) {
                for (var m : c.getMethods()) {
                    if (target(m)) {
                        out.add(m);
                    }
                }
            }
        }

        require(out.size() == 2);

        return out;
    }

    /** The one stock navigation-bar method that creates a bar for a display. */
    static Method navigationMethod(byte[] dex) {
        for (var c : new DexBackedDexFile(Opcodes.forApi(30), dex).getClasses()) {
            if (!c.getType().equals(NAVIGATION_OWNER)) {
                continue;
            }

            Method found = null;

            for (var m : c.getMethods()) {
                if (!m.getName().equals(NAVIGATION_METHOD)
                        || !m.getParameterTypes()
                                .equals(
                                        List.of(
                                                "Landroid/view/Display;",
                                                "Lcom/android/internal/statusbar/RegisterStatusBarResult;"))
                        || !m.getReturnType().equals("V")
                        || m.getAccessFlags() != 0
                        || m.getImplementation() == null
                        || m.getImplementation().getRegisterCount() != 12
                        || m.getImplementation().getTryBlocks().size() != 1) {
                    continue;
                }

                require(found == null);
                found = m;
            }

            require(found != null);

            return found;
        }

        require(false);

        return null;
    }

    /** The address of the single navigation-bar query of that method. */
    static int navigationQuery(Method m, boolean inverse) {
        require(m.getImplementation() != null);
        int address = 0, found = -1, count = 0;

        for (var instruction : m.getImplementation().getInstructions()) {
            if (instruction instanceof ReferenceInstruction reference
                    && reference
                            .getReference()
                            .toString()
                            .equals(inverse ? navigationReference(true) : NAVIGATION_QUERY)) {
                found = address;
                count++;
            }

            address += instruction.getCodeUnits();
        }

        require(count == 1);

        return found;
    }

    static String navigationReference(boolean inverse) {
        return (inverse ? NAVIGATION_ROUTER : "Landroid/view/IWindowManager;")
                + "->hasNavigationBar("
                + (inverse ? "Landroid/view/IWindowManager;" : "")
                + "I)Z";
    }

    static Method routedNavigation(Method m, boolean inverse) {
        require(
                m.getImplementation() != null
                        && m.getImplementation().getRegisterCount() == 12
                        && m.getImplementation().getTryBlocks().size() == 1);
        var body = new MutableMethodImplementation(m.getImplementation());
        var selected = navigationQuery(m, inverse);
        require(selected == 0x11);
        int address = 0, replaced = 0;

        for (int i = 0; i < body.getInstructions().size(); i++) {
            var instruction = body.getInstructions().get(i);

            if (address == selected) {
                body.replaceInstruction(i, routedNavigationCall(instruction, inverse));
                replaced++;
            }

            address += instruction.getCodeUnits();
        }

        require(replaced == 1);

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

    static BuilderInstruction35c routedNavigationCall(Instruction instruction, boolean inverse) {
        require(
                instruction.getOpcode()
                                == (inverse ? Opcode.INVOKE_STATIC : Opcode.INVOKE_INTERFACE)
                        && instruction instanceof FiveRegisterInstruction
                        && instruction instanceof ReferenceInstruction);
        var old = (FiveRegisterInstruction) instruction;
        require(
                ((ReferenceInstruction) instruction)
                                .getReference()
                                .toString()
                                .equals(inverse ? navigationReference(true) : NAVIGATION_QUERY)
                        && old.getRegisterCount() == 2
                        && old.getRegisterC() == 0
                        && old.getRegisterD() == 4);

        return new BuilderInstruction35c(
                inverse ? Opcode.INVOKE_INTERFACE : Opcode.INVOKE_STATIC,
                2,
                old.getRegisterC(),
                old.getRegisterD(),
                0,
                0,
                0,
                new ImmutableMethodReference(
                        inverse ? "Landroid/view/IWindowManager;" : NAVIGATION_ROUTER,
                        "hasNavigationBar",
                        inverse ? List.of("I") : List.of("Landroid/view/IWindowManager;", "I"),
                        "Z"));
    }

    /** The navigation controller with its one query routed to the helper, or restored. */
    static ClassDef routedNavigationClass(ClassDef navigation, boolean inverse) {
        var direct = new ArrayList<Method>();
        var virtual = new ArrayList<Method>();
        int replaced = 0;

        for (var m : navigation.getDirectMethods()) {
            if (m.getName().equals(NAVIGATION_METHOD)) {
                direct.add(routedNavigation(m, inverse));
                replaced++;
            } else {
                direct.add(m);
            }
        }

        for (var m : navigation.getVirtualMethods()) {
            if (m.getName().equals(NAVIGATION_METHOD)) {
                virtual.add(routedNavigation(m, inverse));
                replaced++;
            } else {
                virtual.add(m);
            }
        }

        require(replaced == 1);

        return new ImmutableClassDef(
                navigation.getType(),
                navigation.getAccessFlags(),
                navigation.getSuperclass(),
                navigation.getInterfaces(),
                navigation.getSourceFile(),
                navigation.getAnnotations(),
                navigation.getStaticFields(),
                navigation.getInstanceFields(),
                direct,
                virtual);
    }

    static void validate(Map<String, Object> constants, int api, Path original, byte[] dex)
            throws Exception {
        require(
                api == 30
                        && original != null
                        && StepConstants.admits(constants, FilesSupport.hash(original)));
        require(dex != null);

        for (var m : methods(dex)) {
            require(
                    m.getAccessFlags() == (m.getName().equals("attach") ? 1 : 2)
                            && m.getImplementation() != null
                            && m.getImplementation().getRegisterCount()
                                    == (m.getName().equals("attach") ? 8 : 3)
                            && m.getImplementation().getTryBlocks().isEmpty());
        }

        routedNavigation(navigationMethod(dex), false);
    }

    static Method routed(Method m, boolean inverse) {
        var body = new MutableMethodImplementation(m.getImplementation());
        int address = 0, replaced = 0;

        for (int i = 0; i < body.getInstructions().size(); i++) {
            var instruction = body.getInstructions().get(i);

            if (address == (m.getName().equals("attach") ? 0x43 : 0x18)) {
                boolean add = m.getName().equals("attach");
                body.replaceInstruction(i, routedCall(instruction, add, inverse));
                replaced++;
            }

            address += instruction.getCodeUnits();
        }

        require(replaced == 1);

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

    static String routedReference(boolean add, boolean inverse) {
        return (inverse ? ROUTER : "Landroid/view/WindowManager;")
                + "->"
                + (add ? "addView" : "updateViewLayout")
                + (inverse
                        ? "(Landroid/view/WindowManager;Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V"
                        : "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V");
    }

    static BuilderInstruction35c routedCall(Instruction instruction, boolean add, boolean inverse) {
        require(
                instruction.getOpcode()
                                == (inverse ? Opcode.INVOKE_STATIC : Opcode.INVOKE_INTERFACE)
                        && instruction instanceof FiveRegisterInstruction
                        && instruction instanceof ReferenceInstruction);
        var old = (FiveRegisterInstruction) instruction;
        var reference = ((ReferenceInstruction) instruction).getReference().toString();
        require(
                reference.equals(routedReference(add, inverse))
                        && old.getRegisterCount() == 3
                        && old.getRegisterC() == (add ? 1 : 2)
                        && old.getRegisterD() == (add ? 2 : 0)
                        && old.getRegisterE() == (add ? 0 : 1));
        var params =
                List.of(
                        "Landroid/view/WindowManager;",
                        "Landroid/view/View;",
                        "Landroid/view/ViewGroup$LayoutParams;");

        return new BuilderInstruction35c(
                inverse ? Opcode.INVOKE_INTERFACE : Opcode.INVOKE_STATIC,
                3,
                old.getRegisterC(),
                old.getRegisterD(),
                old.getRegisterE(),
                old.getRegisterF(),
                old.getRegisterG(),
                new ImmutableMethodReference(
                        inverse ? "Landroid/view/WindowManager;" : ROUTER,
                        add ? "addView" : "updateViewLayout",
                        inverse ? params.subList(1, 3) : params,
                        "V"));
    }

    static byte[] apply(Map<String, Object> constants, int api, Path original, byte[] dex)
            throws Exception {
        validate(constants, api, original, dex);
        var classes = new TreeMap<String, ClassDef>();

        for (var c : new DexBackedDexFile(Opcodes.forApi(30), dex).getClasses()) {
            require(classes.put(c.getType(), c) == null);
        }

        ClassDef selected = classes.get(OWNER);
        var direct = new ArrayList<Method>();
        var virtual = new ArrayList<Method>();
        int replaced = 0;

        for (var m : selected.getDirectMethods()) {
            if (target(m)) {
                direct.add(routed(m, false));
                replaced++;
            } else {
                direct.add(m);
            }
        }

        for (var m : selected.getVirtualMethods()) {
            if (target(m)) {
                virtual.add(routed(m, false));
                replaced++;
            } else {
                virtual.add(m);
            }
        }

        require(replaced == 2);
        classes.put(NAVIGATION_OWNER, routedNavigationClass(classes.get(NAVIGATION_OWNER), false));
        classes.put(
                OWNER,
                new ImmutableClassDef(
                        selected.getType(),
                        selected.getAccessFlags(),
                        selected.getSuperclass(),
                        selected.getInterfaces(),
                        selected.getSourceFile(),
                        selected.getAnnotations(),
                        selected.getStaticFields(),
                        selected.getInstanceFields(),
                        direct,
                        virtual));
        byte[] output =
                FrameworkDexMaterializer.serialize(
                        new ImmutableDexFile(Opcodes.forApi(30), classes.values()));
        verifyRestorable(dex, output, classes);
        require(StepConstants.admits(constants, FilesSupport.hash(original)));

        return output;
    }

    static void verifyRestorable(byte[] dex, byte[] output, Map<String, ClassDef> classes)
            throws Exception {
        var read = new TreeMap<String, ClassDef>();

        for (var c : new DexBackedDexFile(Opcodes.forApi(30), output).getClasses()) {
            require(read.put(c.getType(), c) == null);
        }

        require(read.keySet().equals(classes.keySet()));

        for (var entry : classes.entrySet()) {
            require(
                    FrameworkDexMaterializer.semantic(entry.getValue())
                            .equals(FrameworkDexMaterializer.semantic(read.get(entry.getKey()))));
        }

        var originalClasses = new TreeMap<String, ClassDef>();

        for (var c : new DexBackedDexFile(Opcodes.forApi(30), dex).getClasses()) {
            originalClasses.put(c.getType(), c);
        }

        ClassDef changed = read.get(OWNER);
        var restoredDirect = new ArrayList<Method>();
        var restoredVirtual = new ArrayList<Method>();

        for (var m : changed.getDirectMethods()) {
            restoredDirect.add(target(m) ? routed(m, true) : m);
        }

        for (var m : changed.getVirtualMethods()) {
            restoredVirtual.add(target(m) ? routed(m, true) : m);
        }

        read.put(
                OWNER,
                new ImmutableClassDef(
                        changed.getType(),
                        changed.getAccessFlags(),
                        changed.getSuperclass(),
                        changed.getInterfaces(),
                        changed.getSourceFile(),
                        changed.getAnnotations(),
                        changed.getStaticFields(),
                        changed.getInstanceFields(),
                        restoredDirect,
                        restoredVirtual));
        read.put(NAVIGATION_OWNER, routedNavigationClass(read.get(NAVIGATION_OWNER), true));

        for (var e : originalClasses.entrySet()) {
            require(
                    FrameworkDexMaterializer.semantic(e.getValue())
                            .equals(FrameworkDexMaterializer.semantic(read.get(e.getKey()))));
        }
    }
}
