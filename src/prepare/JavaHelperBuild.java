package com.voyemu.prepare;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileNotFoundException;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.URI;
import java.net.http.HttpClient;
import java.net.http.HttpRequest;
import java.net.http.HttpResponse;
import java.nio.ByteBuffer;
import java.nio.channels.Channels;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.PosixFilePermissions;
import java.security.MessageDigest;
import java.time.Duration;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.HashSet;
import java.util.HexFormat;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.TreeMap;
import java.util.UUID;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.CompletionStage;
import java.util.concurrent.Flow;
import java.util.concurrent.TimeUnit;
import java.util.jar.Attributes;
import java.util.jar.JarEntry;
import java.util.jar.JarOutputStream;
import java.util.jar.Manifest;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

import javax.tools.ToolProvider;

public final class JavaHelperBuild {
    private static final List<String> AUDIO_SOURCES =
            List.of(
                    "src/guest/android/oem/audio/OemAudioPolicy.java",
                    "src/guest/android/oem/audio/OemAudioPolicyUnavailable.java");

    private static void need(boolean value, String message) {
        if (!value) {
            throw new IllegalArgumentException("JAVA_HELPER_BUILD: " + message);
        }
    }

    private static void privateDirectories(Path path) throws IOException {
        if (path.getFileSystem().supportedFileAttributeViews().contains("posix")) {
            Files.createDirectories(
                    path,
                    PosixFilePermissions.asFileAttribute(
                            PosixFilePermissions.fromString("rwx------")));
        } else {
            Files.createDirectories(path);
        }
    }

    private static OutputStream stageOutput(Path path) throws IOException {
        if (path.getFileSystem().supportedFileAttributeViews().contains("posix")) {
            return Channels.newOutputStream(
                    Files.newByteChannel(
                            path,
                            Set.of(StandardOpenOption.WRITE, StandardOpenOption.CREATE_NEW),
                            PosixFilePermissions.asFileAttribute(
                                    PosixFilePermissions.fromString("rw-------"))));
        }

        return Files.newOutputStream(path, StandardOpenOption.CREATE_NEW);
    }

    private static void stageCopy(Path source, Path target) throws IOException {
        try (OutputStream out = stageOutput(target)) {
            Files.copy(source, out);
        }
    }

    private static void checkMode(Path path, boolean staged) throws IOException {
        String name = path.getFileName().toString();
        boolean jar = name.endsWith(".jar");

        if (staged || jar || name.matches("archive-[0-9a-f]{64}\\.blob")) {
            int mode = (int) Files.getAttribute(path, "unix:mode", LinkOption.NOFOLLOW_LINKS);
            int permissions = mode & 07777;
            need(
                    permissions == 0600
                            || permissions == 0644
                            || (jar
                                    && !staged
                                    && !name.startsWith("jar-")
                                    && (permissions == 0400 || permissions == 0444)
                                    && !Files.isWritable(path)),
                    jar ? "unsafe JAR mode" : "unsafe archive mode");
        }
    }

    private static String sha(Path path) throws Exception {
        return sha(path, false);
    }

    private static String sha(Path path, boolean staged) throws Exception {
        need(
                Files.isRegularFile(path, LinkOption.NOFOLLOW_LINKS)
                        && !Files.isSymbolicLink(path)
                        && Files.size(path) <= 256L * 1024 * 1024,
                "ordinary bounded input required: " + path);

        var before =
                Files.readAttributes(
                        ordinary(path),
                        java.nio.file.attribute.BasicFileAttributes.class,
                        LinkOption.NOFOLLOW_LINKS);
        need(before.fileKey() != null, "input identity required");
        boolean unix = path.getFileSystem().supportedFileAttributeViews().contains("unix");

        if (unix) {
            need(
                    Files.getAttribute(path, "unix:nlink", LinkOption.NOFOLLOW_LINKS).equals(1),
                    "hard-linked input");

            checkMode(path, staged);
        }

        try (InputStream in = Files.newInputStream(path)) {
            MessageDigest digest = MessageDigest.getInstance("SHA-256");
            byte[] buffer = new byte[65536];

            for (int n; (n = in.read(buffer)) >= 0; ) {
                if (n > 0) {
                    digest.update(buffer, 0, n);
                }
            }

            var after =
                    Files.readAttributes(
                            ordinary(path),
                            java.nio.file.attribute.BasicFileAttributes.class,
                            LinkOption.NOFOLLOW_LINKS);
            need(
                    before.fileKey().equals(after.fileKey())
                            && before.size() == after.size()
                            && before.lastModifiedTime().equals(after.lastModifiedTime())
                            && (!unix
                                    || Files.getAttribute(
                                                    path, "unix:nlink", LinkOption.NOFOLLOW_LINKS)
                                            .equals(1)),
                    "input changed");

            if (unix) {
                checkMode(path, staged);
            }

            return HexFormat.of().formatHex(digest.digest());
        }
    }

    private static Path ordinary(Path path) throws Exception {
        Path p = path.toAbsolutePath().normalize();

        for (Path at = p; at != null; at = at.getParent()) {
            need(!Files.isSymbolicLink(at), "linked input: " + at);
        }

        return p;
    }

