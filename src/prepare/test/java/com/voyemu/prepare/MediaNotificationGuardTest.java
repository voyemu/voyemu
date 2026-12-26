package com.voyemu.prepare;

import org.jf.dexlib2.Opcode;
import org.jf.dexlib2.immutable.ImmutableClassDef;
import org.jf.dexlib2.immutable.ImmutableExceptionHandler;
import org.jf.dexlib2.immutable.ImmutableMethod;
import org.jf.dexlib2.immutable.ImmutableMethodImplementation;
import org.jf.dexlib2.immutable.ImmutableTryBlock;
import org.jf.dexlib2.immutable.instruction.ImmutableInstruction10x;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import java.util.zip.ZipFile;

public final class MediaNotificationGuardTest {

    interface Run {
        void run() throws Exception;
    }

    static void reject(Run r) throws Exception {
        boolean failed = false;

        try {
            r.run();
        } catch (Failure e) {
            failed = e.code.equals("MEDIA_NOTIFICATION_CONTRACT");
        }

        if (!failed) {
            throw new AssertionError("negative accepted");
        }
    }

    private static ImmutableClassDef fixture(ImmutableTryBlock... blocks) {
        var nop = new ImmutableInstruction10x(Opcode.NOP);
        var ret = new ImmutableInstruction10x(Opcode.RETURN_VOID);
        var body =
                new ImmutableMethodImplementation(
                        0, List.of(nop, nop, ret, nop, ret), List.of(blocks), List.of());
        var method = new ImmutableMethod("LTest;", "run", List.of(), "V", 9, null, null, body);

        return new ImmutableClassDef(
                "LTest;", 1, "Ljava/lang/Object;", null, null, null, null, List.of(method));
    }

    private static void checkTryHandlers() throws Exception {
        var handlers = List.of(new ImmutableExceptionHandler(null, 3));
        var split =
                fixture(
                        new ImmutableTryBlock(0, 1, handlers),
                        new ImmutableTryBlock(1, 1, handlers));
        var merged = fixture(new ImmutableTryBlock(0, 2, handlers));
        var changed =
                fixture(
                        new ImmutableTryBlock(
                                0, 2, List.of(new ImmutableExceptionHandler(null, 4))));

        if (!MediaNotificationGuard.sameClass(split, merged)) {
            throw new AssertionError("equivalent try merge rejected");
        }

        reject(() ->
                MediaNotificationGuard.require(MediaNotificationGuard.sameClass(split, changed)));
    }

    public static void main(String[] a) throws Exception {
        checkTryHandlers();
        Path profile = Path.of(a[0], "profiles", a[1]);
        Path step = profile.resolve("patches/api30-media-notification-actions.json");
        var constants = Json.obj(Json.object(Json.parse(Files.readString(step))), "constants");
        Path original = Path.of(a[2]);
        byte[] dex;

        try (var z = new ZipFile(original.toFile())) {
            dex = z.getInputStream(z.getEntry("classes2.dex")).readAllBytes();
        }

        byte[] out = MediaNotificationGuard.apply(constants, 30, "arm64-v8a", original, dex);
        checkActions(out);

        reject(() ->
                MediaNotificationGuard.validate(
                        Map.of(StepConstants.PINS, List.of("0".repeat(64))),
                        30,
                        "arm64-v8a",
                        original,
                        dex));
        reject(() -> MediaNotificationGuard.validate(constants, 29, "arm64-v8a", original, dex));
        reject(() -> MediaNotificationGuard.validate(constants, 30, "armeabi-v7a", original, dex));
        reject(() -> MediaNotificationGuard.validate(constants, 30, "arm64-v8a", original, null));
        reject(() -> MediaNotificationGuard.apply(constants, 30, "arm64-v8a", original, out));

        if (a.length == 5) {
            Path foreign = Path.of(a[4]);

            reject(() -> MediaNotificationGuard.apply(constants, 30, "arm64-v8a", foreign, dex));
        }

        Files.write(Path.of(a[3]), out);
        System.out.println(
                "PASS actual DEX serialize/full-class inverse; 8 flag/play-pause cases; "
                        + (a.length == 5 ? 7 : 6)
                        + " negatives; patchedDEX="
                        + NativeCore.hash(out));
    }

    private static void checkActions(byte[] out) throws Exception {
        var patched = MediaNotificationCrossVersionTest.method(out);

        for (int bits = 0; bits < 4; bits++) {
            for (boolean playing : new boolean[] {false, true}) {
                long actions =
                        ((bits & 1) != 0 ? 16 : 0) | ((bits & 2) != 0 ? 32 : 0) | 0x100000000L;
                var actual = new ArrayList<String>();

                if ((actions & 16) != 0) {
                    actual.add("previous");
                }

                actual.add(playing ? "pause" : "play");

                if ((actions & 32) != 0) {
                    actual.add("next");
                }

                int[] compact = MediaNotificationCrossVersionTest.compact(patched, actions);

                if (compact.length != actual.size()) {
                    throw new AssertionError("count");
                }

                for (int i = 0; i < compact.length; i++) {
                    if (compact[i] != i || compact[i] >= actual.size()) {
                        throw new AssertionError("index");
                    }
                }
            }
        }
    }
}
