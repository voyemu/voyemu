import java.io.File;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.UUID;

import javax.tools.ToolProvider;

/** NXP Phone tests use the existing SDK and shared fixtures; no VM or downloaded dependencies. */
// Runs as a single-file source program, which has no package.
@SuppressWarnings("DefaultPackage")
class Run {
    static Path root, work, sdk;

    static void need(boolean value, String reason) {
        if (!value) {
            throw new AssertionError(reason);
        }
    }

    static List<Path> sources(Path folder) throws Exception {
        try (var paths = Files.walk(folder)) {
            return paths.filter(p -> p.toString().endsWith(".java")).sorted().toList();
        }
    }

    static void compile(Path output, List<Path> sources, String classpath) throws Exception {
        Files.createDirectories(output);
        var args =
                new ArrayList<String>(
                        List.of(
                                "--release",
                                "25",
                                "-encoding",
                                "UTF-8",
                                "-proc:none",
                                "-classpath",
                                classpath,
                                "-d",
                                output.toString()));
        sources.forEach(p -> args.add(p.toString()));
        need(
                ToolProvider.getSystemJavaCompiler()
                                .run(null, System.out, System.err, args.toArray(String[]::new))
                        == 0,
                "Compilation failed: " + output);
    }

    static void run(String cp, String type, String... values) throws Exception {
        var args =
                new ArrayList<String>(
                        List.of(
                                Path.of(
                                                System.getProperty("java.home"),
                                                "bin",
                                                System.getProperty("os.name").startsWith("Windows")
                                                        ? "java.exe"
                                                        : "java")
                                        .toString(),
                                "-Xmx512m",
                                "-cp",
                                cp,
                                type));

        args.addAll(List.of(values));
        need(new ProcessBuilder(args).inheritIO().start().waitFor() == 0, "Failed " + type);
    }

    static Path source(String relative) {
        return root.resolve(relative);
    }

    static void copyTree(Path original, Path destination) throws Exception {
        try (var paths = Files.walk(original)) {
            for (Path file : paths.toList()) {
                if (Files.isRegularFile(file)) {
                    Path target = destination.resolve(original.relativize(file));
                    Files.createDirectories(target.getParent());
                    Files.copy(file, target);
                }
            }
        }
    }

    static void prepareAdapterStubs(Path adapterStubs) throws Exception {
        copyTree(source("src/prepare/test/fixtures/phone-peer-process"), adapterStubs);
        Path log = adapterStubs.resolve("android/util/Log.java");
        String logSource = Files.readString(log);
        need(
                logSource.contains("if (!\"VoyemuPhonePeer\".equals(tag))"),
                "Shared Log fixture changed");
        Files.writeString(
                log,
                logSource.replace(
                        "if (!\"VoyemuPhonePeer\".equals(tag))",
                        "if (!\"VoyemuPhonePeer\".equals(tag) &&"
                                + " !\"VoyemuPhonePower\".equals(tag))"));

        // Run the production control provider and adapter together; only Android process/I/O
        // fixtures differ.
        for (String relative :
                List.of(
                        "android/content/ContentProvider.java",
                        "android/content/ContentValues.java",
                        "android/database/Cursor.java")) {
            Path target = adapterStubs.resolve(relative);
            Files.createDirectories(target.getParent());
            Files.copy(source("src/prepare/test/phone-provider/" + relative), target);
        }

        Path context = adapterStubs.resolve("android/content/Context.java");
        Files.writeString(
                context,
                Files.readString(context)
                        .replace(
                                "public class Context {",
                                "public class Context { public int checkCallingPermission(String"
                                        + " permission){return 0;}"));
        Path adapterBundle = adapterStubs.resolve("android/os/Bundle.java");
        Files.writeString(
                adapterBundle,
                Files.readString(adapterBundle)
                        .replace(
                                " public Object get(String key)",
                                " public long getLong(String key,long fallback){return"
                                    + " values.containsKey(key)?(Long)values.get(key):fallback;}"
                                    + " public void put(String key,Object"
                                    + " value){values.put(key,value);} public Object get(String"
                                    + " key)"));
        Path packageManager = adapterStubs.resolve("android/content/pm/PackageManager.java");
        Files.writeString(
                packageManager,
                Files.readString(packageManager)
                        .replace(
                                "public class PackageManager {",
                                "public class PackageManager { public static final int"
                                        + " PERMISSION_GRANTED=0;"));
    }