    private static Path dependency(
            Path cache,
            Path javaSdk,
            String filename,
            String expected,
            boolean sdkTool,
            boolean mounted)
            throws Exception {
        need(
                expected.matches("[a-f0-9]{64}") && filename.matches("[A-Za-z0-9_.-]+\\.jar"),
                "dependency pin/name");
        Path candidate =
                (sdkTool ? javaSdk : cache)
                        .resolve(mounted ? filename : "jar-" + expected + ".jar");

        if (!mounted) {
            checkRole(candidate, expected);
        }

        if (Files.exists(candidate, LinkOption.NOFOLLOW_LINKS)) {
            candidate = ordinary(candidate);
            need(sha(candidate).equals(expected), "dependency SHA mismatch: " + filename);

            return candidate;
        }

        throw new FileNotFoundException(
                "Pinned dependency missing: "
                        + filename
                        + " SHA256="
                        + expected
                        + "; populate --cache or --sdk using project deps (no downloads"
                        + " performed)");
    }

    private static void ownedDestination(Path root, Path path) throws Exception {
        ordinary(path);
        need(
                path.startsWith(root.resolve(".local")) && !path.equals(root.resolve(".local")),
                "fetch destinations must stay inside project .local");
    }

    private static Path temporary(Path root, Path target) throws Exception {
        String work = System.getenv("VOYEMU_WORK_DIR");
        Path tmp =
                ordinary(
                        (work == null || work.isEmpty()
                                        ? root.resolve(".local/work")
                                        : Path.of(work))
                                .resolve("tmp"));

        need(
                !tmp.startsWith(root.resolve(".local/toolchains")),
                "private staging outside tool store required");
        privateDirectories(tmp);
        need(
                Files.getFileStore(tmp).equals(Files.getFileStore(target.getParent())),
                "same-volume staging required");

        return tmp.resolve("java-" + UUID.randomUUID());
    }

    private static void checkRole(Path target, String sha) throws Exception {
        need(sha.matches("[a-f0-9]{64}"), "full dependency SHA-256 required");
        Path store = target.getParent();

        for (String name :
                List.of(
                        "jar-" + sha + ".jar",
                        "archive-" + sha + ".blob",
                        "archive-" + sha + ".zip",
                        "archive-" + sha + ".tar.gz",
                        "archive-" + sha + ".tar.bz2",
                        "archive-" + sha + ".tar.xz",
                        "archive-" + sha + ".deb",
                        "archive-" + sha + ".ttf",
                        "direct-" + sha + ".sha256",
                        "source-" + sha,
                        "downloads/sources/" + sha,
                        "android-java-" + sha + ".zip",
                        "android-native-" + sha + ".elf",
                        "qnx-module-" + sha + ".bin",
                        "license-" + sha + ".txt",
                        "observer-" + sha + ".dex",
                        "e2fs-" + sha,
                        "e2fs-" + sha + ".exe")) {
            Path other = store.resolve(name);
            need(
                    target.equals(other)
                            || Files.notExists(ordinary(other), LinkOption.NOFOLLOW_LINKS),
                    "conflicting tool address: " + other);
        }

        Path claim = ordinary(store.resolve(".publish-" + sha));

        if (!Files.notExists(claim, LinkOption.NOFOLLOW_LINKS)) {
            // A matching publisher can retire its claim during inspection.
            need(
                    sameClaim(claim, target.getFileName())
                            || Files.notExists(claim, LinkOption.NOFOLLOW_LINKS),
                    "conflicting publication for " + sha);
        }
    }

    private static boolean sameClaim(Path claim, Path name) throws Exception {
        try (var entries = Files.list(ordinary(claim))) {
            Path marker = claim.resolve(name);

            return entries.limit(2).toList().equals(List.of(marker))
                    && Files.isRegularFile(marker, LinkOption.NOFOLLOW_LINKS)
                    && (!marker.getFileSystem().supportedFileAttributeViews().contains("unix")
                            || Files.getAttribute(marker, "unix:nlink", LinkOption.NOFOLLOW_LINKS)
                                    .equals(1));
        } catch (java.nio.file.NoSuchFileException retired) {
            return false;
        }
    }

    // A nonempty directory cannot replace another claim. A matching writer
    // may finish publication even if the first writer has stopped.
    private static void install(Path temporary, Path target, String sha, DownloadLock held)
            throws Exception {
        Path claim = ordinary(target.resolveSibling(".publish-" + sha));
        Path stage = Files.createTempDirectory(temporary.getParent(), "java-claim-");
        Path name = target.getFileName();

        Files.createFile(stage.resolve(name));
        Object key =
                Files.readAttributes(stage, java.nio.file.attribute.BasicFileAttributes.class)
                        .fileKey();
        need(key != null, "claim identity required");
        Path owned = stage;

        try {
            held.verify();

            try {
                Files.move(stage, claim);
                owned = claim;
            } catch (IOException race) {
                if (!sameClaim(claim, name)
                        && !Files.isRegularFile(target, LinkOption.NOFOLLOW_LINKS)) {
                    throw new IOException("conflicting publication for " + sha, race);
                }
            }

            checkRole(target, sha);

            if (Files.notExists(ordinary(target), LinkOption.NOFOLLOW_LINKS)) {
                try {
                    held.verify();
                    Files.move(temporary, target);
                } catch (java.nio.file.FileAlreadyExistsException race) {
                    need(
                            Files.isRegularFile(target, LinkOption.NOFOLLOW_LINKS),
                            "publication conflict");
                }
            }
        } finally {
            if (key.equals(
                    Files.readAttributes(
                                    owned,
                                    java.nio.file.attribute.BasicFileAttributes.class,
                                    LinkOption.NOFOLLOW_LINKS)
                            .fileKey())) {
                if (owned.equals(claim)) {
                    Files.move(claim, stage);
                }

                Files.delete(stage.resolve(name));
                Files.delete(stage);
            }
        }
    }

