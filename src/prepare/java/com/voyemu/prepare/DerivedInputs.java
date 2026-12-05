package com.voyemu.prepare;

import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.time.LocalDateTime;
import java.util.Arrays;
import java.util.Map;
import java.util.Set;
import java.util.zip.CRC32;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;

/** Derives one file from a pinned, immutably staged input. */
public final class DerivedInputs {
    private static final String ERROR = "PREPARATION_DERIVED_INPUT";
    private static final int MAX_FILE_BYTES = 16 << 20, MAX_XML_BYTES = 512 << 10;

    private DerivedInputs() {}

    private static void require(boolean valid, String message) {
        Failure.require(valid, ERROR, message, 3);
    }

    private static byte[] elfString(String name) {
        require(name.matches("[A-Za-z0-9._+-]{1,128}\\.so"), "ELF library name required");

        return (name + '\0').getBytes(StandardCharsets.US_ASCII);
    }

    private static byte[] replaceElfString(Path input, Map<String, Object> recipe)
            throws Exception {
        require(recipe.keySet().equals(Set.of("operation", "from", "to")), "Invalid ELF recipe");
        byte[] source = Files.readAllBytes(input);
        require(
                source.length >= 64
                        && Arrays.equals(source, 0, 6, new byte[] {0x7f, 'E', 'L', 'F', 2, 1}, 0, 6)
                        && source[18] == 62
                        && source[19] == 0,
                "Expected an x86-64 ELF input");
        byte[] from = elfString(Json.str(recipe, "from")), to = elfString(Json.str(recipe, "to"));
        require(to.length < from.length, "ELF replacement must be shorter than original");
        int match = -1;

        for (int offset = 64; offset <= source.length - from.length; offset++) {
            if (source[offset] == from[0]
                    && Arrays.equals(source, offset, offset + from.length, from, 0, from.length)) {
                require(match == -1, "ELF original string occurs more than once");
                match = offset;
            }
        }

        require(match >= 0, "ELF original string is absent");
        Arrays.fill(source, match, match + from.length, (byte) 0);
        System.arraycopy(to, 0, source, match, to.length);

        return source;
    }

    private static byte[] packageDexLibrary(Path input, Map<String, Object> recipe)
            throws Exception {
        require(recipe.keySet().equals(Set.of("operation", "entries")), "Invalid DEX recipe");
        var entries = Json.list(recipe.get("entries"));
        require(!entries.isEmpty() && entries.size() <= 16, "Bounded DEX inventory required");
        ByteArrayOutputStream bytes = new ByteArrayOutputStream();
        long remaining = MAX_FILE_BYTES;

        try (ZipFile source = new ZipFile(input.toFile());
                ZipOutputStream jar = new ZipOutputStream(bytes, StandardCharsets.UTF_8)) {
            require(source.size() <= 4096, "APK entry count exceeds bound");

            for (int index = 0; index < entries.size(); index++) {
                String name = index == 0 ? "classes.dex" : "classes" + (index + 1) + ".dex";
                require(name.equals(entries.get(index)), "DEX entries must be consecutive");
                var matching =
                        source.stream().filter(entry -> name.equals(entry.getName())).toList();
                require(matching.size() == 1, "Missing or ambiguous APK entry " + name);
                ZipEntry entry = matching.getFirst();
                long length = entry.getSize();
                require(length >= 8 && length <= remaining, "Invalid DEX extent for " + name);
                byte[] dex;

                try (var stream = source.getInputStream(entry)) {
                    dex = stream.readNBytes((int) length + 1);
                }

                require(
                        dex.length == length
                                && dex[0] == 'd'
                                && dex[1] == 'e'
                                && dex[2] == 'x'
                                && dex[3] == '\n'
                                && dex[7] == 0,
                        "Invalid DEX payload for " + name);
                remaining -= length;
                CRC32 checksum = new CRC32();
                checksum.update(dex);
                require(checksum.getValue() == entry.getCrc(), "DEX CRC mismatch for " + name);
                ZipEntry packed = new ZipEntry(name);
                packed.setTimeLocal(LocalDateTime.of(2000, 1, 1, 0, 0));
                packed.setMethod(ZipEntry.STORED);
                packed.setSize(length);
                packed.setCrc(checksum.getValue());
                jar.putNextEntry(packed);
                jar.write(dex);
                jar.closeEntry();
            }
        }

        return bytes.toByteArray();
    }