    static void runAdapterTests(String profile, Path component, Path provider, Path adapterStubs)
            throws Exception {
        var adapter = new ArrayList<Path>();

        for (String directory : List.of("android", "org", "com")) {
            adapter.addAll(sources(adapterStubs.resolve(directory)));
        }

        adapter.add(provider.resolve("src/com/voyemu/input/PhoneControlProvider.java"));
        adapter.add(
                source(
                        profile
                                + "patches/nxp-phone-provider/test/com/voyemu/input/NxpPhoneAtomicPowerTest.java"));
        // The OEM-shaped adapter base, device cache and contact beans of fixture/oem replace
        // their stub-cls declarations, which have signatures only.
        Path stubs = component.resolve("src/stub-cls/com/qinggan/bluetooth");
        Path oem = source("src/prepare/test/fixtures/phone-peer-process/fixture/oem");
        var doubled =
                List.of(
                        stubs.resolve("profile/BTAdapter.java"),
                        stubs.resolve("BTDeviceManager.java"),
                        stubs.resolve("bean/BTContactItem.java"),
                        stubs.resolve("bean/BTPhoneNumber.java"));

        for (Path file : sources(component.resolve("src"))) {
            if (!doubled.contains(file)) {
                adapter.add(file);
            }
        }

        adapter.add(oem.resolve("com/qinggan/bluetooth/profile/BTAdapter.java"));
        adapter.add(oem.resolve("com/qinggan/bluetooth/BTDeviceManager.java"));
        adapter.add(oem.resolve("com/qinggan/bluetooth/bean/BTContactItem.java"));
        adapter.add(oem.resolve("com/qinggan/bluetooth/bean/BTPhoneNumber.java"));
        adapter.addAll(sources(component.resolve("test")));
        adapter.add(source("src/prepare/java/com/voyemu/prepare/Json.java"));
        Path adapterClasses = work.resolve("adapter-classes");
        compile(adapterClasses, adapter, sdk.toString());
        String acp = adapterClasses + File.pathSeparator + sdk;

        for (String test : List.of("PeerPowerTest", "PeerDeliveryTest")) {
            run(acp, "com.qinggan.bluetooth.internal.ivt8." + test);
        }

        run(
                acp,
                "com.qinggan.bluetooth.internal.ivt8.AdapterPowerDeliveryTest",
                work.resolve("private-phone").toString());
        run(
                acp,
                "com.qinggan.bluetooth.internal.ivt8.AdapterAudioTest",
                work.resolve("private-audio").toString());
        run(
                acp,
                "com.voyemu.input.NxpPhoneAtomicPowerTest",
                work.resolve("private-atomic-power").toString());
    }

    static void runProviderTests(Path provider) throws Exception {
        Path providerStubs = work.resolve("provider-stubs");

        copyTree(source("src/prepare/test/phone-peer-provider"), providerStubs);
        Path bundle = providerStubs.resolve("android/os/Bundle.java");
        String bundleSource = Files.readString(bundle);
        need(bundleSource.contains("public void putInt"), "Shared Bundle fixture changed");
        Files.writeString(
                bundle,
                bundleSource.replace(
                        "public void putInt",
                        "public boolean getBoolean(String k){return (Boolean)get(k);}public void"
                                + " putInt"));
        var providers = new ArrayList<>(sources(providerStubs));
        providers.add(provider.resolve("src/com/voyemu/input/PhonePeerProvider.java"));

        for (Path test : sources(provider.resolve("test"))) {
            if (!test.getFileName().toString().equals("NxpPhoneAtomicPowerTest.java")) {
                providers.add(test);
            }
        }

        providers.add(source("src/prepare/test/java/com/voyemu/input/PhonePeerProviderTest.java"));
        Path providerClasses = work.resolve("provider-classes");
        compile(providerClasses, providers, "");
        run(providerClasses.toString(), "com.voyemu.input.NxpPhonePowerProviderTest");
        run(providerClasses.toString(), "com.voyemu.input.PhonePeerProviderTest");
    }