    // Java and C++ hold this same range. The bootstrap can still win;
    // ATOMIC_MOVE would allow replacing its file, so request a same-store
    // move without replacement and verify the published bytes in either case.
    private static synchronized void publish(
            DownloadLock writer, Path temporary, Path target, String expected) throws Exception {
        checkRole(target, expected);
        writer.publish(held -> {
            need(sha(temporary, true).equals(expected), "staged dependency changed");
            checkRole(target, expected);

            if (Files.notExists(ordinary(target), LinkOption.NOFOLLOW_LINKS)) {
                held.verify();
                install(temporary, target, expected, held);
            }

            need(sha(target).equals(expected), "published dependency differs");

            return target;
        });
    }

    private static Path lockedPublish(
            Path root, Path target, String expected, long maximum, long exact, InputStream input)
            throws Exception {
        ownedDestination(root, target);
        need(
                expected.matches("[a-f0-9]{64}") && maximum > 0 && maximum <= 256L * 1024 * 1024,
                "publication pin/bound");
        checkRole(target, expected);
        privateDirectories(target.getParent());

        if (Files.exists(target, LinkOption.NOFOLLOW_LINKS)) {
            need(
                    sha(ordinary(target)).equals(expected),
                    "existing cache entry differs: " + target.getFileName());

            if (exact >= 0) {
                need(Files.size(target) == exact, "existing cache entry size");
            }

            input.close();

            return target;
        }

        var writer = DownloadLock.inspect(root.resolve(".local/toolchains"));
        Path temporary = temporary(root, target);

        try (input) {
            need(
                    Files.getFileStore(target.getParent()).getUsableSpace()
                            >= maximum + 64L * 1024 * 1024,
                    "disk reserve for bounded dependency");

            try (OutputStream out = stageOutput(temporary)) {
                byte[] buffer = new byte[65536];
                long size = 0;

                for (int count; (count = input.read(buffer)) >= 0; ) {
                    if (count == 0) {
                        continue;
                    }

                    size += count;
                    need(
                            size <= maximum && (exact < 0 || size <= exact),
                            "entry exceeded declared extent");
                    out.write(buffer, 0, count);
                }

                need(exact < 0 || size == exact, "entry size differs");
            }

            need(sha(temporary).equals(expected), "entry SHA256 differs");
            publish(writer, temporary, target, expected);
            need(sha(target).equals(expected), "published entry SHA256 differs");

            return target;
        } finally {
            Files.deleteIfExists(temporary);
        }
    }

    private static final class DownloadBody implements HttpResponse.BodySubscriber<Path> {
        private final CompletableFuture<Path> complete = new CompletableFuture<>();
        private final OutputStream output;
        private final Path file;
        private final long maximum, exact;
        private long size;
        private Flow.Subscription subscription;
        private boolean closed;

        DownloadBody(Path file, long maximum, long exact) throws Exception {
            this.file = file;
            this.maximum = maximum;
            this.exact = exact;
            output = stageOutput(file);
        }

        @Override
        public CompletionStage<Path> getBody() {
            return complete;
        }

        @Override
        public synchronized void onSubscribe(Flow.Subscription value) {
            if (closed || subscription != null) {
                value.cancel();

                return;
            }

            subscription = value;
            value.request(1);
        }

        @Override
        public synchronized void onNext(List<ByteBuffer> buffers) {
            if (closed) {
                return;
            }

            try {
                byte[] bytes = new byte[65536];

                for (ByteBuffer buffer : buffers) {
                    size += buffer.remaining();
                    need(
                            size <= maximum && (exact < 0 || size <= exact),
                            "download exceeded declared extent");

                    while (buffer.hasRemaining()) {
                        int count = Math.min(buffer.remaining(), bytes.length);
                        buffer.get(bytes, 0, count);
                        output.write(bytes, 0, count);
                    }
                }

                subscription.request(1);
            } catch (Throwable error) {
                // checkstyle-allow IllegalCatch: Flow.Subscriber forwards every failure to abort
                abort(error);
            }
        }

        @Override
        public synchronized void onError(Throwable error) {
            abort(error);
        }

        @Override
        public synchronized void onComplete() {
            if (closed) {
                return;
            }

            try {
                need(exact < 0 || size == exact, "download size differs");
                output.close();
                closed = true;
                complete.complete(file);
            } catch (Throwable error) {
                // checkstyle-allow IllegalCatch: Flow.Subscriber forwards every failure to abort
                abort(error);
            }
        }

        synchronized void abort(Throwable error) {
            if (closed) {
                return;
            }

            closed = true;

            if (subscription != null) {
                subscription.cancel();
            }

            try {
                output.close();
            } catch (IOException ignored) {
                // The original download failure is reported; a close failure adds nothing.
            }

            complete.completeExceptionally(error);
        }
    }

    private static final class HttpTransport {
        static final HttpClient CLIENT =
                HttpClient.newBuilder()
                        .connectTimeout(Duration.ofSeconds(20))
                        .followRedirects(HttpClient.Redirect.NORMAL)
                        .build();
    }

