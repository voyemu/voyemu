package com.voyemu.prepare;

import org.jf.dexlib2.dexbacked.OatFile;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;

public final class BootClasspathTest {
    public static void main(String[] args) throws Exception {
        Path root = Files.createDirectory(Path.of(args[0]).resolve("pairs"));
        Path arm = Files.createDirectory(root.resolve("arm64"));
        Path oat = Files.write(arm.resolve("boot.oat"), new byte[128]);
        Path vdex = Files.write(root.resolve("boot.vdex"), NativeCoreTest.fixture());
        var pins =
                Map.<String, Object>of(
                        "arm64/boot.oat",
                        FilesSupport.hash(oat),
                        "boot.vdex",
                        FilesSupport.hash(vdex));
        var pairs = new BootClasspath(root, pins);

        NativeCoreTest.rejected(() -> pairs.open("../boot.oat"), "INPUT_TREE_INVALID");
        NativeCoreTest.rejected(() -> pairs.open("boot-missing.oat"), "INPUT_TREE_INVALID");

        try {
            pairs.open("boot.oat");
            throw new AssertionError("accepted invalid OAT");
        } catch (OatFile.NotAnOatFileException expected) {
            // The paired, decoded VDEX cannot make a malformed OAT valid.
        }

        Files.write(vdex, new byte[12]);
        NativeCoreTest.rejected(() -> pairs.open("boot.oat"), "INPUT_SHA_MISMATCH");
        NativeCoreTest.rejected(
                () ->
                        new BootClasspath(
                                        root,
                                        Map.of(
                                                "arm64/boot.oat",
                                                FilesSupport.hash(oat),
                                                "boot.vdex",
                                                FilesSupport.hash(vdex)))
                                .open("boot.oat"),
                "FRAMEWORK_VDEX_INVALID");
        Files.write(arm.resolve("boot-bad.oat"), new byte[0]);
        NativeCoreTest.rejected(
                () ->
                        new BootClasspath(
                                root,
                                Map.of(
                                        "arm64/boot.oat",
                                        "a",
                                        "boot.vdex",
                                        "b",
                                        "arm64/boot-bad.oat",
                                        "c")),
                "INPUT_TREE_INVALID");
        Files.write(root.resolve("boot-bad.vdex"), new byte[0]);
        Files.write(
                Files.createDirectory(arm.resolve("duplicate")).resolve("boot.oat"), new byte[0]);
        NativeCoreTest.rejected(
                () ->
                        new BootClasspath(
                                root,
                                Map.of(
                                        "arm64/boot.oat",
                                        "a",
                                        "boot.vdex",
                                        "b",
                                        "arm64/boot-bad.oat",
                                        "c",
                                        "arm64/duplicate/boot.oat",
                                        "",
                                        "boot-bad.vdex",
                                        "")),
                "INPUT_TREE_INVALID");
        Files.createSymbolicLink(root.resolve("boot-link.vdex"), vdex);

        try {
            new BootClasspath(root, pins);
            throw new AssertionError("accepted symlink");
        } catch (Failure failure) {
            if (!failure.code.equals("INPUT_TREE_INVALID")) {
                throw failure;
            }
        }

        if (!BootClasspath.order(List.of("/x/boot-b.art", "boot.art", "boot-a.oat", "boot-b.oat"))
                .equals(List.of("boot.oat", "boot-b.oat", "boot-a.oat"))) {
            throw new AssertionError("dependency order");
        }

        for (String bad : List.of("../boot.art", "boot.vdex", "boot-%.art", "x\\boot.art")) {
            NativeCoreTest.rejected(() -> BootClasspath.order(List.of(bad)), "INPUT_TREE_INVALID");
        }

        System.out.println("Boot pair guards and dependency order passed");
    }
}
