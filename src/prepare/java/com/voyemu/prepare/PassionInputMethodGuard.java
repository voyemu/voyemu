package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.Map;
import java.util.function.Function;

/** Expose the car's external ARM32 libraries to the package ABI scan on a translated guest. */
final class PassionInputMethodGuard {
    static final String NAME = "passion-api30-input-method";
    private static final Map<String, String> LIBRARIES =
            Map.of(
                    "original:PinyinDecoder", "libjni_pinyinime.so",
                    "original:HandwritingEngine", "libdwEngineHw.so");

    private PassionInputMethodGuard() {}

    static void libraries(
            Map<String, byte[]> entries,
            Map<String, Path> inputs,
            Function<String, String> pin,
            boolean apply)
            throws Exception {
        Failure.require(
                inputs.keySet().equals(LIBRARIES.keySet())
                        && entries.keySet().stream().noneMatch(entry -> entry.startsWith("lib/")),
                "PASSION_IME_LIBRARIES",
                "Expected both external input method libraries and an APK without bundled"
                        + " libraries",
                3);
        var verified = new HashMap<String, byte[]>();

        for (var item : LIBRARIES.entrySet()) {
            var path = inputs.get(item.getKey());
            Artifacts.elf(path, "armeabi-v7a");
            byte[] data = Files.readAllBytes(path);
            Failure.require(
                    NativeCore.hash(data).equals(pin.apply(item.getKey())),
                    "PASSION_IME_LIBRARIES",
                    "Input method library changed: " + item.getValue(),
                    3);
            verified.put("lib/armeabi-v7a/" + item.getValue(), data);
        }

        if (apply) {
            entries.putAll(verified);
        }
    }
}