    private static Path fetch(
            Path root, Path target, String url, String expected, long maximum, long exact)
            throws Exception {
        ownedDestination(root, target);
        need(
                expected.matches("[a-f0-9]{64}") && maximum > 0 && maximum <= 256L * 1024 * 1024,
                "download pin/bound");
        checkRole(target, expected);

        if (Files.exists(target, LinkOption.NOFOLLOW_LINKS)) {
            need(
                    sha(ordinary(target)).equals(expected),
                    "existing dependency differs: " + target.getFileName());

            if (exact >= 0) {
                need(Files.size(target) == exact, "existing dependency size");
            }

            return target;
        }

        URI uri = URI.create(url);
        need(
                "https".equals(uri.getScheme())
                        && uri.getUserInfo() == null
                        && (uri.getPort() == -1 || uri.getPort() == 443),
                "pinned HTTPS URL required");
        privateDirectories(target.getParent());
        var writer = DownloadLock.inspect(root.resolve(".local/toolchains"));
        Path temporary = temporary(root, target);
        DownloadBody body = null;
        CompletableFuture<HttpResponse<Path>> pending = null;

        try {
            need(
                    Files.getFileStore(target.getParent()).getUsableSpace()
                            >= maximum + 64L * 1024 * 1024,
                    "disk reserve for bounded download");
            System.err.println(
                    "Fetching pinned " + target.getFileName() + " from " + uri.getHost());
            body = new DownloadBody(temporary, maximum, exact);
            final DownloadBody subscriber = body;
            HttpClient client = HttpTransport.CLIENT;
            HttpRequest request =
                    HttpRequest.newBuilder(uri).timeout(Duration.ofMinutes(3)).GET().build();
            pending =
                    client.sendAsync(
                            request,
                            info -> {
                                need(
                                        info.statusCode() == 200,
                                        "download HTTP status " + info.statusCode());
                                long declared =
                                        info.headers()
                                                .firstValueAsLong("content-length")
                                                .orElse(-1);
                                need(
                                        declared < 0
                                                || (declared <= maximum
                                                        && (exact < 0 || declared == exact)),
                                        "download Content-Length differs");

                                return subscriber;
                            });
            HttpResponse<Path> response = pending.get(190, TimeUnit.SECONDS);
            need("https".equals(response.uri().getScheme()), "download redirected away from HTTPS");
            need(sha(temporary).equals(expected), "download SHA256 differs");
            publish(writer, temporary, target, expected);

            return target;
        } catch (Exception error) {
            // checkstyle-allow IllegalCatch: rollback, then rethrow unchanged
            if (body != null) {
                body.abort(error);
            }

            if (pending != null) {
                pending.cancel(true);
            }

            throw error;
        } finally {
            Files.deleteIfExists(temporary);
        }
    }

    private static Path archive(Path root, Path archives, Map<String, Object> spec)
            throws Exception {
        String expected = Json.str(spec, "sha256"), url = Json.str(spec, "url");

        need(expected.matches("[a-f0-9]{64}"), "SDK archive pin");

        return fetch(
                root,
                archives.resolve("archive-" + expected + ".blob"),
                url,
                expected,
                256L * 1024 * 1024,
                -1);
    }

    /** SDK archive entry selected by its full name or by its path suffix. */
    private record SdkEntry(String suffix, boolean exactName) {}

    private static Path extractJar(
            Path root,
            Path archive,
            String archivePin,
            Path target,
            SdkEntry wanted,
            String expected,
            long exact)
            throws Exception {
        String suffix = wanted.suffix();
        boolean exactName = wanted.exactName();

        need(sha(ordinary(archive)).equals(archivePin), "SDK archive changed before extraction");

        try (ZipFile zip = new ZipFile(archive.toFile())) {
            ZipEntry selected = null;
            Set<String> seen = new HashSet<>();
            int count = 0;

            for (var entries = zip.entries(); entries.hasMoreElements(); ) {
                ZipEntry entry = entries.nextElement();
                need(++count <= 200000, "SDK archive entry count");
                String name = entry.getName();
                need(seen.add(name), "duplicate SDK ZIP entry");
                boolean match =
                        exactName
                                ? name.equals(suffix)
                                : name.equals(suffix) || name.endsWith("/" + suffix);

                if (!match) {
                    continue;
                }

                need(
                        selected == null
                                && !entry.isDirectory()
                                && !name.startsWith("/")
                                && !name.contains("\\")
                                && !name.contains(":"),
                        "unique confined SDK JAR entry");

                for (String part : name.split("/", -1)) {
                    need(!part.equals("..") && !part.equals("."), "SDK JAR traversal");
                }

                need(
                        entry.getSize() > 0 && entry.getSize() <= 128L * 1024 * 1024,
                        "SDK JAR extent");
                selected = entry;
            }

            need(selected != null, "SDK JAR entry missing: " + suffix);

            if (exact >= 0) {
                need(selected.getSize() == exact, "SDK JAR expected extent");
            }

            Path result =
                    lockedPublish(
                            root,
                            target,
                            expected,
                            128L * 1024 * 1024,
                            selected.getSize(),
                            zip.getInputStream(selected));
            need(sha(archive).equals(archivePin), "SDK archive changed during extraction");

            return result;
        }
    }

