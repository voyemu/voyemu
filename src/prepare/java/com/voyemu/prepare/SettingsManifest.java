package com.voyemu.prepare;

import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Path;
import java.util.Map;

/** Exact typed versionCode1 -> 2 so SYSTEM supersedes the previously preserved DATA1 APK. */
final class SettingsManifest {
    private static final int VERSION_CODE = 0x0101021b;
    private static final int TYPE_INT_DEC = 0x10;

    static void validate(Map<String, Object> constants, int api, Path original, byte[] manifest)
            throws Exception {
        Failure.require(
                api == 30
                        && StepConstants.admits(constants, FilesSupport.hash(original))
                        && manifest != null,
                "SETTINGS_MANIFEST",
                "Exact Free A11 Setting versionCode1 manifest required",
                3);
        int data = versionCode(manifest);
        Failure.require(
                data > 0
                        && manifest[data - 1] == TYPE_INT_DEC
                        && buffer(manifest).getInt(data) == 1,
                "SETTINGS_MANIFEST",
                "Exact Free A11 Setting versionCode1 manifest required",
                3);
    }

    // The framework libraries step adds uses-library elements only; the manifest element and its
    // versionCode stay as in the original.
    static void validateOriginal(
            Map<String, Object> constants, int api, Path original, byte[] manifest)
            throws Exception {
        validate(constants, api, original, manifest);
    }

    /** Offset of the typed data of android:versionCode in the first start element, or -1. */
    static int versionCode(byte[] manifest) {
        if (manifest.length < 8 || u16(manifest, 0) != 0x0003 || u16(manifest, 2) != 8) {
            return -1;
        }

        int end = Math.min(manifest.length, buffer(manifest).getInt(4));
        int[] ids = new int[0];

        for (int at = 8; at + 8 <= end; ) {
            int type = u16(manifest, at), size = buffer(manifest).getInt(at + 4);

            if (size < 8 || size > end - at) {
                return -1;
            }

            if (type == 0x0180) {
                ids = new int[(size - 8) / 4];

                for (int i = 0; i < ids.length; i++) {
                    ids[i] = buffer(manifest).getInt(at + 8 + i * 4);
                }
            }

            if (type == 0x0102) {
                return attribute(manifest, at, size, ids);
            }

            at += size;
        }

        return -1;
    }

    private static int attribute(byte[] manifest, int at, int size, int[] ids) {
        if (size < 36) {
            return -1;
        }

        int first = at + 16 + u16(manifest, at + 24),
                stride = u16(manifest, at + 26),
                count = u16(manifest, at + 28);

        if (stride != 20 || first + count * 20 > at + size) {
            return -1;
        }

        for (int i = 0; i < count; i++) {
            int attribute = first + i * 20, name = buffer(manifest).getInt(attribute + 4);

            if (name >= 0 && name < ids.length && ids[name] == VERSION_CODE) {
                return attribute + 16;
            }
        }

        return -1;
    }

    static byte[] apply(Map<String, Object> constants, int api, Path original, byte[] manifest)
            throws Exception {
        validate(constants, api, original, manifest);
        byte[] out = manifest.clone();
        buffer(out).putInt(versionCode(out), 2);

        return out;
    }

    private static ByteBuffer buffer(byte[] bytes) {
        return ByteBuffer.wrap(bytes).order(ByteOrder.LITTLE_ENDIAN);
    }

    private static int u16(byte[] bytes, int offset) {
        return Short.toUnsignedInt(buffer(bytes).getShort(offset));
    }
}
