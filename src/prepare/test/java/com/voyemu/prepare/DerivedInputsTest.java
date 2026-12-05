package com.voyemu.prepare;

import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Arrays;
import java.util.List;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;
import java.util.zip.ZipOutputStream;

public final class DerivedInputsTest {
    private DerivedInputsTest() {}

    private static String quoteArgument(String value) {
        return "\""
                + value.replace("\\", "\\\\")
                        .replace("\"", "\\\"")
                        .replace("\r", "\\r")
                        .replace("\n", "\\n")
                + "\"";
    }

    private static void run(Path input, Path output, String recipe, boolean accepted)
            throws Exception {
        Path log = output.resolveSibling(output.getFileName() + ".log");
        Path arguments = output.resolveSibling(output.getFileName() + ".args");

        // Let the Java launcher read the recipe without Windows command-line quote parsing.
        Files.write(
                arguments,
                List.of(
                        DerivedInputs.class.getName(),
                        quoteArgument(input.toString()),
                        quoteArgument(output.toString()),
                        quoteArgument(recipe)));
        int result =
                HostTestRunner.run(
                        new ProcessBuilder(
                                        HostTestRunner.jdkTool("java").toString(),
                                        "-cp",
                                        System.getProperty("java.class.path"),
                                        "@" + arguments)
                                .redirectErrorStream(true)
                                .redirectOutput(log.toFile()),
                        15);

        HostTestRunner.require((result == 0) == accepted, Files.readString(log));
    }

    private static void elf(Path work) throws Exception {
        byte[] source = new byte[128];

        source[0] = 0x7f;
        source[1] = 'E';
        source[2] = 'L';
        source[3] = 'F';
        source[4] = 2;
        source[5] = 1;
        source[18] = 62;
        byte[] name = "liblong-name.so\0".getBytes(StandardCharsets.US_ASCII);
        System.arraycopy(name, 0, source, 64, name.length);
        source[64 + name.length] = 0x42;
        Path input = Files.write(work.resolve("elf"), source);
        Path output = work.resolve("linked-elf");
        String recipe =
                """
                {"operation":"replaceElfString","from":"liblong-name.so","to":"libx.so"}
                """;
        run(input, output, recipe, true);
        byte[] expected = source.clone();
        byte[] replacement = "libx.so\0\0\0\0\0\0\0\0\0".getBytes(StandardCharsets.US_ASCII);
        System.arraycopy(replacement, 0, expected, 64, name.length);
        HostTestRunner.require(
                Arrays.equals(expected, Files.readAllBytes(output)), "Only the ELF string changes");
        HostTestRunner.require(Arrays.equals(source, Files.readAllBytes(input)), "ELF input kept");
        run(input, output, recipe, false);
        HostTestRunner.require(
                Arrays.equals(expected, Files.readAllBytes(output)), "Existing output kept");

        System.arraycopy(name, 0, source, 96, name.length);
        Path duplicate = Files.write(work.resolve("duplicate-elf"), source);
        Path rejected = work.resolve("rejected-elf");
        run(duplicate, rejected, recipe, false);
        HostTestRunner.require(!Files.exists(rejected), "Duplicate match produces no output");
    }

    private static void dex(Path work) throws Exception {
        byte[] dex = "dex\n035\0payload".getBytes(StandardCharsets.US_ASCII);
        Path input = work.resolve("base.apk");

        try (ZipOutputStream zip = new ZipOutputStream(Files.newOutputStream(input))) {
            for (String name : List.of("classes2.dex", "AndroidManifest.xml", "classes.dex")) {
                zip.putNextEntry(new ZipEntry(name));
                zip.write(dex);
                zip.closeEntry();
            }
        }

        String recipe =
                """
                {"operation":"packageDexLibrary","entries":["classes.dex","classes2.dex"]}
                """;
        Path first = work.resolve("first.jar"), second = work.resolve("second.jar");
        run(input, first, recipe, true);
        run(input, second, recipe, true);
        HostTestRunner.require(Files.mismatch(first, second) == -1, "DEX-only JAR is reproducible");

        try (ZipFile jar = new ZipFile(first.toFile())) {
            HostTestRunner.require(
                    jar.stream()
                            .map(ZipEntry::getName)
                            .toList()
                            .equals(List.of("classes.dex", "classes2.dex")),
                    "Only the DEX entries are included in numeric order");

            try (var bytes = jar.getInputStream(jar.getEntry("classes2.dex"))) {
                HostTestRunner.require(Arrays.equals(dex, bytes.readAllBytes()), "DEX bytes kept");
            }
        }

        Path rejected = work.resolve("rejected.jar");
        run(input, rejected, recipe.replace("classes2.dex", "classes3.dex"), false);
        HostTestRunner.require(!Files.exists(rejected), "Missing DEX produces no output");
    }

    private static void xml(Path work) throws Exception {
        String source = "<ports><port name='rear'><route/></port><port name='main'/></ports>";
        Path input = Files.writeString(work.resolve("ports.xml"), source);
        String recipe =
                """
                {"operation":"editXmlText","edits":[
                  {"from":"<port name='rear'>","through":"</port>","to":"","count":1},
                  {"from":"'main'","to":"'primary'","count":1}
                ]}
                """;
        Path output = work.resolve("projected.xml");

        run(input, output, recipe, true);
        HostTestRunner.require(
                Files.readString(output).equals("<ports><port name='primary'/></ports>"),
                "Remove only the selected element and rename the surviving port");
        HostTestRunner.require(Files.readString(input).equals(source), "XML input kept");
        Path rejected = work.resolve("rejected.xml");
        run(input, rejected, recipe.replace("</port>", "</missing>"), false);
        HostTestRunner.require(!Files.exists(rejected), "Missing end marker produces no output");
    }

    public static void main(String[] args) throws Exception {
        Path work = Files.createDirectory(Path.of(args[0]).resolve("arguments with spaces"));

        elf(work);
        dex(work);
        xml(work);
    }
}
