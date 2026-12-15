package com.voyemu.prepare;

import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.iface.instruction.Instruction;
import org.jf.dexlib2.iface.instruction.formats.Instruction11n;
import org.jf.dexlib2.iface.instruction.formats.Instruction21t;
import org.jf.dexlib2.iface.instruction.formats.Instruction35c;
import org.jf.dexlib2.iface.reference.MethodReference;
import org.jf.dexlib2.immutable.ImmutableClassDef;
import org.jf.dexlib2.immutable.ImmutableDexFile;
import org.jf.dexlib2.immutable.ImmutableMethodImplementation;
import org.jf.dexlib2.immutable.instruction.ImmutableInstruction20t;
import org.jf.dexlib2.immutable.instruction.ImmutableInstruction21t;
import org.jf.dexlib2.immutable.instruction.ImmutableInstruction35c;
import org.jf.dexlib2.immutable.reference.ImmutableMethodReference;

import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/** Only the two navigation requests need a resumed component instead of OEM AppUtils. */
final class NavigationOwnerGuard {
    static final String NAME = "api30-navigation-owner";
    static final String HELPER_ROOT = NAME + "/src";
    static final String HELPER_PATH = HELPER_ROOT + "/com/voyemu/output/NavigationOwner.java";
    private static final String MODEL = "Lcom/qinggan/app/launcher/LauncherModel;";
    private static final String BAR = "Lcom/qinggan/mainlauncher/navigation/NavigationBar";
    private static final String HELPER = "Lcom/voyemu/output/NavigationOwner;";
    private static final String WM = "Landroid/view/WindowManager;";
    private static final String VIEW = "Landroid/view/View;";
    private static final String QUERY =
            "Lcom/qinggan/launcher/base/utils/AppUtils;->getTopAppInfo(Landroid/content/Context;II)Ljava/lang/String;";
    private static final List<String> HANDLERS =
            List.of("handleUpdateMainNavigationBar", "handleUpdateSecondNavigationBar");

    private NavigationOwnerGuard() {}

    private static void require(boolean valid) {
        Failure.require(valid, "PATCH_SOURCE", "Exact Launcher navigation handlers required", 3);
    }

    private static ClassDef model(byte[] dex) {
        require(dex != null);

        for (var type : new DexBackedDexFile(Opcodes.forApi(30), dex).getClasses()) {
            if (type.getType().equals(MODEL)) {
                return type;
            }
        }

        throw new Failure("PATCH_SOURCE", "Missing LauncherModel", 3);
    }

    private static Map<String, Method> handlers(ClassDef type) {
        var methods = new TreeMap<String, Method>();

        for (Method method : type.getDirectMethods()) {
            String name = method.getName();

            if (HANDLERS.contains(name)) {
                require(
                        method.toString()
                                        .equals(
                                                MODEL
                                                        + "->"
                                                        + name
                                                        + "(Ljava/lang/String;Ljava/lang/String;Z)V")
                                && method.getImplementation() != null
                                && methods.put(name, method) == null);
            }
        }

        require(methods.size() == HANDLERS.size());

        return methods;
    }

    private static Instruction query(Instruction instruction, List<Instruction> code, int slot) {
        require(
                code.get(code.size() - 2) instanceof Instruction11n id
                        && id.getRegisterA() == 1
                        && id.getNarrowLiteral() == slot);
        require(
                code.getLast() instanceof Instruction11n format
                        && format.getRegisterA() == 2
                        && format.getNarrowLiteral() == 4);
        require(
                instruction instanceof Instruction35c call
                        && call.getOpcode() == Opcode.INVOKE_STATIC
                        && call.getReference().toString().equals(QUERY)
                        && call.getRegisterCount() == 3
                        && call.getRegisterC() == 0
                        && call.getRegisterD() == 1
                        && call.getRegisterE() == 2);

        return new ImmutableInstruction35c(
                Opcode.INVOKE_STATIC,
                5,
                0,
                5 + slot,
                6 + slot,
                7 + slot,
                8 + slot,
                new ImmutableMethodReference(
                        HELPER,
                        slot == 0 ? "main" : "second",
                        List.of(
                                "Landroid/content/Context;",
                                "Ljava/lang/Object;",
                                "Ljava/lang/String;",
                                "Ljava/lang/String;",
                                "Z"),
                        "Ljava/lang/String;"));
    }