    private static Map<String, Object> prepareJavaSdk(
            Path root, Path javaSdk, Path archives, Map<String, Object> toolPins) throws Exception {
        ownedDestination(root, javaSdk);
        ownedDestination(root, archives);
        Map<String, Object>
                manifest =
                        Json.object(
                                Json.parse(
                                        Files.readString(root.resolve("src/app/toolchain.json")))),
                sdkSpec = Json.obj(manifest, "sdk");
        need(
                Json.str(sdkSpec, "buildTools").equals("36.1.0")
                        && Json.integer(sdkSpec, "compileSdk") == 34,
                "registered Java SDK34 recipe required");
        String os = System.getProperty("os.name", "").toLowerCase(Locale.ROOT),
                host =
                        os.contains("mac") || os.contains("darwin")
                                ? "darwin"
                                : os.contains("windows")
                                        ? "win32"
                                        : os.contains("linux") ? "linux" : "";
        need(!host.isEmpty(), "Java SDK fetch supports macOS, Windows and Linux");
        Map<String, Object> pins = Json.obj(Json.obj(sdkSpec, "archives"), host),
                buildSpec = Json.obj(pins, "buildTools"),
                platformSpec = Json.obj(pins, "platform");
        Map<String, Object> files = new TreeMap<>();
        Path buildArchive = null;

        for (String name : List.of("d8", "apksigner")) {
            String filename = name + ".jar",
                    expected = Json.str(Json.obj(toolPins, name), "sha256");
            Path target = javaSdk.resolve("jar-" + expected + ".jar");
            checkRole(target, expected);

            if (Files.exists(target, LinkOption.NOFOLLOW_LINKS)) {
                need(sha(ordinary(target)).equals(expected), "existing Java SDK JAR differs");
            } else {
                if (buildArchive == null) {
                    buildArchive = archive(root, archives, buildSpec);
                }

                extractJar(
                        root,
                        buildArchive,
                        Json.str(buildSpec, "sha256"),
                        target,
                        new SdkEntry("lib/" + filename, false),
                        expected,
                        -1);
            }

            files.put(
                    javaSdk.relativize(target).toString().replace('\\', '/'),
                    Map.of("sha256", expected, "bytes", Files.size(target)));
        }

        // The platform34 archive entry pin is sdk.platformJar, never caller bytes.
        Map<String, Object> platformJar = Json.obj(sdkSpec, "platformJar");
        String platformPin = Json.str(platformJar, "sha256");
        long platformBytes = Json.integer(platformJar, "bytes");
        Path platform = javaSdk.resolve("jar-" + platformPin + ".jar");
        checkRole(platform, platformPin);

        if (Files.exists(platform, LinkOption.NOFOLLOW_LINKS)) {
            need(
                    sha(ordinary(platform)).equals(platformPin)
                            && Files.size(platform) == platformBytes,
                    "existing public platform JAR differs");
        } else {
            Path platformArchive = archive(root, archives, platformSpec);
            extractJar(
                    root,
                    platformArchive,
                    Json.str(platformSpec, "sha256"),
                    platform,
                    new SdkEntry("android-34/android.jar", true),
                    platformPin,
                    platformBytes);
        }

        files.put(
                javaSdk.relativize(platform).toString().replace(java.io.File.separatorChar, '/'),
                Map.of("sha256", platformPin, "bytes", Files.size(platform)));

        return Map.of(
                "root",
                javaSdk.toString(),
                "files",
                files,
                "build_tools_archive_sha256",
                Json.str(buildSpec, "sha256"),
                "platform_archive_sha256",
                Json.str(platformSpec, "sha256"),
                "native_sdk_modified",
                false);
    }

    private static Map<String, String> sourcePins(Path root) throws Exception {
        Map<String, String> pins = new TreeMap<>();
        Path source = root.resolve("src/prepare/java");

        try (var walk = Files.walk(source)) {
            for (Path p :
                    walk.filter(f -> !Files.isDirectory(f, LinkOption.NOFOLLOW_LINKS))
                            .sorted()
                            .toList()) {
                ordinary(p);
                need(p.toString().endsWith(".java"), "unexpected Java source entry");
                need(pins.size() < 256, "source count");
                pins.put(root.relativize(p).toString().replace('\\', '/'), sha(p));
            }
        }

        Path fixture =
                root.resolve(
                        "src/prepare/test/fixtures/com/voyemu/prepare/fixture/BuildMarker.java");
        ordinary(fixture);
        pins.put(root.relativize(fixture).toString().replace('\\', '/'), sha(fixture));

        return pins;
    }

    private static void compile(Path classes, List<Path> libs, List<Path> sources, String release)
            throws Exception {
        var compiler = ToolProvider.getSystemJavaCompiler();

        need(compiler != null, "a JDK with javac is required");
        List<String> options =
                new ArrayList<>(
                        List.of(
                                "--release",
                                release,
                                "-encoding",
                                "UTF-8",
                                "-proc:none",
                                "-d",
                                classes.toString()));

        if (!libs.isEmpty()) {
            options.add("-classpath");
            options.add(
                    String.join(File.pathSeparator, libs.stream().map(Path::toString).toList()));
        }

        for (Path source : sources) {
            options.add(source.toString());
        }

        need(
                compiler.run(null, System.out, System.err, options.toArray(String[]::new)) == 0,
                "javac failed");
    }

    private static void jarEntry(JarOutputStream out, String name, byte[] bytes) throws Exception {
        need(
                !name.startsWith("/") && !name.contains("\\") && !name.contains(".."),
                "unsafe JAR entry");
        JarEntry entry = new JarEntry(name);
        // The 1980 local time of the archive entries; main fixes the time zone to UTC.
        entry.setTimeLocal(java.time.LocalDateTime.of(1980, 1, 1, 0, 0));
        out.putNextEntry(entry);
        out.write(bytes);
        out.closeEntry();
    }

    private static void removeOwned(Path root) throws Exception {
        if (!Files.exists(root, LinkOption.NOFOLLOW_LINKS)) {
            return;
        }

        try (var walk = Files.walk(root)) {
            for (Path p : walk.sorted(Comparator.reverseOrder()).toList()) {
                Files.delete(p);
            }
        }
    }

    private record Dep(String name, String filename, String sha, Path path) {}

    // Packs the tree into the new archive zip with the ZIP packer src/dev/package/zip.cmake of
    // ROOT on the pinned CMake of Linux, where every published ZIP is packed.
    private static void pack(Path root, Path tree, Path zip) throws Exception {
        Path manifest = root.resolve("src/app/toolchain.json");
        Map<String, Object> tools =
                Json.obj(Json.object(Json.parse(Files.readString(manifest))), "developerTools");
        String directory = Json.str(Json.obj(Json.obj(tools, "linuxBuild"), "cmake"), "directory");
        Path cmake = root.resolve(directory).resolve("bin/cmake");

        need(Files.isExecutable(cmake), "the pinned CMake of Linux packs the archive: " + cmake);
        Process process =
                new ProcessBuilder(
                                cmake.toString(),
                                "-DINPUT=" + tree,
                                "-DOUTPUT=" + zip,
                                "-P",
                                root.resolve("src/dev/package/zip.cmake").toString())
                        .inheritIO()
                        .start();
        need(process.waitFor() == 0, "the ZIP packer failed for " + zip.getFileName());
    }

