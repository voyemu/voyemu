package com.voyemu.prepare;

import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.iface.instruction.FiveRegisterInstruction;
import org.jf.dexlib2.iface.instruction.Instruction;
import org.jf.dexlib2.iface.instruction.OneRegisterInstruction;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;
import org.jf.dexlib2.iface.instruction.TwoRegisterInstruction;

import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.zip.ZipFile;

public final class PassionStatusBarGuardTest {
    static final Map<String, Set<String>> CORNER_LOOKUPS =
            Map.of(
                    "Lcom/android/systemui/media/MediaCarouselScrollHandler;",
                            Set.of("onSettingsButtonUpdated"),
                    "Lcom/android/systemui/media/MediaControlPanel;", Set.of("loadDimens"),
                    "Lcom/android/systemui/statusbar/notification/row/ExpandableOutlineView;",
                            Set.of("initDimens"),
                    "Lcom/android/systemui/statusbar/notification/stack/NotificationStackScrollLayout;",
                            Set.of("initView", "onOverlayChanged"));
    static final String DIMENSION =
            "Lcom/voyemu/output/PassionThemeDimension;->pixels(Landroid/content/Context;I)I";

    static void check(boolean b, String s) {
        if (!b) {
            throw new AssertionError(s);
        }
    }

    static Map<String, ClassDef> classes(byte[] d) {
        var out = new TreeMap<String, ClassDef>();

        for (var c : new DexBackedDexFile(Opcodes.forApi(30), d).getClasses()) {
            check(out.put(c.getType(), c) == null, "No duplicate classes");
        }

        return out;
    }

    static void verify(byte[] source, byte[] output) throws Exception {
        var before = classes(source);
        var after = classes(output);

        check(before.keySet().equals(after.keySet()), "Same class inventory");
        int replacements = 0;

        for (var entry : before.entrySet()) {
            var current = after.get(entry.getKey());

            if (CORNER_LOOKUPS.containsKey(entry.getKey())) {
                verifyCornerLookups(entry.getValue(), current, CORNER_LOOKUPS.get(entry.getKey()));
                continue;
            }

            if (!entry.getKey().equals(PassionStatusBarGuard.OWNER)) {
                check(
                        FrameworkDexMaterializer.semantic(entry.getValue())
                                .equals(FrameworkDexMaterializer.semantic(current)),
                        "Every unrelated class retained");
                continue;
            }

            var methods = new HashMap<String, Method>();

            for (var m : current.getMethods()) {
                methods.put(m.toString(), m);
            }

            for (var m : entry.getValue().getMethods()) {
                var n = methods.remove(m.toString());
                check(n != null, "Same methods");

                if (!PassionStatusBarGuard.target(m)) {
                    check(
                            FrameworkDexMaterializer.semantic(m)
                                    .equals(FrameworkDexMaterializer.semantic(n)),
                            "Other stock controller methods retained");
                    continue;
                }

                var a = new ArrayList<Instruction>();
                var b = new ArrayList<Instruction>();
                m.getImplementation().getInstructions().forEach(a::add);
                n.getImplementation().getInstructions().forEach(b::add);
                check(a.size() == b.size(), "No added instructions");
                int address = 0;

                for (int i = 0; i < a.size(); i++) {
                    var x = a.get(i);
                    var y = b.get(i);
                    check(x.getCodeUnits() == y.getCodeUnits(), "Stable branch offsets");

                    if (address == (m.getName().equals("attach") ? 0x43 : 0x18)) {
                        check(
                                x.getOpcode() == Opcode.INVOKE_INTERFACE
                                        && y.getOpcode() == Opcode.INVOKE_STATIC,
                                "Only lifecycle invocation redirected");
                        var xr = (FiveRegisterInstruction) x;
                        var yr = (FiveRegisterInstruction) y;
                        check(
                                xr.getRegisterCount() == yr.getRegisterCount()
                                        && xr.getRegisterC() == yr.getRegisterC()
                                        && xr.getRegisterD() == yr.getRegisterD()
                                        && xr.getRegisterE() == yr.getRegisterE(),
                                "Preserved manager/view/params");
                        check(
                                ((ReferenceInstruction) y)
                                        .getReference()
                                        .toString()
                                        .equals(
                                                PassionStatusBarGuard.ROUTER
                                                        + "->"
                                                        + (m.getName().equals("attach")
                                                                ? "addView"
                                                                : "updateViewLayout")
                                                        + "(Landroid/view/WindowManager;Landroid/view/View;Landroid/view/ViewGroup$LayoutParams;)V"),
                                "Exact own helper");
                        replacements++;
                    } else {
                        check(
                                FrameworkDexMaterializer.semantic(x)
                                        .equals(FrameworkDexMaterializer.semantic(y)),
                                "Every other instruction retained");
                    }

                    address += x.getCodeUnits();
                }
            }

            check(methods.isEmpty(), "No extra methods");
        }

        check(replacements == 2, "Two guarded lifecycle calls");
    }