    static List<String> preparedInputs(Path project) throws Exception {
        var command =
                new ProcessBuilder(
                        "cmake",
                        "-DROOT=" + project,
                        "-P",
                        project.resolve("src/prepare/test/java_source_dependencies.cmake")
                                .toString());

        command.environment().put("JAVA_HOME", System.getProperty("java.home"));
        var process = command.redirectError(ProcessBuilder.Redirect.INHERIT).start();

        try (var input = process.inputReader()) {
            var paths = input.lines().toList();
            need(process.waitFor() == 0 && paths.size() == 2, "Pinned platform and JARs required");

            return paths;
        }
    }

    static String helperClasspath(String dependencies) throws Exception {
        var helper = new ArrayList<>(sources(source("src/prepare/java")));

        for (String test :
                List.of(
                        "NxpPhoneRecipeTest",
                        "NxpVoiceInitializationTest",
                        "NxpVoiceNativeTest",
                        "NxpVoiceInputsTest",
                        "OemSources",
                        "OemApkInputs",
                        "NxpPhoneAbiTest",
                        "ComponentTree",
                        "NxpSeatDependencyTest",
                        "NxpSystemPolicyDependencyTest",
                        "NxpSystemPolicyHardwareTest",
                        "NxpApkRuntimeCoverageTest",
                        "NxpPhoneComponentTest",
                        "NxpPhoneConnectAnrTest",
                        "PhoneManifestProvidersTest",
                        "TestProfiles",
                        "TestWorkspace")) {
            helper.add(source("src/prepare/test/java/com/voyemu/prepare/" + test + ".java"));
        }

        Path helperClasses = work.resolve("helper-classes");
        compile(helperClasses, helper, dependencies);
        String hcp = helperClasses + File.pathSeparator + dependencies;

        return hcp;
    }

    static void runOemTests(String hcp, String source) throws Exception {
        // The OEM cases read the verified originals of the profile: the imported copies of the
        // plain CI library, or the kit the operator selected through VOYEMU_ORIGINALS_DIR or
        // VOYEMU_FETCH_ROOT, labeled "<profile>::<directory>" the same way as the OEM
        // preparation cases of src/prepare/test/java/oem/run.cmake. A selection binds in place,
        // so the cases run from it instead of skipping or reading the imports; an explicitly
        // selected fetch library without an NXP kit keeps the cases skipped.
        String profile = "free-09-chinese-20221230-nxp-rc45";
        Path originals;
        String[] labeled;

        if (source != null) {
            originals = Path.of(source.substring(profile.length() + 2));

            if (!Files.isDirectory(originals)) {
                throw new AssertionError("Lost selected OEM originals: " + originals);
            }

            labeled = new String[] {source};
        } else {
            if (!System.getenv().getOrDefault("VOYEMU_ORIGINALS_DIR", "").isEmpty()
                    || !System.getenv().getOrDefault("VOYEMU_FETCH_ROOT", "").isEmpty()) {
                System.out.println(
                        "NXP OEM checks skipped, the selected fetch library has no NXP kit");

                return;
            }

            originals = source(".local/profiles/" + profile + "/originals");
            labeled = new String[0];

            if (!Files.isDirectory(originals)) {
                System.out.println("NXP OEM checks skipped, OEM inputs absent: " + originals);

                return;
            }
        }

        run(
                hcp,
                "com.voyemu.prepare.NxpVoiceInitializationTest",
                concat(labeled, root.toString(), work.resolve("voice-initialization").toString()));
        // NxpVoiceNativeTest, NxpVoiceInputsTest and PhoneManifestProvidersTest read the
        // originals from their positional arguments, so they take no labeled source.
        run(hcp, "com.voyemu.prepare.NxpVoiceNativeTest", root.toString(), originals.toString());
        run(hcp, "com.voyemu.prepare.NxpVoiceInputsTest", root.toString(), originals.toString());
        run(hcp, "com.voyemu.prepare.NxpSeatDependencyTest", concat(labeled, root.toString()));
        run(
                hcp,
                "com.voyemu.prepare.NxpSystemPolicyDependencyTest",
                concat(labeled, root.toString()));
        run(
                hcp,
                "com.voyemu.prepare.NxpSystemPolicyHardwareTest",
                concat(labeled, root.toString(), work.resolve("systempolicy-hardware").toString()));
        run(hcp, "com.voyemu.prepare.NxpApkRuntimeCoverageTest", concat(labeled, root.toString()));
        run(
                hcp,
                "com.voyemu.prepare.NxpPhoneAbiTest",
                concat(labeled, root.toString(), work.resolve("oem-abi").toString()));
        run(
                hcp,
                "com.voyemu.prepare.PhoneManifestProvidersTest",
                originals.resolve("bluetoothphone.apk").toString(),
                work.resolve("AndroidManifest.xml").toString());
    }

