package com.qinggan.os;

final class MiniRecoveryNative {
    static native int getBootSystem();

    static native String getSystemVersion(int slot);

    static native int installOtaPackage(String path);

    static native int minirecoverysync();

    static native int setBootSystem(int slot);

    static native int setRecoveryCmd(String command, int length);
}
