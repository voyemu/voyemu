package com.voyemu.prepare;

import org.jf.dexlib2.DexFileFactory;
import org.jf.dexlib2.Opcodes;

import java.net.URL;
import java.net.URLClassLoader;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Set;

import javax.tools.ToolProvider;

public class PassionStatusBarAndroidDexTest {
    public static void main(String[] a) throws Exception {
        Path output =
                DexOperations.javaDex(
                        Path.of(a[0]), null, List.of(), Path.of(a[1]), Path.of(a[2]), 30);
        var dex =
                DexFileFactory.loadDexFile(
                        output.resolve("classes.dex").toFile(), Opcodes.forApi(30));
        String dimension = "Lcom/voyemu/output/PassionThemeDimension;";
        var names = NativeCore.classes(dex);

        if (!names.equals(Set.of(PassionStatusBarGuard.ROUTER, dimension))) {
            throw new AssertionError(
                    "Only the expected status bar and theme dimension helpers are allowed");
        }

        var methods =
                dex.getClasses().stream()
                        .filter(c -> c.getType().equals(dimension))
                        .findFirst()
                        .orElseThrow()
                        .getDirectMethods();
        boolean found = false;

        for (var method : methods) {
            if (method.toString().equals(dimension + "->pixels(Landroid/content/Context;I)I")
                    && method.getAccessFlags() == 0x9
                    && method.getImplementation() != null) {
                found = true;
            }
        }

        if (!found) {
            throw new AssertionError("Settings button helper must accept a Context and attribute");
        }

        verifyDimension(Path.of(a[0]), output);
        System.out.println("Actual helper DEX and literal, referenced and missing dimensions PASS");
    }

    private static void verifyDimension(Path source, Path output) throws Exception {
        Path context = output.resolve("Context.java");
        Path array = output.resolve("TypedArray.java");
        Path scenario = output.resolve("DimensionScenario.java");

        Files.writeString(
                context,
                """
                package android.content;
                import android.content.res.TypedArray;
                public class Context {
                    public final TypedArray values = new TypedArray();
                    public TypedArray obtainStyledAttributes(int[] attributes) {
                        if (attributes.length != 1 || attributes[0] != 0x01010571) {
                            throw new AssertionError("Wrong theme attribute");
                        }
                        return values;
                    }
                }
                """);
        Files.writeString(
                array,
                """
                package android.content.res;
                public class TypedArray {
                    public Integer pixels;
                    public boolean recycled;
                    public int getDimensionPixelSize(int index, int fallback) {
                        if (recycled) throw new IllegalStateException("TypedArray already recycled");
                        if (index != 0 || fallback != 0) throw new AssertionError("Wrong lookup");
                        return pixels == null ? fallback : pixels;
                    }
                    public void recycle() { recycled = true; }
                }
                """);
        Files.writeString(
                scenario,
                """
                import android.content.Context;
                import com.voyemu.output.PassionThemeDimension;
                public class DimensionScenario {
                    public static void verify() {
                        check(0, 0);
                        check(2, 2);
                        check(null, 0);
                    }
                    private static void check(Integer input, int expected) {
                        var context = new Context();
                        context.values.pixels = input;
                        if (PassionThemeDimension.pixels(context, 0x01010571) != expected
                                || !context.values.recycled) {
                            throw new AssertionError("Incorrect theme dimension or unrecycled TypedArray");
                        }
                    }
                }
                """);
        Path classes = Files.createDirectory(output.resolve("dimension-classes"));
        Path helper = source.resolve("com/voyemu/output/PassionThemeDimension.java");

        if (ToolProvider.getSystemJavaCompiler()
                        .run(
                                null,
                                null,
                                null,
                                "-d",
                                classes.toString(),
                                context.toString(),
                                array.toString(),
                                scenario.toString(),
                                helper.toString())
                != 0) {
            throw new AssertionError("Cannot compile actual theme dimension helper");
        }

        try (var loader = new URLClassLoader(new URL[] {classes.toUri().toURL()}, null)) {
            loader.loadClass("DimensionScenario").getMethod("verify").invoke(null);
        }
    }
}
