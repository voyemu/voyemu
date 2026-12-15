package com.voyemu.prepare;

import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.builder.MutableMethodImplementation;
import org.jf.dexlib2.builder.instruction.BuilderInstruction10x;
import org.jf.dexlib2.builder.instruction.BuilderInstruction21c;
import org.jf.dexlib2.builder.instruction.BuilderInstruction22t;
import org.jf.dexlib2.builder.instruction.BuilderInstruction35c;
import org.jf.dexlib2.dexbacked.DexBackedDexFile;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.iface.Method;
import org.jf.dexlib2.iface.instruction.Instruction;
import org.jf.dexlib2.iface.instruction.OneRegisterInstruction;
import org.jf.dexlib2.iface.instruction.ReferenceInstruction;
import org.jf.dexlib2.immutable.ImmutableClassDef;
import org.jf.dexlib2.immutable.ImmutableDexFile;
import org.jf.dexlib2.immutable.ImmutableMethod;
import org.jf.dexlib2.immutable.ImmutableMethodImplementation;
import org.jf.dexlib2.immutable.reference.ImmutableFieldReference;
import org.jf.dexlib2.immutable.reference.ImmutableMethodReference;

import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;

/**
 * The Launcher media widget plays its selected source instead of opening the stock Music page: one
 * tap on Bluetooth keeps the Launcher with the previous source. This guard adds the analog of the
 * original AudioPolicy-connected branch: only a BT_MUSIC selection calls the OEM openPage of the
 * same view, which already plays the source and jumps to its BT home, and returns before the
 * untouched original flow. Every other source and every other instruction stays exactly as is.
 */
final class WidgetBtMusicGuard {
    static final String NAME = "api30-widget-bt-music";

    private static final String OWNER = "Lcom/pateo/voyah/mediaCard/home/h97cV2/BigMediaView97cV2;",
            BEAN = "Lcom/pateo/voyah/mediaCard/home/inter/MediaBeanInter;",
            ENUM = "Lcom/qinggan/media/helper/MediaEnum;",
            CLICK = "onItemClick",
            PAGE = "openPage",
            GET_ENUM = BEAN + "->getMediaEnum()" + ENUM,
            BT_MUSIC = ENUM + "->BT_MUSIC:" + ENUM,
            OPEN_PAGE = OWNER + "->openPage(" + ENUM + ")V",
            CONTEXT =
                    "Lcom/qinggan/app/service/utils/ContextUtils;->context:Landroid/content/Context;";

    private WidgetBtMusicGuard() {}

    private static void need(boolean valid) {
        Failure.require(valid, "WIDGET_BT_MUSIC", "Exact Launcher media widget required", 3);
    }

    private static void need(boolean valid, String message) {
        Failure.require(valid, "WIDGET_BT_MUSIC", message, 3);
    }

    private static Map<String, ClassDef> classes(byte[] source) {
        var out = new TreeMap<String, ClassDef>();

        for (var type : new DexBackedDexFile(Opcodes.forApi(30), source).getClasses()) {
            need(out.put(type.getType(), type) == null);
        }

        return out;
    }

    private static Method unique(Map<String, ClassDef> source, String name, String parameter) {
        Method found = null;
        var owner = source.get(OWNER);

        need(owner != null);

        for (Method method : owner.getMethods()) {
            var types = new ArrayList<String>();

            for (CharSequence type : method.getParameterTypes()) {
                types.add(type.toString());
            }

            if (method.getName().equals(name)
                    && types.equals(List.of(parameter))
                    && method.getReturnType().equals("V")) {
                need(found == null);
                found = method;
            }
        }

        need(found != null && found.getImplementation() != null);

        return found;
    }

    /** The method, the index right after the pinned enum read and its two argument registers. */
    private record Anchor(Method method, int insert, int selected, int owner) {}

