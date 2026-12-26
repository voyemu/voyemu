package com.voyemu.prepare;

import android.content.Context;

import com.qinggan.bluetooth.internal.ivt8.SyntheticPhonePeer;

import java.lang.reflect.Constructor;
import java.lang.reflect.Method;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Durable voyemu-phone-peer.json boundaries: closed schema, call_log key, 4096 byte extent. The
 * production configuration class is package-private in the consumer package, so the test drives it
 * reflectively and never widens the guest surface.
 */
public final class PeerConfigurationTest {
    private static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    private static final Path BASE = Path.of(System.getProperty("phone.peer.test.files"));

    private static Path directory() throws Exception {
        // Each run gets its own phone-private directory; the fixture context appends the
        // com.qinggan.bluetoothphone process directory itself.
        Path root =
                Files.createDirectories(
                        BASE.resolve("peer-configuration-" + System.nanoTime())
                                .resolve("com.qinggan.bluetoothphone"));

        System.setProperty("phone.peer.test.files", root.getParent().toString());

        return root;
    }

    private static Path stored() {
        // The fixture context keeps phone-private files in the phone process directory.
        return Path.of(
                System.getProperty("phone.peer.test.files"),
                "com.qinggan.bluetoothphone",
                "voyemu-phone-peer.json");
    }

    private static Object configuration() throws Exception {
        Class<?> type = Class.forName("com.qinggan.bluetooth.internal.ivt8.PeerConfiguration");
        Constructor<?> constructor = type.getDeclaredConstructor(Context.class);

        constructor.setAccessible(true);

        return constructor.newInstance(new Context());
    }

    private static void restore(Object configuration, SyntheticPhonePeer peer) throws Exception {
        Method method =
                configuration.getClass().getDeclaredMethod("restore", SyntheticPhonePeer.class);

        method.setAccessible(true);

        try {
            method.invoke(configuration, peer);
        } catch (java.lang.reflect.InvocationTargetException failure) {
            if (failure.getCause() instanceof RuntimeException runtime) {
                throw runtime;
            }

            throw failure;
        }
    }

    private static void configure(
            Object configuration, SyntheticPhonePeer peer, String name, List<?> contacts)
            throws Exception {
        Method method =
                configuration
                        .getClass()
                        .getDeclaredMethod(
                                "configure", SyntheticPhonePeer.class, String.class, List.class);

        method.setAccessible(true);
        method.invoke(configuration, peer, name, contacts);
    }

    private static void callLog(Object configuration, SyntheticPhonePeer peer, List<?> entries)
            throws Exception {
        Method method =
                configuration
                        .getClass()
                        .getDeclaredMethod("callLog", SyntheticPhonePeer.class, List.class);

        method.setAccessible(true);
        method.invoke(configuration, peer, entries);
    }

    private static void rejected(String text, String message) {
        try {
            directory();
            Files.write(stored(), text.getBytes(StandardCharsets.UTF_8));
            SyntheticPhonePeer peer = new SyntheticPhonePeer();
            restore(configuration(), peer);
            throw new AssertionError(message);
        } catch (AssertionError failure) {
            throw failure;
        } catch (Exception expected) {
            check(
                    expected instanceof IllegalStateException
                            && "PHONE_PEER_CONFIG_INVALID".equals(expected.getMessage()),
                    "closed invalid rejection");
        }
    }

    static List<SyntheticPhonePeer.Contact> contacts() {
        return Arrays.asList(
                new SyntheticPhonePeer.Contact("First Contact", "+10001"),
                new SyntheticPhonePeer.Contact("Second Contact", "10002"));
    }

    static List<SyntheticPhonePeer.CallLogEntry> entries(int count) {
        List<SyntheticPhonePeer.CallLogEntry> values = new ArrayList<>();

        for (int i = 0; i < count; i++) {
            values.add(
                    new SyntheticPhonePeer.CallLogEntry(
                            "+12345678901234567" + (i % 10),
                            (i % 3 == 0 ? 80 : i % 3 == 1 ? 81 : 82),
                            4102444800000L - i));
        }

        return values;
    }

