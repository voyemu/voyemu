package com.voyemu.prepare;

import com.android.apksig.ApkVerifier;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Map;
import java.util.TreeMap;

/**
 * Signs synthetic system base APKs: an APK of the vehicle signer gets the platform signer with the
 * same entries, an APK of another signer stays out, and a base whose framework-res.apk has another
 * signer fails.
 */
public final class SystemBaseSigningTest {
    public static void main(String[] args) throws Exception {
        if (args.length != 1) {
            throw new IllegalArgumentException("ROOT");
        }

        Path project = Path.of(args[0]).toRealPath();
        Path root =
                Files.createTempDirectory(
                        project.resolve(".local/build/tmp"), "system-base-signing-");

        try {
            Path vehicleKey = root.resolve("vehicle/key.pk8"),
                    vehicleCertificate = root.resolve("vehicle/cert.der"),
                    platformKey = root.resolve("platform/key.pk8"),
                    platformCertificate = root.resolve("platform/cert.der");
            Storage.directory(root.resolve("vehicle"));
            Storage.directory(root.resolve("platform"));
            SigningIntermediateTest.syntheticSigning(
                    root.resolve("vehicle"), vehicleKey, vehicleCertificate);
            SigningIntermediateTest.syntheticSigning(
                    root.resolve("platform"), platformKey, platformCertificate);
            String vehicle = NativeCore.hash(Files.readAllBytes(vehicleCertificate));
            String platform = NativeCore.hash(Files.readAllBytes(platformCertificate));
            Path own = SigningIntermediateTest.ownApk(project, root);
            Path framework =
                    DexOperations.sign(
                            own,
                            root.resolve("framework-res.apk"),
                            Files.readAllBytes(vehicleKey),
                            Files.readAllBytes(vehicleCertificate),
                            28);
            Path other =
                    DexOperations.sign(
                            own,
                            root.resolve("other.apk"),
                            Files.readAllBytes(platformKey),
                            Files.readAllBytes(platformCertificate),
                            28);
            Map<String, Path> apks = new TreeMap<>();
            apks.put("/system/framework/framework-res.apk", framework);
            apks.put("/system/app/Other/Other.apk", other);
            Path output =
                    SystemBaseSigning.sign(
                            apks,
                            vehicle,
                            root.resolve("signed"),
                            Files.readAllBytes(platformKey),
                            Files.readAllBytes(platformCertificate),
                            28);
            Path signed = output.resolve("system/framework/framework-res.apk");
            var verified =
                    new ApkVerifier.Builder(signed.toFile())
                            .setMinCheckedPlatformVersion(28)
                            .setMaxCheckedPlatformVersion(28)
                            .build()
                            .verify();
            check(
                    verified.isVerified()
                            && verified.getSignerCertificates().size() == 1
                            && NativeCore.hash(verified.getSignerCertificates().get(0).getEncoded())
                                    .equals(platform),
                    "framework-res.apk carries the platform signer");
            SystemBaseSigning.requireSameContent(framework, signed);
            check(
                    !Files.exists(output.resolve("system/app/Other/Other.apk")),
                    "APK of another signer stays out");
            check(
                    SystemBaseSigning.vehicleSigned(framework, vehicle, 28)
                            && !SystemBaseSigning.vehicleSigned(other, vehicle, 28),
                    "only the declared signer selects an APK");
            check(
                    rejected(() ->
                            SystemBaseSigning.sign(
                                    Map.of("/system/framework/framework-res.apk", other),
                                    vehicle,
                                    root.resolve("refused"),
                                    Files.readAllBytes(platformKey),
                                    Files.readAllBytes(platformCertificate),
                                    28)),
                    "framework-res.apk of another signer fails");
            Map<String, byte[]> changed = new TreeMap<>(NativeCore.entries(own));
            changed.put("assets/added.txt", new byte[] {1});
            Path added = root.resolve("added.apk");
            NativeCore.zip(added, changed, true);
            check(
                    rejected(() -> SystemBaseSigning.requireSameContent(own, added)),
                    "an added entry fails the content check");
            System.out.println("system base signing replaces only the declared signer");
        } finally {
            FilesSupport.removeOwnedTree(root);
        }
    }

    private interface Call {
        void run() throws Exception;
    }

    private static boolean rejected(Call call) {
        try {
            call.run();
        } catch (Exception error) {
            return true;
        }

        return false;
    }

    private static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }
}
