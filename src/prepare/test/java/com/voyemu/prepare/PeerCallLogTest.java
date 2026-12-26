package com.voyemu.prepare;

import java.net.URL;
import java.net.URLClassLoader;
import java.nio.file.Path;

/**
 * Runs the 6.11 call log probe in the existing isolated Phone/consumer boundary; no OEM object
 * crosses a loader.
 */
public final class PeerCallLogTest {
    public static void main(String[] args) throws Exception {
        if (args.length != 4) {
            throw new IllegalArgumentException(
                    "611 compiled classes, boundary classes, 611 overlay, SDK ABI jar");
        }

        try (URLClassLoader boundary =
                        new URLClassLoader(
                                new URL[] {
                                    Path.of(args[2]).toUri().toURL(),
                                    Path.of(args[1]).toUri().toURL(),
                                    Path.of(args[3]).toUri().toURL()
                                },
                                ClassLoader.getPlatformClassLoader());
                URLClassLoader phone =
                        new URLClassLoader(
                                new URL[] {Path.of(args[0]).toUri().toURL()}, boundary)) {
            Class<?> probe = phone.loadClass("fixture.PhoneCallLogProbe");
            probe.getMethod("run").invoke(null);
        }

        System.out.println("PeerCallLogTest PASS");
    }
}