    private static String editXmlText(String xml, Map<String, Object> edit) {
        boolean span = edit.containsKey("through");

        require(
                edit.keySet()
                        .equals(
                                span
                                        ? Set.of("from", "through", "to", "count")
                                        : Set.of("from", "to", "count")),
                "Invalid XML edit");
        String from = Json.str(edit, "from"), to = Json.str(edit, "to");
        String through = span ? Json.str(edit, "through") : "";
        long expected = Json.integer(edit, "count");
        require(
                !from.isEmpty() && (!span || !through.isEmpty()) && expected > 0 && expected <= 128,
                "Bounded XML edit markers and count required");
        StringBuilder result = new StringBuilder(xml.length());
        int offset = 0, count = 0;

        for (int start = xml.indexOf(from); start >= 0; start = xml.indexOf(from, offset)) {
            require(++count <= expected, "Unexpected additional XML match: " + from);
            int end = start + from.length();

            if (span) {
                int closing = xml.indexOf(through, end);
                int nested = xml.indexOf(from, end);
                require(
                        closing >= 0 && (nested < 0 || nested >= closing),
                        "Ambiguous or missing XML end marker: " + through);
                end = closing + through.length();
            }

            result.append(xml, offset, start).append(to);
            require(result.length() <= MAX_XML_BYTES, "XML result exceeds bound");
            offset = end;
        }

        require(count == expected, "Unexpected XML match count for: " + from);
        result.append(xml, offset, xml.length());
        require(result.length() <= MAX_XML_BYTES, "XML result exceeds bound");

        return result.toString();
    }

    private static byte[] editXmlText(Path input, Map<String, Object> recipe) throws Exception {
        require(recipe.keySet().equals(Set.of("operation", "edits")), "Invalid XML recipe");
        require(Files.size(input) <= MAX_XML_BYTES, "XML input exceeds bound");
        var edits = Json.list(recipe.get("edits"));
        require(!edits.isEmpty() && edits.size() <= 128, "Bounded XML edit list required");
        // Files are pinned, and the recipe matches literal byte sequences without interpreting XML.
        String xml =
                StandardCharsets.UTF_8
                        .newDecoder()
                        .decode(ByteBuffer.wrap(Files.readAllBytes(input)))
                        .toString();

        for (Object edit : edits) {
            xml = editXmlText(xml, Json.object(edit));
        }

        return xml.getBytes(StandardCharsets.UTF_8);
    }

    public static void main(String[] args) {
        try {
            require(
                    args.length == 3 && args[2].length() <= 32_000,
                    "DerivedInputs INPUT OUTPUT RECIPE_JSON");
            Path input = Path.of(args[0]), output = Path.of(args[1]);
            require(
                    input.isAbsolute()
                            && input.normalize().equals(input)
                            && output.isAbsolute()
                            && output.normalize().equals(output)
                            && Files.isRegularFile(input, LinkOption.NOFOLLOW_LINKS)
                            && Files.size(input) > 0
                            && Files.size(input) <= MAX_FILE_BYTES,
                    "Bounded ordinary input and absolute normalized paths required");
            var recipe = Json.object(Json.parse(args[2]));
            byte[] result =
                    switch (Json.str(recipe, "operation")) {
                        case "replaceElfString" -> replaceElfString(input, recipe);
                        case "packageDexLibrary" -> packageDexLibrary(input, recipe);
                        case "editXmlText" -> editXmlText(input, recipe);
                        default -> throw new Failure(ERROR, "Unknown derivation operation", 3);
                    };
            Files.write(output, result, StandardOpenOption.CREATE_NEW);
        } catch (Failure error) {
            System.err.println(error.code + ": " + error.getMessage());
            System.exit(error.exitCode);
        } catch (Exception error) {
            // checkstyle-allow IllegalCatch: process boundary reports every failure
            System.err.println(ERROR + ": " + error);
            System.exit(1);
        }
    }
}