    public static void main(String[] args) throws Exception {
        directory();

        // Without a file the peer has no contacts or call log.
        SyntheticPhonePeer peer = new SyntheticPhonePeer();
        Object configuration = configuration();

        restore(configuration, peer);
        check(peer.contacts().isEmpty() && peer.callLog().isEmpty(), "absent configuration");

        // A full call log of 16 wide entries stays inside the 4096 byte extent.
        configure(configuration, peer, "Test Phone", contacts());
        List<SyntheticPhonePeer.CallLogEntry> sixteen = entries(16);

        callLog(configuration, peer, sixteen);
        check(peer.callLog().size() == 16, "sixteen durable entries");

        byte[] stored = Files.readAllBytes(stored());

        check(stored.length <= 4096, "4096 byte extent with 16 entries");

        SyntheticPhonePeer reloaded = new SyntheticPhonePeer();

        restore(configuration(), reloaded);
        check(
                reloaded.callLog().size() == 16
                        && reloaded.callLog().get(0).number.equals(sixteen.get(0).number)
                        && reloaded.callLog().get(0).direction == 80
                        && reloaded.callLog().get(0).dateEpochMs == 4102444800000L,
                "sixteen entry round trip");

        // configure keeps the durable call log; call_log keeps the durable contacts.
        configure(configuration, reloaded, "Renamed", contacts());
        check(reloaded.callLog().size() == 16, "configure preserves the call log");

        callLog(configuration, reloaded, new ArrayList<>());
        check(reloaded.callLog().isEmpty(), "empty call log clears");

        SyntheticPhonePeer cleared = new SyntheticPhonePeer();

        restore(configuration(), cleared);
        check(cleared.callLog().isEmpty() && cleared.contacts().size() == 2, "cleared round trip");

        // A pre-call_log beta file is refused instead of silently cleared.
        String keptContacts =
                "\"contacts\":[{\"name\":\"First\",\"number\":\"+10001\"},"
                        + "{\"name\":\"Second\",\"number\":\"10002\"}]";

        rejected("{\"schema\":1,\"peer_name\":\"Test\"," + keptContacts + "}", "beta file");
        rejected("{\"schema\":1,\"peer_name\":\"Test\",\"contacts\":[]}", "missing entries");

        rejected(
                "{\"schema\":1,\"peer_name\":\"Test\","
                        + keptContacts
                        + ",\"call_log\":[],\"extra\":1}",
                "extra key");
        rejected(
                "{\"schema\":1,\"peer_name\":\"Test\","
                        + keptContacts
                        + ",\"call_log\":[{\"number\":\"+10001\",\"direction\":\"vcard\","
                        + "\"date_epoch_ms\":0}]}",
                "open direction");

        rejected(
                "{\"schema\":1,\"peer_name\":\"Test\","
                        + keptContacts
                        + ",\"call_log\":[{\"number\":\"+10001\",\"direction\":\"missed\"}]}",
                "partial entry");

        StringBuilder seventeen =
                new StringBuilder(
                        "{\"schema\":1,\"peer_name\":\"Test\"," + keptContacts + ",\"call_log\":[");

        for (int i = 0; i < 17; i++) {
            seventeen.append(
                    "{\"number\":\"+10001\",\"direction\":\"missed\",\"date_epoch_ms\":1},");
        }

        seventeen.setLength(seventeen.length() - 1);
        seventeen.append("]}");
        rejected(seventeen.toString(), "seventeen entries");

        // An oversized file never loads; the extent check fires before any parse.
        Path oversized = stored();
        byte[] big =
                ("{\"schema\":1,\"peer_name\":\"Test\"," + keptContacts + ",\"call_log\":[")
                        .getBytes(StandardCharsets.UTF_8);

        while (big.length <= 4096) {
            big = Arrays.copyOf(big, Math.min(big.length * 2, 8192));
        }

        Files.write(oversized, big);
        check(big.length > 4096, "oversized fixture");

        try {
            SyntheticPhonePeer over = new SyntheticPhonePeer();
            restore(configuration(), over);
            throw new AssertionError("oversized file accepted");
        } catch (IllegalStateException expected) {
            check("PHONE_PEER_CONFIG_INVALID".equals(expected.getMessage()), "extent rejection");
        }

        System.out.println("PeerConfigurationTest PASS");
    }
}