    // The java-helper asset: the helper of ROOT built offline from LIBRARIES and the SDK JARs of
    // ROOT/.local/toolchains, packed by the ZIP packer as OUTPUT/java-helper.zip.
    // d8.jar and apksigner.jar stay out; preparation adds them from its own Java SDK.
    private static void asset(Path root, Path libraries, Path output, boolean mounted)
            throws Exception {
        need(!Files.exists(output, LinkOption.NOFOLLOW_LINKS), "fresh asset output required");
        need(
                output.startsWith(root) && !output.startsWith(root.resolve(".local/toolchains")),
                "private asset output required");
        Path helper = output.resolve("helper");
        Files.createDirectories(output);
        build(
                new String[] {
                    root.toString(),
                    libraries.toString(),
                    root.resolve(".local/toolchains/native-sdk").toString(),
                    helper.toString(),
                    "-",
                    mounted ? "mounted-offline" : "offline",
                    root.resolve(".local/toolchains").toString()
                });
        Map<String, Path> entries = new TreeMap<>();

        try (var walk = Files.walk(helper)) {
            for (Path p : walk.filter(Files::isRegularFile).toList()) {
                String name = helper.relativize(p).toString().replace('\\', '/');

                if (!name.equals("lib/d8.jar") && !name.equals("lib/apksigner.jar")) {
                    entries.put(name, p);
                }
            }
        }

        Path tree = output.resolve("java-helper");

        for (var e : entries.entrySet()) {
            Path file = tree.resolve(e.getKey());
            Files.createDirectories(file.getParent());
            stageCopy(e.getValue(), file);
        }

        removeOwned(helper);
        pack(root, tree, output.resolve("java-helper.zip"));
        removeOwned(tree);
        System.out.println(sha(output.resolve("java-helper.zip")) + "  java-helper.zip");
    }

    public static void main(String[] args) throws Exception {
        // JarOutputStream writes entry times through the default time zone; UTC keeps the JAR bytes
        // the same on every host and runner.
        java.util.TimeZone.setDefault(java.util.TimeZone.getTimeZone("UTC"));

        if (args.length == 4 && (args[0].equals("asset") || args[0].equals("mounted-asset"))) {
            asset(
                    ordinary(Path.of(args[1])),
                    ordinary(Path.of(args[2])),
                    ordinary(Path.of(args[3])),
                    args[0].equals("mounted-asset"));

            return;
        }

        build(args);
    }

    private static Path inputDirectory(
            Path root, Path cache, Path javaSdk, Path archives, Path output, String mode)
            throws Exception {
        need(
                mode.equals("offline") || mode.equals("fetch") || mode.equals("mounted-offline"),
                "explicit offline/fetch mode required");
        boolean online = mode.equals("fetch");

        boolean mounted = mode.equals("mounted-offline");

        if (mounted) {
            need(
                    cache.equals(javaSdk.resolve("java/libraries"))
                            && output.startsWith(root.resolve(".local/work/java-helper/asset")),
                    "expected mounted inputs and private output");
            String version =
                    Json.str(
                            Json.obj(
                                    Json.object(
                                            Json.parse(
                                                    Files.readString(
                                                            root.resolve(
                                                                    "src/app/toolchain.json")))),
                                    "sdk"),
                            "buildTools");
            javaSdk = ordinary(javaSdk.resolve("java-sdk/build-tools/" + version + "/lib"));
        }

        if (online) {
            need(cache.equals(javaSdk), "shared library store required");
            need(archives.equals(javaSdk), "shared archive store required");
            ownedDestination(root, cache);
            ownedDestination(root, archives);
        }

        need(
                output.startsWith(root)
                        && !output.startsWith(root.resolve(".local/toolchains"))
                        && !output.equals(root)
                        && !Files.exists(output, LinkOption.NOFOLLOW_LINKS),
                "fresh output inside project required");

        return javaSdk;
    }

    private static Path sourceSnapshot(Path root, String[] args) throws Exception {
        Path sourceRoot = args.length == 8 ? ordinary(Path.of(args[7])) : root;

        if (args.length == 8) {
            need(
                    sourceRoot.startsWith(root.resolve(".local/work/tmp"))
                            && !sourceRoot.equals(root.resolve(".local/work/tmp")),
                    "owned source snapshot required");
        }

        return sourceRoot;
    }