    static void verifyCornerLookups(ClassDef source, ClassDef output, Set<String> lookups)
            throws Exception {
        var untouched = new HashMap<String, Method>();

        source.getMethods().forEach(m -> untouched.put(m.toString(), m));
        var checked = new java.util.HashSet<String>();

        for (var method : output.getMethods()) {
            var before = untouched.remove(method.toString());
            check(before != null, "Same media methods");

            if (!lookups.contains(method.getName())) {
                check(
                        FrameworkDexMaterializer.semantic(before)
                                .equals(FrameworkDexMaterializer.semantic(method)),
                        "Unrelated media methods retained");
                continue;
            }

            verifyCornerInstructions(before, method);
            checked.add(method.getName());
        }

        check(untouched.isEmpty(), "Same media methods");
        check(checked.equals(lookups), "Every known corner lookup checked");
    }

    private static void verifyCornerInstructions(Method before, Method after) throws Exception {
        List<Instruction> original = new ArrayList<>();
        List<Instruction> patched = new ArrayList<>();

        before.getImplementation().getInstructions().forEach(original::add);
        after.getImplementation().getInstructions().forEach(patched::add);
        check(original.size() == patched.size(), after + " keeps its instruction boundaries");
        int call = -1;

        for (int i = 0; i < patched.size(); i++) {
            if (reference(patched.get(i)).equals(DIMENSION)) {
                check(call == -1, after + " redirects only one corner lookup");
                call = i;
            }
        }

        check(
                call >= 0 && call + 3 < original.size(),
                after + " must read a typed corner dimension");
        verifyDimensionResult(original, patched, call);

        for (int i = 0; i < original.size(); i++) {
            check(
                    original.get(i).getCodeUnits() == patched.get(i).getCodeUnits(),
                    after + " keeps its branch and instruction offsets");

            if (i != call && i != call + 2 && i != call + 3) {
                check(
                        FrameworkDexMaterializer.semantic(original.get(i))
                                .equals(FrameworkDexMaterializer.semantic(patched.get(i))),
                        after + " retains instruction " + i);
            }
        }
    }

    private static String reference(Instruction instruction) {
        return instruction instanceof ReferenceInstruction ref ? ref.getReference().toString() : "";
    }

    private static void verifyDimensionResult(
            List<Instruction> original, List<Instruction> patched, int call) {
        check(
                reference(original.get(call))
                        .equals(
                                "Lcom/android/settingslib/Utils;->getThemeAttr(Landroid/content/Context;I)I"),
                "Redirects the original theme attribute call");
        var oldArgs = (FiveRegisterInstruction) original.get(call);
        var newArgs = (FiveRegisterInstruction) patched.get(call);
        check(
                newArgs.getOpcode() == Opcode.INVOKE_STATIC
                        && newArgs.getRegisterCount() == 2
                        && newArgs.getRegisterC() == oldArgs.getRegisterC()
                        && newArgs.getRegisterD() == oldArgs.getRegisterD(),
                "Preserves Context and attribute arguments");
        check(
                reference(original.get(call + 2))
                        .equals("Landroid/content/res/Resources;->getDimensionPixelSize(I)I"),
                "Replaces the resource lookup for that theme value");
        int contextResult = ((OneRegisterInstruction) original.get(call + 1)).getRegisterA();
        int destination = ((OneRegisterInstruction) original.get(call + 3)).getRegisterA();
        check(
                patched.get(call + 2) instanceof TwoRegisterInstruction move
                        && move.getOpcode() == Opcode.MOVE_16
                        && move.getRegisterA() == destination
                        && move.getRegisterB() == contextResult,
                "Moves the integer pixel value into the original destination register");
        check(patched.get(call + 3).getOpcode() == Opcode.NOP, "Preserves the next code offset");
    }

    interface Checked {
        void run() throws Exception;
    }

    static void reject(Checked c) throws Exception {
        try {
            c.run();
            throw new AssertionError("Invalid boundary accepted");
        } catch (Failure e) {
            check(e.code.equals("PASSION_STATUSBAR_CONTRACT"), "Exact contract failure");
        }
    }

    public static void main(String[] a) throws Exception {
        Path original = Path.of(a[0]);
        byte[] d;

        try (var z = new ZipFile(original.toFile())) {
            d = z.getInputStream(z.getEntry("classes.dex")).readAllBytes();
        }

        if (a.length > 1 && a[1].equals("--original")) {
            verify(d, d);

            return;
        }

        boolean red = false;

        try {
            verify(d, d);
        } catch (AssertionError expected) {
            red = true;
        }

        check(red, "Original must fail desired lifecycle policy");
        byte[] output = PassionStatusBarGuard.apply(TestProfiles.SYNTHETIC, 30, original, d);
        verify(d, output);
        reject(() -> PassionStatusBarGuard.apply(TestProfiles.SYNTHETIC, 28, original, d));
        reject(() -> PassionStatusBarGuard.apply(TestProfiles.SYNTHETIC, 30, original, null));
        reject(() -> PassionStatusBarGuard.apply(TestProfiles.SYNTHETIC, 30, original, output));
        reject(() -> PassionStatusBarGuard.apply(TestProfiles.SYNTHETIC, 30, null, d));
        Path destination = Path.of(a[1]);
        Path wrong = destination.resolveSibling("wrong-original.apk");
        Files.writeString(wrong, "wrong original", StandardOpenOption.CREATE_NEW);

        try {
            reject(() -> PassionStatusBarGuard.apply(TestProfiles.SYNTHETIC, 30, wrong, d));
        } finally {
            Files.delete(wrong);
        }

        Files.write(destination, output);
        System.out.println(
                "Two stock lifecycle calls and five corner lookups redirected."
                        + " Unrelated instructions retained. Invalid inputs rejected.");
    }
}
