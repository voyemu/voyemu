package com.voyemu.prepare;

import org.jf.dexlib2.AccessFlags;
import org.jf.dexlib2.DexFileFactory;
import org.jf.dexlib2.Opcodes;
import org.jf.dexlib2.iface.ClassDef;
import org.jf.dexlib2.iface.Method;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.TreeSet;

/**
 * Builds component:canbus of one profile through the ordinary Artifacts path and compares the
 * public methods of its CAN bus component classes with the OEM CanBusService API of that firmware:
 * every OEM method is declared by the same class with the same descriptor and the same
 * abstractness, and the classes declare nothing else but the Voyemu lifecycle methods.
 */
public final class CanbusApiParity {
    private static final String PACKAGE = "Lcom/qinggan/canbus/service/";
    private static final Map<String, String> CLASSES =
            Map.of(
                    "BaseCanBusComponent",
                    PACKAGE + "BaseCanBusComponent;",
                    "DongfengCanBusComponentImpl",
                    PACKAGE + "protocol/dongfeng/DongfengCanBusComponentImpl;");
    private static final Map<String, Set<String>> LIFECYCLE =
            Map.of(
                    "BaseCanBusComponent",
                    Set.of(
                            "start()V",
                            "stop()V",
                            "setAccStatus(I)V",
                            "state()" + PACKAGE + "CanBusState;"),
                    "DongfengCanBusComponentImpl",
                    Set.of("start()V", "stop()V", "setAccStatus(I)V"));

    private CanbusApiParity() {}

    static void need(boolean value, String reason) {
        if (!value) {
            throw new AssertionError(reason);
        }
    }

    static Toolchains toolchains(Path root, Storage storage) throws Exception {
        var config =
                Json.object(Json.parse(Files.readString(root.resolve("src/app/toolchain.json"))));
        var signing = Json.obj(Json.obj(config, "signing"), "platform");
        Path downloads = root.resolve(".local/toolchains/downloads/native");
        String keySha = Json.str(Json.obj(signing, "key"), "sha256"),
                certSha = Json.str(Json.obj(signing, "cert"), "sha256");
        Path key = downloads.resolve(keySha + ".blob"), cert = downloads.resolve(certSha + ".blob");

        NativeCore.pinned(key, keySha);
        NativeCore.pinned(cert, certSha);

        return new Toolchains(
                storage,
                config,
                root.resolve(".local/toolchains/native-sdk"),
                key,
                cert,
                root.resolve(".local/toolchains/java-sdk/platforms/android-34/android.jar"));
    }

    /**
     * The explicit external originals directory of the operator-selected fetch kit, or null for the
     * imported profile originals. An explicit directory is bound in place, never replaced by a
     * fallback to the imported copies, and follows the preparation rule for it: the selected root
     * is canonicalized once before the checks, so ordinary ancestor links above the kit, such as
     * /data, are accepted, while the canonical original tree — the exact ordinary directory named
     * {@code originals} and everything inside it — must stay free of symbolic links.
     */
    static Path externalOriginals(String configured) {
        Path requested =
                Storage.canonicalRoot(
                        Path.of(configured),
                        "INPUT_ORIGINALS",
                        "Missing external originals directory",
                        "Unresolved external originals directory");

        Failure.require(
                !Files.isSymbolicLink(requested)
                        && Files.isDirectory(requested)
                        && requested.getFileName() != null
                        && requested.getFileName().toString().equals("originals"),
                "INPUT_ORIGINALS",
                "Ordinary external originals directory required: " + requested,
                3);

        return Storage.confined(requested.getParent(), requested.getFileName().toString());
    }

    static Path build(Path root, Path work, String id) throws Exception {
        return build(root, work, id, null);
    }