    private static void build(String[] args) throws Exception {

        need(
                args.length == 7 || args.length == 8,
                "root cache sdk destination resource-snapshot-or-dash offline-or-fetch"
                        + " archive-cache [source-snapshot], or asset root libraries output");
        need(Runtime.version().feature() >= 25, "JDK25 or newer required");
        Path root = ordinary(Path.of(args[0])), cache = ordinary(Path.of(args[1]));
        // Validate the SDK argument even though the JARs now live in the shared store.
        ordinary(Path.of(args[2]));
        Path output = ordinary(Path.of(args[3])),
                javaSdk = root.resolve(".local/toolchains"),
                archives = ordinary(Path.of(args[6]));
        boolean online = args[5].equals("fetch"), mounted = args[5].equals("mounted-offline");
        javaSdk = inputDirectory(root, cache, javaSdk, archives, output, args[5]);

        if (!mounted) {
            DownloadLock.inspect(javaSdk);
        }

        Path sourceRoot = sourceSnapshot(root, args);
        Path librariesSpec = root.resolve("src/prepare/libraries.json"),
                toolsSpec = root.resolve("src/prepare/toolchain.json");
        String librarySpecPin = sha(librariesSpec),
                toolSpecPin = sha(toolsSpec),
                sdkManifestPin = sha(root.resolve("src/app/toolchain.json"));
        Map<String, String> sources = sourcePins(sourceRoot);
        need(!sources.isEmpty(), "Java sources missing");
        Map<String, Object> toolPins =
                Json.obj(Json.object(Json.parse(Files.readString(toolsSpec))), "libraries");
        Map<String, Object> javaSdkInfo =
                online ? prepareJavaSdk(root, javaSdk, archives, toolPins) : Map.of();
        List<Dep> dependencies =
                dependencies(root, cache, javaSdk, librariesSpec, toolPins, online, mounted);

        if (!mounted) {
            DownloadLock.inspect(javaSdk);
        }

        Files.createDirectories(output.getParent());
        Path stage =
                output.getParent()
                        .resolve("." + output.getFileName() + ".pending-" + UUID.randomUUID());
        Files.createDirectory(stage);
        boolean published = false;

        try {
            Path classes = Files.createDirectory(stage.resolve("classes")),
                    lib = Files.createDirectory(stage.resolve("lib"));
            List<Path> classpath = new ArrayList<>();
            List<Map<String, Object>> depReceipt = new ArrayList<>();

            for (Dep d : dependencies) {
                Path target = lib.resolve(d.filename());
                stageCopy(d.path(), target);
                need(sha(target).equals(d.sha()), "copied dependency differs");
                classpath.add(target);
                depReceipt.add(
                        new TreeMap<>(
                                Map.of(
                                        "name",
                                        d.name(),
                                        "file",
                                        "lib/" + d.filename(),
                                        "sha256",
                                        d.sha(),
                                        "bytes",
                                        Files.size(target))));
            }

            List<Path> main = new ArrayList<>();

            for (String relative : sources.keySet()) {
                if (relative.startsWith("src/prepare/java/")) {
                    main.add(sourceRoot.resolve(relative));
                }
            }

            compile(classes, classpath, main, "25");
            compile(
                    classes,
                    List.of(),
                    List.of(
                            sourceRoot.resolve(
                                    "src/prepare/test/fixtures/com/voyemu/prepare/fixture/BuildMarker.java")),
                    "8");
            Map<String, byte[]> resources = new TreeMap<>();
            Map<String, String> resourcePins = new TreeMap<>();
            Path resourceRoot = null;

            if (!args[4].equals("-")) {
                resourceRoot = ordinary(Path.of(args[4]));
                snapshotResources(resourceRoot, resources, resourcePins);
            }

            embedAudioSources(root, resourceRoot, resources, resourcePins);
            Path jar = writeJar(stage, classes, depReceipt, resources);
            need(
                    sourcePins(sourceRoot).equals(sources)
                            && sha(librariesSpec).equals(librarySpecPin)
                            && sha(toolsSpec).equals(toolSpecPin)
                            && sha(root.resolve("src/app/toolchain.json")).equals(sdkManifestPin),
                    "source/metadata changed during compilation");

            for (Dep d : dependencies) {
                need(sha(d.path()).equals(d.sha()), "dependency changed during compilation");
            }

            verifySnapshotsUnchanged(root, resourceRoot, resourcePins);
            Map<String, Object> receipt = new LinkedHashMap<>();
            receipt.put("schema", 1);
            receipt.put("kind", "java-preparation-helper");
            receipt.put("java_release", 25);
            receipt.put("build_jdk", System.getProperty("java.version"));
            receipt.put("entrypoint", "com.voyemu.prepare.PreparationMain");
            receipt.put("jar", "voyemu-java-helper.jar");
            receipt.put("sha256", sha(jar));
            receipt.put("bytes", Files.size(jar));
            receipt.put("fetch_enabled", online);
            receipt.put("java_sdk", javaSdkInfo);
            receipt.put("dependencies", depReceipt);
            receipt.put(
                    "embedded_profiles",
                    resourceRoot != null && resources.containsKey("voyemu/profile-index.json"));
            receipt.put("node_required", false);
            receipt.put("python_required", false);
            receipt.put("java_required", true);
            receipt.put("graal_required", false);
            receipt.put("scope", "source preparation helper invoked by the native Voyemu CLI");

            try (OutputStream out = stageOutput(stage.resolve("build-receipt.json"))) {
                out.write(
                        (Json.write(receipt) + "\n")
                                .getBytes(java.nio.charset.StandardCharsets.UTF_8));
            }

            removeOwned(classes);
            Files.move(stage, output, StandardCopyOption.ATOMIC_MOVE);
            published = true;
            System.out.println(Json.write(receipt));
        } finally {
            if (!published) {
                removeOwned(stage);
            }
        }
    }

