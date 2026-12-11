package com.voyemu.prepare;

import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.builder.MutableMethodImplementation;
import org.jf.dexlib2.builder.instruction.BuilderInstruction10x;
import org.jf.dexlib2.builder.instruction.BuilderInstruction11x;
import org.jf.dexlib2.builder.instruction.BuilderInstruction32x;
import org.jf.dexlib2.builder.instruction.BuilderInstruction35c;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.iface.instruction.FiveRegisterInstruction;
import org.jf.dexlib2.iface.instruction.Instruction;
import org.jf.dexlib2.iface.instruction.NarrowLiteralInstruction;
import org.jf.dexlib2.iface.instruction.OneRegisterInstruction;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;
import org.jf.dexlib2.iface.instruction.TwoRegisterInstruction;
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
final class PassionStatusBarGuard {
    static final String NAME = "passion-api30-statusbar";
    static final String PIN = "e66e289a7d5f7bd807a1310b91b83758a2eb8b1400dd882d59ebc57bab49c897";
    static final String OWNER = "Lcom/android/systemui/statusbar/phone/StatusBarWindowController;",
            ROUTER = "Lcom/voyemu/output/PassionStatusBarWindow;";
    static final Set<String> METHODS = Set.of("attach", "apply");
    private static final String THEME_DIMENSION = "Lcom/voyemu/output/PassionThemeDimension;";
    private static final List<String> THEME_PARAMETERS = List.of("Landroid/content/Context;", "I");

    private record Corner(
            String owner,
            String method,
            int address,
            int context,
            int attribute,
            int resources,
            int destination) {}

    private static final List<Corner> CORNERS =
            List.of(
                    new Corner(
                            "Lcom/android/systemui/media/MediaCarouselScrollHandler;",
                            "onSettingsButtonUpdated(Landroid/view/View;)V",
                            0x1b,
                            0,
                            1,
                            4,
                            4),
                    new Corner(
                            "Lcom/android/systemui/media/MediaControlPanel;",
                            "loadDimens()V",
                            0x0b,
                            1,
                            2,
                            0,
                            0),
                    new Corner(
                            "Lcom/android/systemui/statusbar/notification/row/ExpandableOutlineView;",
                            "initDimens()V",
                            0x23,
                            1,
                            2,
                            0,
                            0),
                    new Corner(
                            "Lcom/android/systemui/statusbar/notification/stack/NotificationStackScrollLayout;",
                            "initView(Landroid/content/Context;)V",
                            0x97,
                            3,
                            1,
                            0,
                            3),
                    new Corner(
                            "Lcom/android/systemui/statusbar/notification/stack/NotificationStackScrollLayout;",
                            "onOverlayChanged()V",
                            0x0b,
                            1,
                            2,
                            0,
                            0));

