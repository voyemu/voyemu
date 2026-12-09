package com.voyemu.prepare;

import org.jf.dexlib2.DexFileFactory;
import org.jf.dexlib2.Opcodes;

import java.nio.file.Path;
import java.util.List;
import java.util.Set;

public class StockStatusBarAndroidDexTest {
    public static void main(String[] a) throws Exception {
        Path source = Path.of(a[0]);
        Path output =
                DexOperations.javaDex(
                        source,
                        null,
                        List.of(),
                        Path.of(a[1]),
                        Path.of(a[2]),
                        30,
                        source.resolve("compile-only"));
        var names =
                NativeCore.classes(
                        DexFileFactory.loadDexFile(
                                output.resolve("classes.dex").toFile(), Opcodes.forApi(30)));

        if (!names.equals(
                Set.of(StockStatusBarGuard.ROUTER, StockStatusBarGuard.NAVIGATION_ROUTER))) {
            throw new AssertionError("Only own helper classes allowed");
        }

        System.out.println(
                "Actual Android classpath + D8: own helper DEX without declarations PASS");
    }
}