    private static List<Dep> dependencies(
            Path root,
            Path cache,
            Path javaSdk,
            Path librariesSpec,
            Map<String, Object> toolPins,
            boolean online,
            boolean mounted)
            throws Exception {
        List<Dep> dependencies = new ArrayList<>();
        Set<String> names = new HashSet<>();

        for (Object item : Json.list(Json.parse(Files.readString(librariesSpec)))) {
            Map<String, Object> d = Json.object(item);
            String filename = Json.str(d, "filename"), expected = Json.str(d, "sha256");
            need(names.add(filename), "duplicate dependency filename");
            Path selected;

            try {
                selected = dependency(cache, javaSdk, filename, expected, false, mounted);
            } catch (FileNotFoundException absent) {
                if (!online) {
                    throw absent;
                }

                long exact = d.containsKey("bytes") ? Json.integer(d, "bytes") : -1;
                need(exact < 0 || exact <= 32L * 1024 * 1024, "Maven JAR expected extent");
                selected =
                        fetch(
                                root,
                                cache.resolve("jar-" + expected + ".jar"),
                                Json.str(d, "url"),
                                expected,
                                32L * 1024 * 1024,
                                exact);
            }

            dependencies.add(new Dep(Json.str(d, "name"), filename, expected, selected));
        }

        for (String name : List.of("d8", "apksigner")) {
            Map<String, Object> d = Json.obj(toolPins, name);
            String filename = name + ".jar", expected = Json.str(d, "sha256");
            need(names.add(filename), "duplicate SDK dependency");
            dependencies.add(
                    new Dep(
                            name,
                            filename,
                            expected,
                            dependency(cache, javaSdk, filename, expected, true, mounted)));
        }

        need(dependencies.size() <= 64, "dependency count");

        return dependencies;
    }

    private static void snapshotResources(
            Path resourceRoot, Map<String, byte[]> resources, Map<String, String> resourcePins)
            throws Exception {
        need(
                Files.isRegularFile(resourceRoot.resolve("voyemu/profile-index.json")),
                "explicit generated resource snapshot missing profile-index.json");
        long total = 0;

        try (var walk = Files.walk(resourceRoot)) {
            for (Path p :
                    walk.filter(f -> !Files.isDirectory(f, LinkOption.NOFOLLOW_LINKS))
                            .sorted()
                            .toList()) {
                ordinary(p);
                need(
                        Files.size(p) <= 32L * 1024 * 1024 && resourcePins.size() < 4096,
                        "resource snapshot bounds");
                String relative = resourceRoot.relativize(p).toString().replace('\\', '/');
                need(
                        relative.startsWith("voyemu/")
                                && !relative.endsWith(".apk")
                                && !relative.endsWith(".img"),
                        "only public voyemu resources allowed");
                byte[] bytes = Files.readAllBytes(p);
                total += bytes.length;
                need(total <= 64L * 1024 * 1024, "resource snapshot byte budget");
                String bytesPin =
                        HexFormat.of()
                                .formatHex(MessageDigest.getInstance("SHA-256").digest(bytes));
                need(sha(p).equals(bytesPin), "resource changed during read");
                resources.put(relative, bytes);
                resourcePins.put(relative, bytesPin);
            }
        }
    }

    private static void embedAudioSources(
            Path root,
            Path resourceRoot,
            Map<String, byte[]> resources,
            Map<String, String> resourcePins)
            throws Exception {
        for (String path : AUDIO_SOURCES) {
            Path source = ordinary(root.resolve(path));
            need(Files.size(source) <= 1024 * 1024, "AudioPolicy source exceeds bound");
            String name = "voyemu/" + path;
            byte[] value = Files.readAllBytes(source);
            String pin =
                    HexFormat.of().formatHex(MessageDigest.getInstance("SHA-256").digest(value));

            if (resourceRoot != null) {
                need(
                        resourcePins.containsKey(name) && resourcePins.get(name).equals(pin),
                        "AudioPolicy snapshot missing or differs");
            }

            resources.put(name, value);
            resourcePins.put(name, pin);
        }

        for (String name : resourcePins.keySet()) {
            if (name.startsWith("voyemu/src/guest/android/oem/audio/")) {
                need(
                        AUDIO_SOURCES.contains(name.substring("voyemu/".length())),
                        "Unlisted audio source resource");
            }
        }
    }

    private static Path writeJar(
            Path stage,
            Path classes,
            List<Map<String, Object>> depReceipt,
            Map<String, byte[]> resources)
            throws Exception {
        Manifest manifest = new Manifest();
        Attributes attrs = manifest.getMainAttributes();

        attrs.putValue("Manifest-Version", "1.0");
        attrs.putValue("Main-Class", "com.voyemu.prepare.PreparationMain");
        attrs.putValue(
                "Class-Path",
                String.join(" ", depReceipt.stream().map(d -> (String) d.get("file")).toList()));
        ByteArrayOutputStream manifestBytes = new ByteArrayOutputStream();
        manifest.write(manifestBytes);
        Path jar = stage.resolve("voyemu-java-helper.jar");

        try (JarOutputStream out = new JarOutputStream(stageOutput(jar))) {
            jarEntry(out, "META-INF/MANIFEST.MF", manifestBytes.toByteArray());

            try (var walk = Files.walk(classes)) {
                for (Path p : walk.filter(Files::isRegularFile).sorted().toList()) {
                    jarEntry(
                            out,
                            classes.relativize(p).toString().replace('\\', '/'),
                            Files.readAllBytes(p));
                }
            }

            for (var e : resources.entrySet()) {
                jarEntry(out, e.getKey(), e.getValue());
            }
        }

        return jar;
    }

    private static void verifySnapshotsUnchanged(
            Path root, Path resourceRoot, Map<String, String> resourcePins) throws Exception {
        if (resourceRoot != null) {
            for (var e : resourcePins.entrySet()) {
                need(
                        sha(resourceRoot.resolve(e.getKey())).equals(e.getValue()),
                        "resource snapshot changed during build");
            }
        }

        for (String path : AUDIO_SOURCES) {
            need(
                    sha(ordinary(root.resolve(path))).equals(resourcePins.get("voyemu/" + path)),
                    "AudioPolicy source changed during build");
        }
    }
}
