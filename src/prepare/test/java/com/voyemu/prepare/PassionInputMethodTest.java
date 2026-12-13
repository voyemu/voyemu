package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.Map;

public final class PassionInputMethodTest {
    public static void main(String[] args) throws Exception {
        Path lib = Files.createTempFile("ime", ".so");

        try {
            byte[] binary = new byte[64];
            binary[0] = 127;
            binary[1] = 'E';
            binary[2] = 'L';
            binary[3] = 'F';
            binary[4] = 1;
            binary[5] = 1;
            binary[18] = 40;
            Files.write(lib, binary);
            var inputs = Map.of("original:PinyinDecoder", lib, "original:HandwritingEngine", lib);
            String pin = FilesSupport.hash(lib);
            var entries = new HashMap<String, byte[]>();
            PassionInputMethodGuard.libraries(entries, inputs, key -> pin, false);

            if (!entries.isEmpty()) {
                throw new AssertionError("Validation modified the APK");
            }

            reject(entries, Map.of("original:PinyinDecoder", lib), pin);
            reject(entries, inputs, "0".repeat(64));
            binary[18] = 3;
            Files.write(lib, binary);
            reject(entries, inputs, FilesSupport.hash(lib));
            binary[18] = 40;
            Files.write(lib, binary);
            PassionInputMethodGuard.libraries(entries, inputs, key -> pin, true);

            for (String name : new String[] {"libjni_pinyinime.so", "libdwEngineHw.so"}) {
                if (!java.util.Arrays.equals(binary, entries.get("lib/armeabi-v7a/" + name))) {
                    throw new AssertionError("Missing or altered input method library");
                }
            }
        } finally {
            Files.deleteIfExists(lib);
        }
    }

    private static void reject(Map<String, byte[]> entries, Map<String, Path> inputs, String pin)
            throws Exception {
        try {
            PassionInputMethodGuard.libraries(entries, inputs, key -> pin, true);
            throw new AssertionError("Invalid input method libraries accepted");
        } catch (Failure expected) {
            if (!entries.isEmpty()) {
                throw new AssertionError("Partially installed input method");
            }
        }
    }
}
