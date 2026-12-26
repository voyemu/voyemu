import java.nio.file.Files;
import java.nio.file.Path;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

// Run offline on a disposable recipe checkout with the pinned SDK and Maven inputs.
@SuppressWarnings("DefaultPackage")
final class AndroidExtentTest extends AssetProtocol {
    public static void main(String[] args) throws Exception {
        Path root = Path.of(args[0]).toRealPath(), reference = Path.of(args[1]).toRealPath();
        Path work = Files.createTempDirectory(Path.of(args[2]).toRealPath(), "extent-");
        Path pinRoot = work.resolve("pins");

        for (String name : java.util.List.of(AssetPins.TOOLCHAIN, AssetPins.KINDS)) {
            Path target = pinRoot.resolve(name);
            Files.createDirectories(target.getParent());
            Files.copy(root.resolve(name), target);
        }

        var pins = new AssetPins(pinRoot);
        int accepted = 0;

        for (String remove : java.util.List.of("none", "unit", "resources")) {
            Path candidate = Files.createDirectory(work.resolve(remove));
            Path archive = candidate.resolve("android-java.zip");
            var index = map(AssetPins.read(reference.resolve("index.json")));
            String omitted =
                    remove.equals("none")
                            ? ""
                            : (String)
                                    index.entrySet().stream()
                                            .filter(e -> map(e.getValue()).containsKey(remove))
                                            .findFirst()
                                            .orElseThrow()
                                            .getKey();
            index.remove(omitted);

            try (var out = new ZipOutputStream(Files.newOutputStream(archive))) {
                for (Path file : files(reference)) {
                    String name = reference.relativize(file).toString();

                    if (name.startsWith(omitted + "/")) {
                        continue;
                    }

                    var entry = new ZipEntry(name);
                    entry.setTimeLocal(java.time.LocalDateTime.of(2000, 1, 1, 0, 0));
                    out.putNextEntry(entry);

                    if (name.equals("index.json")) {
                        out.write(
                                AssetPins.compact(index)
                                        .getBytes(java.nio.charset.StandardCharsets.UTF_8));
                    } else {
                        Files.copy(file, out);
                    }
                }
            }

            pins.write("android-java", candidate, "android-java-11223344");
            require(pins.differing("android-java", candidate).isEmpty(), "Fixture repin");

            try {
                AssetContents.android(root, archive, work.resolve("unpacked-" + remove));
                accepted++;
                System.out.println(
                        "Accepted "
                                + remove
                                + " omitted; entries="
                                + index.size()
                                + " sha="
                                + digest(archive));
            } catch (IllegalStateException e) {
                require(
                        !omitted.isEmpty() && "Android recipe index".equals(e.getMessage()),
                        "Unexpected rejection: " + e);
                System.out.println(
                        "Rejected missing " + remove + " " + omitted + " sha=" + digest(archive));
            }
        }

        require(accepted == 1, "Accepted incomplete archive");
    }
}
