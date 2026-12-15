package com.voyemu.prepare;

import static com.voyemu.prepare.WidgetBtMusicGuardTest.check;

import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.iface.instruction.Instruction;
import org.jf.dexlib2.iface.instruction.OffsetInstruction;
import org.jf.dexlib2.iface.instruction.OneRegisterInstruction;
import org.jf.dexlib2.iface.instruction.formats.Instruction35c;
import org.jf.dexlib2.iface.reference.MethodReference;
import org.jf.dexlib2.immutable.instruction.ImmutableInstruction11n;

import java.net.URL;
import java.net.URLClassLoader;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

import javax.tools.ToolProvider;

/** Check the signed call sites independently, then execute the Launcher DEX on JVM doubles. */
final class SignedNavigationTest {
    private static final String MODEL = "Lcom/qinggan/app/launcher/LauncherModel;";
    private static final String BAR = "Lcom/qinggan/mainlauncher/navigation/NavigationBar";
    private static final String HELPER = "Lcom/voyemu/output/NavigationOwner;";

    private static Map<String, Method> methods(byte[] dex) {
        var result = new TreeMap<String, Method>();

        for (var type : WidgetBtMusicGuardTest.classes(dex).values()) {
            String name = type.getType();

            if (name.equals(MODEL) || name.startsWith(BAR)) {
                for (var m : type.getMethods()) {
                    if (name.startsWith(BAR)
                            || m.getName().matches("handleUpdate(Main|Second)NavigationBar")) {
                        result.put(m.toString(), m);
                    }
                }
            }
        }

        return result;
    }

    private static Map<Integer, Instruction> instructions(Method m) {
        var code = new TreeMap<Integer, Instruction>();
        int pc = 0;

        for (var i : m.getImplementation().getInstructions()) {
            code.put(pc, i);
            pc += i.getCodeUnits();
        }

        return code;
    }

    private static boolean handler(int slot, int pc, Instruction i) {
        int model = 5 + slot;

        if (pc == 42) {
            return i instanceof Instruction35c call
                    && call.getOpcode() == Opcode.INVOKE_STATIC
                    && call.getReference()
                            .toString()
                            .equals(
                                    HELPER
                                            + "->"
                                            + (slot == 0 ? "main" : "second")
                                            + "(Landroid/content/Context;Ljava/lang/Object;Ljava/lang/String;Ljava/lang/String;Z)Ljava/lang/String;")
                    && call.getRegisterCount() == 5
                    && call.getRegisterC() == 0
                    && call.getRegisterD() == model
                    && call.getRegisterE() == model + 1
                    && call.getRegisterF() == model + 2
                    && call.getRegisterG() == model + 3;
        }

        if (pc == 75) {
            return i.getOpcode() == Opcode.GOTO_16
                    && pc + ((OffsetInstruction) i).getCodeOffset() == 154 + 20 * slot;
        }

        return pc == 177 + 20 * slot
                && i.getOpcode() == Opcode.IF_NEZ
                && ((OneRegisterInstruction) i).getRegisterA() == 1 + slot
                && pc + ((OffsetInstruction) i).getCodeOffset() == 228 + 40 * slot;
    }

    private static boolean window(Instruction before, Instruction after) {
        if (!(before instanceof Instruction35c a)
                || !(after instanceof Instruction35c b)
                || b.getOpcode() != Opcode.INVOKE_STATIC
                || !(a.getReference() instanceof MethodReference ref)) {
            return false;
        }

        String target =
                ref.getDefiningClass().equals("Landroid/view/WindowManager;")
                        ? ref.getName()
                                + "(Landroid/view/WindowManager;"
                                + ref.toString().split("\\(", 2)[1]
                        : "dismissParent(Landroid/view/View;)Landroid/view/ViewParent;";

        return b.getReference().toString().equals(HELPER + "->" + target)
                && a.getRegisterCount() == b.getRegisterCount()
                && a.getRegisterC() == b.getRegisterC()
                && a.getRegisterD() == b.getRegisterD()
                && a.getRegisterE() == b.getRegisterE();
    }

    private static boolean valid(
            String name,
            Map<Integer, Instruction> before,
            Map<Integer, Instruction> after,
            List<Integer> sites)
            throws Exception {
        var restored = new TreeMap<>(after);

        if (!before.keySet().equals(restored.keySet())) {
            return false;
        }

        for (int pc : sites) {
            Instruction changed = restored.put(pc, before.get(pc));

            if (name.startsWith(MODEL)
                    ? !handler(name.contains("Main") ? 0 : 1, pc, changed)
                    : !window(before.get(pc), changed)) {
                return false;
            }
        }

        return FrameworkDexMaterializer.semantic(new ArrayList<>(before.values()))
                .equals(FrameworkDexMaterializer.semantic(new ArrayList<>(restored.values())));
    }

