package com.qinggan.os;

import java.nio.file.Files;
import java.nio.file.Path;

/** Exercises the MiniRecovery JNI exports of a machine with one system slot. */
public final class MiniRecoveryNativeTest {
    private static void need(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    public static void main(String[] args) throws Exception {
        BackLightNative.load(args[0]);
        Path version = Path.of(System.getenv("VOYEMU_TEST_SYSTEM_VERSION"));

        need(
                MiniRecoveryNative.getSystemVersion(0).equals("CS.01.20260106000000.rc1.user")
                        && MiniRecoveryNative.getSystemVersion(1)
                                .equals("CS.01.20260106000000.rc1.user"),
                "both slots must report the installed version");
        need(
                MiniRecoveryNative.getSystemVersion(2).isEmpty()
                        && MiniRecoveryNative.getSystemVersion(-1).isEmpty(),
                "unknown slot reported a version");
        need(MiniRecoveryNative.getBootSystem() == 0, "the machine boots slot A");
        need(
                MiniRecoveryNative.setBootSystem(1) < 0
                        && MiniRecoveryNative.minirecoverysync() < 0
                        && MiniRecoveryNative.installOtaPackage("/udisk/update/update.zip") < 0
                        && MiniRecoveryNative.setRecoveryCmd("--wipe_data", 11) < 0,
                "slot, OTA and recovery requests must fail");
        need(MiniRecoveryNative.getBootSystem() == 0, "a failed switch changed the boot slot");
        Files.delete(version);
        need(MiniRecoveryNative.getSystemVersion(0).isEmpty(), "missing version file read");
        System.out.println("MiniRecovery JNI: one slot, version, refused requests PASS");
    }
}