    static String[] concat(String[] labeled, String... values) {
        var all = new ArrayList<String>();

        for (String value : values) {
            all.add(value);
        }

        for (String value : labeled) {
            all.add(value);
        }

        return all.toArray(new String[0]);
    }

    public static void main(String[] args) throws Exception {
        String profileId = "free-09-chinese-20221230-nxp-rc45";

        need(
                args.length == 1 || (args.length == 2 && args[1].startsWith(profileId + "::")),
                "Arguments: ROOT [labeled OEM source]");
        root = Path.of(args[0]).toRealPath();
        var prepared = preparedInputs(root);
        sdk = Path.of(prepared.get(0));
        need(Files.isRegularFile(sdk), "Prepared SDK required");
        need(ToolProvider.getSystemJavaCompiler() != null, "Full JDK25 required");
        String selected = System.getenv("VOYEMU_WORK_DIR");
        Path jobs = root.resolve(".local/work/tmp");

        if (selected != null && !selected.isEmpty()) {
            Path workspace = Path.of(selected);

            if (!workspace.isAbsolute()
                    || workspace.getParent() == null
                    || workspace.equals(root)
                    || workspace.equals(jobs.getParent())
                    || !workspace.equals(workspace.toRealPath())) {
                throw new IllegalArgumentException("Expected an absolute private VOYEMU_WORK_DIR");
            }

            jobs = workspace.resolve("tmp");
        }

        for (Path part = jobs; part != null; part = part.getParent()) {
            if (Files.isSymbolicLink(part)) {
                throw new IllegalArgumentException("Linked test directory: " + part);
            }
        }

        work = jobs.resolve("nxp-phone-tests-" + UUID.randomUUID());
        Files.createDirectories(jobs);
        Files.createDirectory(work);
        String profile = "profiles/free-09-chinese-20221230-nxp-rc45/";
        String hcp = helperClasspath(prepared.get(1));
        // The adapter tests compile the component as the build materializes it.
        Path component = work.resolve("bluetooth"),
                provider = source(profile + "patches/nxp-phone-provider");
        run(
                hcp,
                "com.voyemu.prepare.ComponentTree",
                root.toString(),
                source(profile + "components/bluetooth").toString(),
                component.toString());
        Path adapterStubs = work.resolve("adapter-stubs");
        prepareAdapterStubs(adapterStubs);
        runAdapterTests(profile, component, provider, adapterStubs);
        runProviderTests(provider);
        run(hcp, "com.voyemu.prepare.NxpPhoneRecipeTest", root.toString());
        run(hcp, "com.voyemu.prepare.NxpPhoneConnectAnrTest", root.toString());
        run(
                hcp,
                "com.voyemu.prepare.NxpPhoneComponentTest",
                root.toString(),
                work.resolve("ordinary-component").toString());
        runOemTests(hcp, args.length == 2 ? args[1] : null);
        System.out.println("PASS NXP Phone local contracts; evidence: " + work);
    }
}