    private static Anchor anchor(Map<String, ClassDef> source) {
        var click = unique(source, CLICK, BEAN);

        need(unique(source, PAGE, ENUM).getAccessFlags() == 0x4, "protected widget page required");
        need((click.getAccessFlags() & 0x8) == 0);

        int registers = click.getImplementation().getRegisterCount();
        int selected = registers - 1;
        int owner = registers - 2;

        need(registers >= 4 && selected <= 15 && owner <= 15);

        int found = -1;
        int index = 0;
        var code = new ArrayList<Instruction>(32);

        for (Instruction instruction : click.getImplementation().getInstructions()) {
            code.add(instruction);
        }

        for (Instruction instruction : code) {
            if (instruction instanceof ReferenceInstruction reference) {
                String target = reference.getReference().toString();

                need(!target.equals(BT_MUSIC), "widget Bluetooth branch already present");
                need(!target.equals(OPEN_PAGE), "widget page jump already present");
            }

            if (instruction.getOpcode() == Opcode.INVOKE_INTERFACE
                    && ((ReferenceInstruction) instruction)
                            .getReference()
                            .toString()
                            .equals(GET_ENUM)) {
                var call = (org.jf.dexlib2.iface.instruction.formats.Instruction35c) instruction;

                need(
                        found < 0
                                && call.getRegisterCount() == 1
                                && call.getRegisterC() == selected
                                && index + 2 < code.size(),
                        "exact widget source read");
                found = index;

                var result = code.get(index + 1);
                var resume = code.get(index + 2);

                need(
                        result.getOpcode() == Opcode.MOVE_RESULT_OBJECT
                                && ((OneRegisterInstruction) result).getRegisterA() == selected
                                && resume.getOpcode() == Opcode.SGET_OBJECT
                                && ((OneRegisterInstruction) resume).getRegisterA() == 0
                                && ((ReferenceInstruction) resume)
                                        .getReference()
                                        .toString()
                                        .equals(CONTEXT),
                        "exact widget source read");
            }

            index++;
        }

        need(found >= 0, "widget source read missing");

        return new Anchor(click, found + 2, selected, owner);
    }

    static void validate(
            Map<String, Object> constants, int api, String abi, Path apk, byte[] source)
            throws Exception {
        need(
                api == 30
                        && abi.equals("arm64-v8a")
                        && StepConstants.admits(constants, FilesSupport.hash(apk))
                        && source != null);
        anchor(classes(source));
    }

    static byte[] apply(Map<String, Object> constants, int api, String abi, Path apk, byte[] source)
            throws Exception {
        validate(constants, api, abi, apk, source);
        var before = classes(source);
        var anchor = anchor(before);
        var click = new MutableMethodImplementation(anchor.method().getImplementation());
        // Bind the original context load before inserting anything, not an index in the final code.
        var resume = click.newLabelForIndex(anchor.insert());

        click.addInstruction(anchor.insert(), new BuilderInstruction10x(Opcode.RETURN_VOID));
        click.addInstruction(
                anchor.insert(),
                new BuilderInstruction35c(
                        Opcode.INVOKE_VIRTUAL,
                        2,
                        anchor.owner(),
                        anchor.selected(),
                        0,
                        0,
                        0,
                        new ImmutableMethodReference(OWNER, PAGE, List.of(ENUM), "V")));
        click.addInstruction(
                anchor.insert(),
                new BuilderInstruction22t(Opcode.IF_NE, 0, anchor.selected(), resume));
        click.addInstruction(
                anchor.insert(),
                new BuilderInstruction21c(
                        Opcode.SGET_OBJECT,
                        0,
                        new ImmutableFieldReference(ENUM, "BT_MUSIC", ENUM)));

        Method original = anchor.method();
        Method changed =
                new ImmutableMethod(
                        original.getDefiningClass(),
                        original.getName(),
                        original.getParameters(),
                        original.getReturnType(),
                        original.getAccessFlags(),
                        original.getAnnotations(),
                        original.getHiddenApiRestrictions(),
                        new ImmutableMethodImplementation(
                                click.getRegisterCount(),
                                click.getInstructions(),
                                click.getTryBlocks(),
                                DexDebugItems.preserve(
                                        original.getImplementation(), click, "WIDGET_BT_MUSIC")));

        var out = new TreeMap<String, ClassDef>();

        for (var entry : before.entrySet()) {
            if (!entry.getKey().equals(OWNER)) {
                out.put(entry.getKey(), ImmutableClassDef.of(entry.getValue()));

                continue;
            }

            var methods = new ArrayList<Method>();

            for (Method method : entry.getValue().getMethods()) {
                methods.add(method.toString().equals(original.toString()) ? changed : method);
            }

            out.put(
                    entry.getKey(),
                    new ImmutableClassDef(
                            entry.getValue().getType(),
                            entry.getValue().getAccessFlags(),
                            entry.getValue().getSuperclass(),
                            entry.getValue().getInterfaces(),
                            entry.getValue().getSourceFile(),
                            entry.getValue().getAnnotations(),
                            entry.getValue().getFields(),
                            methods));
        }

        byte[] result =
                FrameworkDexMaterializer.serialize(
                        new ImmutableDexFile(Opcodes.forApi(30), out.values()));
        var reread = classes(result);
        need(reread.keySet().equals(before.keySet()));

        for (var entry : out.entrySet()) {
            need(
                    FrameworkDexMaterializer.semantic(entry.getValue())
                            .equals(FrameworkDexMaterializer.semantic(reread.get(entry.getKey()))));
        }

        return result;
    }
}