    static Path build(Path root, Path work, String id, Path external) throws Exception {
        Path canonical = root.resolve("profiles/" + id);
        var data = Json.object(Json.parse(Files.readString(canonical.resolve("profile.json"))));
        var profile = new ProfileRegistry.Profile(id, "canbus-api-parity", data, "", root);
        var storage =
                new Storage(
                        root.resolve(".local"),
                        work.resolve("config"),
                        work.resolve("cache"),
                        work.resolve("state"),
                        work.resolve("run"),
                        work.resolve("logs"));
        var builder =
                new Artifacts(
                        new Artifacts.PatchedProfile(profile, Map.of(), external),
                        storage,
                        toolchains(root, storage),
                        canonical,
                        work.resolve("artifacts"),
                        logical -> {
                            throw new AssertionError("Unexpected guest input " + logical);
                        },
                        System.err::println);

        return builder.resolve("component:canbus");
    }

    /** Public methods of one DEX class as "abstract|concrete name(descriptor)". */
    static Set<String> api(ClassDef type) {
        Set<String> result = new TreeSet<>();

        for (Method method : type.getMethods()) {
            int flags = method.getAccessFlags();

            if (!AccessFlags.PUBLIC.isSet(flags) || AccessFlags.SYNTHETIC.isSet(flags)) {
                continue;
            }

            result.add(
                    (AccessFlags.ABSTRACT.isSet(flags) ? "abstract " : "concrete ")
                            + method.getName()
                            + "("
                            + String.join("", method.getParameterTypes())
                            + ")"
                            + method.getReturnType());
        }

        return result;
    }

    public static void main(String[] args) throws Exception {
        need(
                args.length == 4 || args.length == 5,
                "Arguments: root work profile expected-api [originals]");
        Path root = Path.of(args[0]), work = Path.of(args[1]);
        String id = args[2];
        Path originals = args.length == 5 ? externalOriginals(args[4]) : null;
        Map<String, Set<String>> expected = new TreeMap<>();

        for (String line : Files.readAllLines(Path.of(args[3]))) {
            String[] parts = line.split(" ", 2);
            expected.computeIfAbsent(parts[0], key -> new TreeSet<>()).add(parts[1]);
        }

        need(expected.keySet().equals(CLASSES.keySet()), "OEM API of both classes required");
        Path apk = build(root, work, id, originals);
        Map<String, ClassDef> dex = new TreeMap<>();
        var container = DexFileFactory.loadDexContainer(apk.toFile(), Opcodes.forApi(28));
        List<String> listing = new ArrayList<>();

        for (String entry : container.getDexEntryNames()) {
            for (ClassDef type : container.getEntry(entry).getDexFile().getClasses()) {
                dex.put(type.getType(), type);

                for (String method : api(type)) {
                    listing.add(type.getType() + " " + method);
                }
            }
        }

        listing.sort(null);
        Files.write(work.resolve("dex-api.txt"), listing);
        int compared = 0;

        for (var entry : CLASSES.entrySet()) {
            ClassDef type = dex.get(entry.getValue());
            need(type != null, id + ": " + entry.getKey() + " absent from the APK");
            need(
                    AccessFlags.PUBLIC.isSet(type.getAccessFlags())
                            && !AccessFlags.ABSTRACT.isSet(type.getAccessFlags())
                            && !AccessFlags.INTERFACE.isSet(type.getAccessFlags()),
                    id + ": " + entry.getKey() + " must be a public concrete class as in OEM");
            Set<String> actual = api(type);
            Set<String> oem = expected.get(entry.getKey());
            Set<String> missing = new TreeSet<>(oem);
            missing.removeAll(actual);
            need(missing.isEmpty(), id + ": " + entry.getKey() + " lacks OEM methods " + missing);
            Set<String> extra = new TreeSet<>(actual);
            extra.removeAll(oem);

            for (String method : LIFECYCLE.get(entry.getKey())) {
                extra.remove("concrete " + method);
            }

            need(
                    extra.isEmpty(),
                    id + ": " + entry.getKey() + " declares non-OEM methods " + extra);
            compared += oem.size();
        }

        System.out.println(
                id
                        + ": "
                        + compared
                        + " OEM component methods match; "
                        + listing.size()
                        + " public DEX methods listed in "
                        + work.resolve("dex-api.txt"));
    }
}