    // Both pinned APKs use the same code-unit offsets. Replace equal-width instructions only:
    // the OEM ownership checks and pending move logic keep their labels.
    private static Method patch(Method method, int slot) {
        var body = method.getImplementation();
        var code = new ArrayList<Instruction>();
        int offset = 0;
        int changed = 0;
        int emptyClass = slot == 0 ? 177 : 197;
        int done = slot == 0 ? 228 : 268;
        int retryDone = slot == 0 ? 154 : 174;

        require(body.getRegisterCount() == 9 + slot);

        for (Instruction instruction : body.getInstructions()) {
            if (offset == 42) {
                instruction = query(instruction, code, slot);
                changed++;
            } else if (offset == 75) {
                // The first pass enqueues and returns null. Skip recursion and its unchecked
                // fallback.
                require(instruction.getOpcode() == Opcode.IGET);
                instruction = new ImmutableInstruction20t(Opcode.GOTO_16, retryDone - offset);
                changed++;
            } else if (offset == emptyClass) {
                // A package alone cannot distinguish the two Launcher activities.
                require(
                        instruction instanceof Instruction21t branch
                                && branch.getOpcode() == Opcode.IF_NEZ
                                && branch.getRegisterA() == 1 + slot
                                && branch.getCodeOffset() == 8);
                instruction = new ImmutableInstruction21t(Opcode.IF_NEZ, 1 + slot, done - offset);
                changed++;
            } else if (offset == retryDone || offset == done) {
                require(instruction.getOpcode() == Opcode.RETURN_VOID);
            }

            code.add(instruction);
            offset += instruction.getCodeUnits();
        }

        require(changed == 3 && offset == done + 1);

        return LauncherCanbusGuard.replace(
                method,
                new ImmutableMethodImplementation(
                        body.getRegisterCount(), code, body.getTryBlocks(), body.getDebugItems()));
    }

    // Class, method and code-unit offset identify the seven writes and the three null-parent
    // exits on dismissal. Show's parent checks must still allow the animator to re-add a view.
    private static final Map<String, String> WINDOWS =
            Map.of(
                    ";animateShow:28",
                    "addView",
                    "$4;onAnimationEnd:73",
                    "addView",
                    ";show:52",
                    "updateViewLayout",
                    "$3;onAnimationUpdate:70",
                    "updateViewLayout",
                    "$7;onAnimationUpdate:70",
                    "updateViewLayout",
                    ";animateDismiss:30",
                    "removeView",
                    "$8;onAnimationEnd:58",
                    "removeView",
                    ";dismiss:24",
                    "getParent",
                    ";animateDismiss:20",
                    "getParent",
                    "$8;onAnimationEnd:40",
                    "getParent");

    private static Instruction route(Instruction35c call, MethodReference method) {
        boolean parent = method.getName().equals("getParent");

        require(call.getOpcode() == (parent ? Opcode.INVOKE_VIRTUAL : Opcode.INVOKE_INTERFACE));
        require(call.getRegisterCount() == method.getParameterTypes().size() + 1);
        var parameters = new ArrayList<CharSequence>();
        parameters.add(parent ? VIEW : WM);
        parameters.addAll(method.getParameterTypes());

        return new ImmutableInstruction35c(
                Opcode.INVOKE_STATIC,
                call.getRegisterCount(),
                call.getRegisterC(),
                call.getRegisterD(),
                call.getRegisterE(),
                call.getRegisterF(),
                call.getRegisterG(),
                new ImmutableMethodReference(
                        HELPER,
                        parent ? "dismissParent" : method.getName(),
                        parameters,
                        method.getReturnType()));
    }

