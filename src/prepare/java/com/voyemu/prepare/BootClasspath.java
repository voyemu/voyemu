package com.voyemu.prepare;

import org.jf.dexlib2.analysis.ClassProvider;
import org.jf.dexlib2.analysis.DexClassProvider;
import org.jf.dexlib2.dexbacked.OatFile;
import org.jf.dexlib2.iface.MultiDexContainer;

import java.io.ByteArrayInputStream;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;

/** Only explicitly pinned boot pairs can supply classes. No sibling lookup by dexlib2. */
final class BootClasspath {
    private record Pair(Path oat, String oatPin, Path vdex, String vdexPin) {
        OatFile open() throws Exception {
            byte[] decoded = BootVdex.decode(NativeCore.pinned(vdex, vdexPin));

            try (var input = new ByteArrayInputStream(NativeCore.pinned(oat, oatPin))) {
                var file = OatFile.fromInputStream(input, () -> decoded);
                NativeCore.check(
                        file.isSupportedVersion() != OatFile.UNSUPPORTED, "FRAMEWORK_NOT_OAT");

                return file;
            }
        }
    }

    private final Map<String, Pair> pairs = new HashMap<>();

    BootClasspath(Path root, Map<String, Object> pins) throws Exception {
        var files = FilesSupport.tree(root);

        NativeCore.check(files.keySet().equals(pins.keySet()), "ORIGINAL_HASH_MISMATCH");
        var remaining = new HashSet<>(files.keySet());

        for (var entry : files.entrySet()) {
            String path = entry.getKey();

            if (!path.endsWith(".oat")) {
                continue;
            }

            String name = entry.getValue().getFileName().toString();
            NativeCore.check(
                    path.equals("arm64/" + name) && NativeCore.BOOT.matcher(name).matches(),
                    "INPUT_TREE_INVALID");
            String vdex = name.substring(0, name.length() - 4) + ".vdex";
            NativeCore.check(remaining.remove(vdex), "INPUT_TREE_INVALID");
            remaining.remove(path);
            pairs.put(
                    name,
                    new Pair(
                            entry.getValue(),
                            Json.str(pins, path),
                            files.get(vdex),
                            Json.str(pins, vdex)));
        }

        NativeCore.check(
                pairs.containsKey("boot.oat")
                        && remaining.stream().allMatch(n -> !n.contains("/") && n.endsWith(".jar")),
                "INPUT_TREE_INVALID");
    }

    OatFile open(String name) throws Exception {
        NativeCore.check(pairs.containsKey(name), "INPUT_TREE_INVALID");

        return pairs.get(name).open();
    }

    static List<String> order(List<String> dependencies) {
        var names = new LinkedHashSet<String>();

        names.add("boot.oat");

        for (String path : dependencies) {
            String name = path.substring(path.lastIndexOf('/') + 1).replaceFirst("\\.art$", ".oat");
            NativeCore.check(
                    !path.contains("../")
                            && !path.contains("\\")
                            && name.endsWith(".oat")
                            && NativeCore.BOOT.matcher(name).matches(),
                    "INPUT_TREE_INVALID");
            names.add(name);
        }

        return List.copyOf(names);
    }

    private static void append(List<ClassProvider> providers, MultiDexContainer<?> oat)
            throws Exception {
        var names = oat.getDexEntryNames();

        NativeCore.check(!names.isEmpty(), "FRAMEWORK_EMPTY");
        NativeCore.check(new HashSet<>(names).size() == names.size(), "INPUT_TREE_INVALID");

        for (String name : names) {
            providers.add(new DexClassProvider(oat.getEntry(name).getDexFile()));
        }
    }

    List<ClassProvider> providers(String target, OatFile current) throws Exception {
        var result = new ArrayList<ClassProvider>();
        var boot = open("boot.oat");

        // PathEntryLoader expands only the root, in order, once per file.
        for (String name : order(boot.getBootClassPath())) {
            append(
                    result,
                    name.equals("boot.oat") ? boot : name.equals(target) ? current : open(name));
        }

        // ClassPathResolver appends the entire current container even if already loaded.
        append(result, current);

        return result;
    }
}
