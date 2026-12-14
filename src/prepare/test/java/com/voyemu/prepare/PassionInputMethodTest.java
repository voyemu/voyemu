package com.voyemu.prepare;

import org.w3c.dom.Element;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.Map;

import javax.xml.parsers.DocumentBuilderFactory;

public final class PassionInputMethodTest {
    public static void main(String[] args) throws Exception {
        verifyPassengerDisplayPolicy(Path.of("").toAbsolutePath());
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

    private static void verifyPassengerDisplayPolicy(Path root) throws Exception {
        String id = TestProfiles.declaring(root, PassionInputMethodGuard.NAME);
        Path policy = root.resolve("profiles").resolve(id).resolve("files/display_settings.xml");
        var factory = DocumentBuilderFactory.newInstance();

        factory.setFeature("http://apache.org/xml/features/disallow-doctype-decl", true);
        Element settings = factory.newDocumentBuilder().parse(policy.toFile()).getDocumentElement();
        var configs = settings.getElementsByTagName("config");
        var displays = settings.getElementsByTagName("display");

        if (!settings.getTagName().equals("display-settings")
                || configs.getLength() != 1
                || displays.getLength() != 1) {
            throw new AssertionError("Expected one display configuration and one IME override");
        }

        Element config = (Element) configs.item(0), display = (Element) displays.item(0);

        if (!config.getParentNode().isSameNode(settings)
                || !display.getParentNode().isSameNode(settings)
                || !config.getAttribute("identifier").equals("0")
                || !display.getAttribute("name")
                        .equals("virtual:com.android.emulator.multidisplay:1234562")
                || !display.getAttribute("shouldShowIme").equals("true")) {
            throw new AssertionError("Expected a local IME on the SDK passenger display");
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
