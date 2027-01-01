import java.io.IOException;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.time.Instant;
import java.time.LocalDateTime;
import java.time.ZoneOffset;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Comparator;
import java.util.List;
import java.util.zip.CRC32;
import java.util.zip.Deflater;
import java.util.zip.ZipEntry;
import java.util.zip.ZipOutputStream;

// The Windows release uses the pinned JDK and packs on its native build runner.
class WindowsReleaseZip {
    private static final long DOS_EPOCH = 315532800L;

    private static int compressedSize(byte[] bytes) {
        try (var deflater = new Deflater(Deflater.BEST_COMPRESSION, true)) {
            deflater.setInput(bytes);
            deflater.finish();
            byte[] buffer = new byte[8192];

            while (!deflater.finished() && deflater.getBytesWritten() < bytes.length) {
                deflater.deflate(buffer);
            }

            return deflater.finished() ? (int) deflater.getBytesWritten() : bytes.length;
        }
    }

    private static void pack(
            Path root, Path directory, LocalDateTime date, ZipOutputStream zip, List<Integer> modes)
            throws IOException {
        List<Path> entries;

        try (var children = Files.list(directory)) {
            entries =
                    children.sorted(
                                    Comparator.comparing(
                                            path ->
                                                    path.getFileName()
                                                            .toString()
                                                            .getBytes(StandardCharsets.UTF_8),
                                            Arrays::compareUnsigned))
                            .toList();
        }

        if (entries.isEmpty()) {
            throw new IOException("Empty release directory: " + directory);
        }

        for (Path file : entries) {
            if (Files.isDirectory(file, LinkOption.NOFOLLOW_LINKS)) {
                pack(root, file, date, zip, modes);
            } else if (Files.isRegularFile(file, LinkOption.NOFOLLOW_LINKS)) {
                String name =
                        root.relativize(file)
                                .toString()
                                .replace(file.getFileSystem().getSeparator(), "/");
                byte[] bytes = Files.readAllBytes(file);
                var entry = new ZipEntry(name);
                entry.setTimeLocal(date);
                var crc = new CRC32();
                crc.update(bytes);
                entry.setCrc(crc.getValue());
                entry.setSize(bytes.length);
                int compressed = compressedSize(bytes);

                if (compressed >= bytes.length) {
                    entry.setMethod(ZipEntry.STORED);
                    compressed = bytes.length;
                }

                entry.setCompressedSize(compressed);
                zip.putNextEntry(entry);
                zip.write(bytes);
                zip.closeEntry();
                modes.add(
                        root.relativize(file).getNameCount() == 2
                                        && file.getFileName().toString().equals("voyemu.exe")
                                ? 0100755
                                : 0100644);
            } else {
                throw new IOException("Not an ordinary release entry: " + file);
            }
        }
    }

    // ZipOutputStream has no public setter for Unix modes. Set them in its central directory and
    // verify the same plain ZIP constraints as the dependency packer (no Zip64, extras or
    // comments).
    private static void normalizeDirectory(Path archive, List<Integer> modes, boolean dosEpoch)
            throws IOException {
        try (var zip = new RandomAccessFile(archive.toFile(), "rw")) {
            long end = zip.length() - 22;
            zip.seek(end);

            if (zip.readInt() != 0x504b0506
                    || zip.readInt() != 0
                    || readShort(zip) != modes.size()
                    || readShort(zip) != modes.size()) {
                throw new IOException("Not a plain single-volume release ZIP");
            }

            long size = Integer.toUnsignedLong(Integer.reverseBytes(zip.readInt()));
            long next = Integer.toUnsignedLong(Integer.reverseBytes(zip.readInt()));

            if (next + size != end || zip.readShort() != 0) {
                throw new IOException("Unexpected ZIP central directory bounds or comment");
            }

            for (int mode : modes) {
                zip.seek(next);

                if (zip.readInt() != 0x504b0102) {
                    throw new IOException("Missing ZIP central directory entry");
                }

                zip.seek(next + 5);
                zip.writeByte(3); // Unix creator system, with regular-file modes below.
                zip.seek(next + 10);
                int method = readShort(zip);
                zip.seek(next + 28);
                int name = readShort(zip);

                if ((method != ZipEntry.STORED && method != ZipEntry.DEFLATED)
                        || zip.readInt() != 0
                        || zip.readShort() != 0) {
                    throw new IOException("Unexpected ZIP method, extra, comment or disk number");
                }

                zip.seek(next + 38);
                zip.writeInt(Integer.reverseBytes(mode << 16));

                if (dosEpoch) {
                    long local = Integer.toUnsignedLong(Integer.reverseBytes(zip.readInt()));
                    zip.seek(local + 10);
                    zip.writeShort(0);
                    zip.seek(next + 12);
                    zip.writeShort(0);
                }

                next += 46 + name;
            }

            if (next != end) {
                throw new IOException("Unexpected ZIP central directory size");
            }
        }
    }

    private static int readShort(RandomAccessFile file) throws IOException {
        return Short.toUnsignedInt(Short.reverseBytes(file.readShort()));
    }

    public static void main(String[] args) throws IOException {
        if (args.length != 3) {
            throw new IllegalArgumentException(
                    "Usage: WindowsReleaseZip <tree> <new-archive> <epoch>");
        }

        Path root = Path.of(args[0]);
        Path archive = Path.of(args[1]);
        long epoch = Long.parseLong(args[2]);

        if (epoch < DOS_EPOCH || epoch > 4354819198L || epoch % 2 != 0) {
            throw new IllegalArgumentException(
                    "Release ZIP needs an even timestamp in the DOS range");
        }

        // The JDK treats the first DOS instant as a sentinel and adds a time extra field.
        boolean dosEpoch = epoch == DOS_EPOCH;
        var date =
                LocalDateTime.ofInstant(
                        Instant.ofEpochSecond(dosEpoch ? epoch + 2 : epoch), ZoneOffset.UTC);
        List<Integer> modes = new ArrayList<>();
        Files.createFile(archive);
        boolean complete = false;

        try {
            try (var output = new ZipOutputStream(Files.newOutputStream(archive))) {
                output.setLevel(Deflater.BEST_COMPRESSION);
                pack(root, root, date, output, modes);
            }

            normalizeDirectory(archive, modes, dosEpoch);
            complete = true;
        } finally {
            if (!complete) {
                Files.deleteIfExists(archive);
            }
        }
    }
}