    private static Map<String, ClassDef> bars(byte[] dex) {
        var bars = new TreeMap<String, ClassDef>();

        for (var type : new DexBackedDexFile(Opcodes.forApi(30), dex).getClasses()) {
            if (type.getType().startsWith(BAR)) {
                bars.put(type.getType(), type);
            }
        }

        return bars;
    }

    private static void windows(byte[] original, byte[] source, Map<String, Method> changes)
            throws Exception {
        var before = bars(original);
        var sites = new TreeMap<>(WINDOWS);

        for (var type : bars(source).values()) {
            String owner = type.getType();
            require(
                    before.containsKey(owner)
                            && FrameworkDexMaterializer.semantic(before.get(owner))
                                    .equals(FrameworkDexMaterializer.semantic(type)));

            for (Method method : type.getMethods()) {
                var body = method.getImplementation();

                if (body == null) {
                    continue;
                }

                var code = new ArrayList<Instruction>();
                int offset = 0;
                boolean changed = false;

                for (Instruction i : body.getInstructions()) {
                    String key = owner.substring(BAR.length()) + method.getName() + ":" + offset;
                    String expected = sites.remove(key);

                    if (expected != null) {
                        require(i instanceof Instruction35c);
                        var call = (Instruction35c) i;
                        var ref = (MethodReference) call.getReference();
                        require(
                                expected.equals(ref.getName())
                                        && (expected.equals("getParent")
                                                ? ref.getDefiningClass()
                                                        .equals(
                                                                "Lcom/qinggan/mainlauncher/navigation/NavigationView;")
                                                : ref.getDefiningClass().equals(WM)));
                        i = route(call, ref);
                        changed = true;
                    }

                    code.add(i);
                    offset += i.getCodeUnits();
                }

                if (changed) {
                    changes.put(
                            method.toString(),
                            LauncherCanbusGuard.replace(
                                    method,
                                    new ImmutableMethodImplementation(
                                            body.getRegisterCount(),
                                            code,
                                            body.getTryBlocks(),
                                            body.getDebugItems())));
                }
            }
        }

        require(sites.isEmpty());
    }

    static Map<String, Method> validate(Path apk, byte[] source) throws Exception {
        // Recipes already enforces the profile's exact Launcher APK pin. No preceding step
        // in the recipe is allowed to redirect a branch inside either handler.
        byte[] pinned = LauncherCanbusGuard.original(apk);
        var original = handlers(model(pinned));
        var current = handlers(model(source));

        for (String name : HANDLERS) {
            Method method = current.get(name);
            require(
                    FrameworkDexMaterializer.semantic(method)
                            .equals(FrameworkDexMaterializer.semantic(original.get(name))));
            current.remove(name);
            current.put(method.toString(), patch(method, HANDLERS.indexOf(name)));
        }

        windows(pinned, source, current);

        return current;
    }

    static byte[] apply(Path apk, byte[] source) throws Exception {
        var changes = validate(apk, source);
        var classes = new TreeMap<String, ClassDef>();

        for (ClassDef type : new DexBackedDexFile(Opcodes.forApi(30), source).getClasses()) {
            if (type.getType().equals(MODEL) || type.getType().startsWith(BAR)) {
                var methods = new ArrayList<Method>();

                for (Method method : type.getMethods()) {
                    methods.add(changes.getOrDefault(method.toString(), method));
                }

                type =
                        new ImmutableClassDef(
                                type.getType(),
                                type.getAccessFlags(),
                                type.getSuperclass(),
                                type.getInterfaces(),
                                type.getSourceFile(),
                                type.getAnnotations(),
                                type.getFields(),
                                methods);
            }

            require(classes.put(type.getType(), type) == null);
        }

        byte[] result =
                FrameworkDexMaterializer.serialize(
                        new ImmutableDexFile(Opcodes.forApi(30), classes.values()));
        var reread = new DexBackedDexFile(Opcodes.forApi(30), result).getClasses();
        require(reread.size() == classes.size());

        for (var type : reread) {
            require(
                    FrameworkDexMaterializer.semantic(type)
                            .equals(
                                    FrameworkDexMaterializer.semantic(
                                            classes.get(type.getType()))));
        }

        return result;
    }
}