    private static List<Integer> sites(Method method, Map<Integer, Instruction> before) {
        if (method.getDefiningClass().equals(MODEL)) {
            return List.of(42, 75, method.getName().contains("Main") ? 177 : 197);
        }

        var sites = new ArrayList<Integer>();
        before.forEach((pc, i) -> {
            if (i instanceof Instruction35c call
                    && call.getReference() instanceof MethodReference ref
                    && (ref.getDefiningClass().equals("Landroid/view/WindowManager;")
                            || (ref.getName().equals("getParent")
                                    && (method.getName().equals("dismiss")
                                            || method.getName().equals("animateDismiss")
                                            || method.getDefiningClass().equals(BAR + "$8;"))))) {
                sites.add(pc);
            }
        });

        return sites;
    }

    static void verify(byte[] original, byte[] signed) throws Exception {
        var source = methods(original);
        var patched = methods(signed);

        check(source.keySet().equals(patched.keySet()), "changed navigation method set");
        int mutations = 0;

        for (var entry : source.entrySet()) {
            String name = entry.getKey();
            Method method = entry.getValue();
            Method target = patched.get(name);

            if (method.getImplementation() == null) {
                continue;
            }

            check(
                    method.getImplementation().getRegisterCount()
                            == target.getImplementation().getRegisterCount(),
                    "registers: " + name);
            var before = instructions(method);
            var after = instructions(target);
            var sites = sites(method, before);
            check(valid(name, before, after, sites), name);

            for (int pc : sites) {
                var saved = after.put(pc, before.get(pc));
                check(
                        !valid(name, before, after, sites),
                        "undetected omission: " + name + " @" + pc);
                after.put(pc, saved);
                mutations++;
            }

            if (name.startsWith(MODEL)) {
                after.put(40, new ImmutableInstruction11n(Opcode.CONST_4, 1, 2));
                check(!valid(name, before, after, sites), "rear redirect");
                mutations++;
            }
        }

        check(mutations == 18, "navigation edits: " + mutations);
        var additions =
                source.values().stream()
                        .filter(m ->
                                (m.getDefiningClass().equals(BAR + ";")
                                                && m.getName().equals("animateShow"))
                                        || (m.getDefiningClass().equals(BAR + "$4;")
                                                && m.getName().equals("onAnimationEnd")))
                        .toList();
        check(additions.size() == 2, "expected both OEM add paths");
        runChain(original, signed, additions);
        System.out.println(
                "Launcher navigation: 18 structural mutations rejected, two OEM add regressions"
                        + " reproduced");
    }

    // Both OEM runners set the working directory to the repository root. Isolate the Android
    // doubles from other APK checks, including the other firmware in this JVM.
    private static void runChain(byte[] stock, byte[] signed, List<Method> additions)
            throws Exception {
        Path routing = Path.of("src/prepare/test/java/display-routing");
        Path helper = Path.of("profiles/common-qinggan-11/patches/api30-navigation-owner/src");
        Path classes = Files.createTempDirectory("navigation-chain");
        var args =
                new ArrayList<>(
                        List.of(
                                "-proc:none",
                                "-d",
                                classes.toString(),
                                routing.resolve("NavigationChain.java").toString()));
        Path common = routing.resolve("fixtures/common");

        for (Path root : List.of(common, routing.resolve("fixtures/navigation"), helper)) {
            try (var files = Files.walk(root)) {
                files.filter(p ->
                                p.toString().endsWith(".java")
                                        && !p.equals(common.resolve("android/os/Handler.java")))
                        .forEach(p -> args.add(p.toString()));
            }
        }

        check(
                ToolProvider.getSystemJavaCompiler()
                                .run(null, null, null, args.toArray(String[]::new))
                        == 0,
                "compile navigation chain");
        URL[] urls = {classes.toUri().toURL()};

        try (var loader = new URLClassLoader(urls)) {
            loader.loadClass("com.voyemu.output.NavigationChain")
                    .getMethod("nullOwner", byte[].class, boolean.class)
                    .invoke(null, stock, true);
        }

        try (var loader = new URLClassLoader(urls)) {
            loader.loadClass("com.voyemu.output.NavigationChain")
                    .getMethod("nullOwner", byte[].class, boolean.class)
                    .invoke(null, signed, false);
        }

        try (var loader = new URLClassLoader(urls)) {
            loader.loadClass("com.voyemu.output.NavigationChain")
                    .getMethod("verify", byte[].class)
                    .invoke(null, (Object) signed);
        }

        for (Method original : additions) {
            try (var loader = new URLClassLoader(urls)) {
                loader.loadClass("com.voyemu.output.NavigationChain")
                        .getMethod("omittedAdd", byte[].class, Method.class)
                        .invoke(null, signed, original);
            }
        }
    }
}
