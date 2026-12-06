package com.voyemu.prepare;

import com.android.apksig.ApkVerifier;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Enumeration;
import java.util.Map;
import java.util.TreeMap;
import java.util.zip.ZipEntry;
import java.util.zip.ZipFile;

/**
 * Signs the APKs of a machine system base whose only signer is the platform certificate of the
 * vehicle with the platform signing pair of the prepared APKs, so the base and the APKs that
 * preparation patches share one platform signer. Every entry except the JAR signature files keeps
 * its bytes; APKs of other signers stay out.
 */
final class SystemBaseSigning {
    // The directory artifact of the signed APKs; the launcher installs it into the base copy.
    static final String ARTIFACT = "system-base:signed";

    private SystemBaseSigning() {}

    /**
     * Writes the signed APKs below output by their path inside the system image, such as
     * output/system/framework/framework-res.apk, and returns output. apks maps guest paths such as
     * /system/framework/framework-res.apk to the extracted APKs. Fails with SYSTEM_BASE_SIGNING
     * unless framework-res.apk is among the APKs of the vehicle signer.
     */
    static Path sign(
            Map<String, Path> apks,
            String certificateSha256,
            Path output,
            byte[] key,
            byte[] certificate,
            int api)
            throws Exception {
        Failure.require(
                certificateSha256.matches("[a-f0-9]{64}"),
                "SYSTEM_BASE_SIGNING",
                "Platform certificate SHA-256 of the vehicle required",
                3);
        Files.createDirectories(output);
        boolean framework = false;

        for (var entry : new TreeMap<>(apks).entrySet()) {
            String guest = entry.getKey();
            Failure.require(
                    guest.startsWith("/system/") && guest.endsWith(".apk"),
                    "SYSTEM_BASE_SIGNING",
                    "System base APK path required",
                    3);

            if (!vehicleSigned(entry.getValue(), certificateSha256, api)) {
                continue;
            }

            Path target = Storage.confined(output, guest.substring(1));
            Files.createDirectories(target.getParent());
            DexOperations.sign(entry.getValue(), target, key, certificate, api);
            requireSameContent(entry.getValue(), target);
            framework |= guest.equals("/system/framework/framework-res.apk");
        }

        Failure.require(
                framework,
                "SYSTEM_BASE_SIGNING",
                "framework-res.apk of the system base is not signed by the declared certificate",
                3);

        return output;
    }

    // An APK that verifies for the guest API with exactly the declared signer.
    static boolean vehicleSigned(Path apk, String certificateSha256, int api) throws Exception {
        var result =
                new ApkVerifier.Builder(apk.toFile())
                        .setMinCheckedPlatformVersion(api)
                        .setMaxCheckedPlatformVersion(api)
                        .build()
                        .verify();

        return result.isVerified()
                && result.getSignerCertificates().size() == 1
                && NativeCore.hash(result.getSignerCertificates().get(0).getEncoded())
                        .equals(certificateSha256);
    }

    // The signed APK holds every entry of the original with the same name, method, CRC and sizes,
    // and adds nothing but JAR signature files.
    static void requireSameContent(Path original, Path signed) throws IOException {
        Map<String, ZipEntry> before = entries(original), after = entries(signed);

        before.keySet().removeIf(DexOperations::signatureEntry);
        after.keySet().removeIf(DexOperations::signatureEntry);
        boolean same = before.keySet().equals(after.keySet());

        for (var entry : before.entrySet()) {
            ZipEntry other = after.get(entry.getKey());
            same &=
                    other != null
                            && other.getMethod() == entry.getValue().getMethod()
                            && other.getCrc() == entry.getValue().getCrc()
                            && other.getSize() == entry.getValue().getSize()
                            && other.getCompressedSize() == entry.getValue().getCompressedSize();
        }

        Failure.require(
                same, "SYSTEM_BASE_SIGNING", "Signing changed an entry of a system base APK", 5);
    }

    private static Map<String, ZipEntry> entries(Path apk) throws IOException {
        Map<String, ZipEntry> result = new TreeMap<>();

        try (var zip = new ZipFile(apk.toFile())) {
            Enumeration<? extends ZipEntry> all = zip.entries();

            while (all.hasMoreElements()) {
                ZipEntry entry = all.nextElement();
                result.put(entry.getName(), entry);
            }
        }

        return result;
    }
}