    private static void require(boolean b) {
        Failure.require(
                b,
                "PASSION_STATUSBAR_CONTRACT",
                "Exact Passion AOSP status-bar window contract required",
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

    static void validate(String profile, int api, Path original, byte[] dex) throws Exception {
        require(api == 30 && original != null && FilesSupport.hash(original).equals(PIN));
        require(dex != null);

        for (var m : methods(dex)) {
            require(
                    m.getAccessFlags() == (m.getName().equals("attach") ? 1 : 2)
                            && m.getImplementation() != null
                            && m.getImplementation().getRegisterCount()
                                    == (m.getName().equals("attach") ? 8 : 3)
                            && m.getImplementation().getTryBlocks().isEmpty());
        }
    }

    static Method routed(Method m, boolean inverse) {
        var body = new MutableMethodImplementation(m.getImplementation());
        int address = 0, replaced = 0;

        for (int i = 0; i < body.getInstructions().size(); i++) {
            var instruction = body.getInstructions().get(i);

            if (address == (m.getName().equals("attach") ? 0x43 : 0x18)) {
                boolean add = m.getName().equals("attach");
                var old = requireWindowCall(instruction, add, inverse);
                body.replaceInstruction(i, windowCall(old, add, inverse));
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

    private static void requireCornerCall(
            Instruction instruction, Opcode opcode, String target, int receiver, int argument) {
        require(
                instruction.getOpcode() == opcode
                        && instruction instanceof FiveRegisterInstruction call
                        && call.getRegisterCount() == 2
                        && call.getRegisterC() == receiver
                        && call.getRegisterD() == argument
                        && instruction instanceof ReferenceInstruction ref
                        && ref.getReference().toString().equals(target));
    }

    private static void requireResult(Instruction instruction, int destination) {
        require(
                instruction.getOpcode() == Opcode.MOVE_RESULT
                        && instruction instanceof OneRegisterInstruction result
                        && result.getRegisterA() == destination);
    }

    private static Method routeCorner(Method method, Corner corner, boolean inverse) {
        require(
                method.getImplementation() != null
                        && method.getImplementation().getTryBlocks().isEmpty());
        var body = new MutableMethodImplementation(method.getImplementation());
        var instructions = body.getInstructions();
        int address = 0, themeRead = 0;

        while (themeRead < instructions.size() && address < corner.address()) {
            address += instructions.get(themeRead++).getCodeUnits();
        }

        require(
                themeRead >= 1
                        && themeRead + 3 < instructions.size()
                        && address == corner.address());
        var attribute = instructions.get(themeRead - 1);
        require(
                attribute.getOpcode() == Opcode.CONST
                        && attribute instanceof NarrowLiteralInstruction value
                        && value.getNarrowLiteral() == 0x01010571
                        && attribute instanceof OneRegisterInstruction register
                        && register.getRegisterA() == corner.attribute());

        String oldClass = "Lcom/android/settingslib/Utils;";
        String oldMethod = "getThemeAttr";
        String type = "(Landroid/content/Context;I)I";
        requireCornerCall(
                instructions.get(themeRead),
                Opcode.INVOKE_STATIC,
                inverse ? THEME_DIMENSION + "->pixels" + type : oldClass + "->" + oldMethod + type,
                corner.context(),
                corner.attribute());
        requireResult(instructions.get(themeRead + 1), corner.context());
        body.replaceInstruction(
                themeRead,
                new BuilderInstruction35c(
                        Opcode.INVOKE_STATIC,
                        2,
                        corner.context(),
                        corner.attribute(),
                        0,
                        0,
                        0,
                        new ImmutableMethodReference(
                                inverse ? oldClass : THEME_DIMENSION,
                                inverse ? oldMethod : "pixels",
                                THEME_PARAMETERS,
                                "I")));

        // Keep both instruction boundaries so branches and debug positions are unchanged.
        int lookup = themeRead + 2;
        String resources = "Landroid/content/res/Resources;";

        if (inverse) {
            var move = instructions.get(lookup);
            require(
                    move.getOpcode() == Opcode.MOVE_16
                            && move instanceof TwoRegisterInstruction r
                            && r.getRegisterA() == corner.destination()
                            && r.getRegisterB() == corner.context()
                            && instructions.get(lookup + 1).getOpcode() == Opcode.NOP);
            body.replaceInstruction(
                    lookup,
                    new BuilderInstruction35c(
                            Opcode.INVOKE_VIRTUAL,
                            2,
                            corner.resources(),
                            corner.context(),
                            0,
                            0,
                            0,
                            new ImmutableMethodReference(
                                    resources, "getDimensionPixelSize", List.of("I"), "I")));
            body.replaceInstruction(
                    lookup + 1,
                    new BuilderInstruction11x(Opcode.MOVE_RESULT, corner.destination()));
        } else {
            requireCornerCall(
                    instructions.get(lookup),
                    Opcode.INVOKE_VIRTUAL,
                    resources + "->getDimensionPixelSize(I)I",
                    corner.resources(),
                    corner.context());
            requireResult(instructions.get(lookup + 1), corner.destination());
            body.replaceInstruction(
                    lookup,
                    new BuilderInstruction32x(
                            Opcode.MOVE_16, corner.destination(), corner.context()));
            body.replaceInstruction(lookup + 1, new BuilderInstruction10x(Opcode.NOP));
        }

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

    private static List<Method> cornerMethods(
            Iterable<? extends Method> untouched, Corner corner, boolean inverse, int[] count) {
        var methods = new ArrayList<Method>();
        String target = corner.owner() + "->" + corner.method();

        for (var method : untouched) {
            if (method.toString().equals(target)) {
                methods.add(routeCorner(method, corner, inverse));
                count[0]++;
            } else {
                methods.add(method);
            }
        }

        return methods;
    }

    private static void routeCorners(Map<String, ClassDef> classes, boolean inverse) {
        for (Corner corner : CORNERS) {
            ClassDef before = classes.get(corner.owner());
            require(before != null);
            int[] count = {0};
            var direct = cornerMethods(before.getDirectMethods(), corner, inverse, count);
            var virtual = cornerMethods(before.getVirtualMethods(), corner, inverse, count);
            require(count[0] == 1);
            classes.put(
                    corner.owner(),
                    new ImmutableClassDef(
                            before.getType(),
                            before.getAccessFlags(),
                            before.getSuperclass(),
                            before.getInterfaces(),
                            before.getSourceFile(),
                            before.getAnnotations(),
                            before.getStaticFields(),
                            before.getInstanceFields(),
                            direct,
                            virtual));
        }
    }

    private static FiveRegisterInstruction requireWindowCall(
            Instruction instruction, boolean add, boolean inverse) {
        require(
                instruction.getOpcode()
                                == (inverse ? Opcode.INVOKE_STATIC : Opcode.INVOKE_INTERFACE)
                        && instruction instanceof FiveRegisterInstruction
                        && instruction instanceof ReferenceInstruction);
        var old = (FiveRegisterInstruction) instruction;
        var reference = ((ReferenceInstruction) instruction).getReference().toString();
        require(
                reference.equals(
                                (inverse ? ROUTER : "Landroid/view/WindowManager;")
                                        + "->"
                                        + (add ? "addView" : "updateViewLayout")
                                        + (inverse
                                                ? "(Landroid/view/WindowManager;Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V"
                                                : "(Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V"))
                        && old.getRegisterCount() == 3
                        && old.getRegisterC() == (add ? 1 : 2)
                        && old.getRegisterD() == (add ? 2 : 0)
                        && old.getRegisterE() == (add ? 0 : 1));

        return old;
    }

    private static BuilderInstruction35c windowCall(
            FiveRegisterInstruction old, boolean add, boolean inverse) {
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

    static byte[] apply(String profile, int api, Path original, byte[] dex) throws Exception {
        validate(profile, api, original, dex);
        var classes = new TreeMap<String, ClassDef>();

        for (var c : new DexBackedDexFile(Opcodes.forApi(30), dex).getClasses()) {
            require(classes.put(c.getType(), c) == null);
        }

        classes.put(OWNER, routedOwner(classes.get(OWNER)));
        routeCorners(classes, false);
        byte[] output =
                FrameworkDexMaterializer.serialize(
                        new ImmutableDexFile(Opcodes.forApi(30), classes.values()));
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

        read.put(OWNER, restoredOwner(read.get(OWNER)));
        routeCorners(read, true);

        for (var e : originalClasses.entrySet()) {
            require(
                    FrameworkDexMaterializer.semantic(e.getValue())
                            .equals(FrameworkDexMaterializer.semantic(read.get(e.getKey()))));
        }

        require(FilesSupport.hash(original).equals(PIN));

        return output;
    }

    private static ClassDef routedOwner(ClassDef selected) {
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

        return new ImmutableClassDef(
                selected.getType(),
                selected.getAccessFlags(),
                selected.getSuperclass(),
                selected.getInterfaces(),
                selected.getSourceFile(),
                selected.getAnnotations(),
                selected.getStaticFields(),
                selected.getInstanceFields(),
                direct,
                virtual);
    }

    private static ClassDef restoredOwner(ClassDef changed) {
        var restoredDirect = new ArrayList<Method>();
        var restoredVirtual = new ArrayList<Method>();

        for (var m : changed.getDirectMethods()) {
            restoredDirect.add(target(m) ? routed(m, true) : m);
        }

        for (var m : changed.getVirtualMethods()) {
            restoredVirtual.add(target(m) ? routed(m, true) : m);
        }

        return new ImmutableClassDef(
                changed.getType(),
                changed.getAccessFlags(),
                changed.getSuperclass(),
                changed.getInterfaces(),
                changed.getSourceFile(),
                changed.getAnnotations(),
                changed.getStaticFields(),
                changed.getInstanceFields(),
                restoredDirect,
                restoredVirtual);
    }
}
