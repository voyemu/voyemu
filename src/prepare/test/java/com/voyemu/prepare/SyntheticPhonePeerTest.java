package com.voyemu.prepare;

import com.qinggan.bluetooth.internal.ivt8.SyntheticPhonePeer;

import java.util.Arrays;
import java.util.List;

public final class SyntheticPhonePeerTest {
    private static void mirror(SyntheticPhonePeer peer, Object... arguments) {
        try {
            // The peer keeps its mirror call and the grouped remote call package-private; the test
            // drives the consumer package boundaries without widening them.
            Class<?> remoteCall =
                    Class.forName(
                            "com.qinggan.bluetooth.internal.ivt8.SyntheticPhonePeer$RemoteCall");
            java.lang.reflect.Constructor<?> constructor =
                    remoteCall.getDeclaredConstructor(int.class, String.class, boolean.class);

            constructor.setAccessible(true);

            java.lang.reflect.Method method =
                    SyntheticPhonePeer.class.getDeclaredMethod(
                            "mirror",
                            String.class,
                            List.class,
                            boolean.class,
                            remoteCall,
                            long.class,
                            List.class);

            method.setAccessible(true);

            try {
                method.invoke(
                        peer,
                        arguments[0],
                        arguments[1],
                        arguments[2],
                        constructor.newInstance(arguments[3], arguments[4], arguments[5]),
                        arguments[6],
                        arguments[7]);
            } catch (java.lang.reflect.InvocationTargetException failure) {
                if (failure.getCause() instanceof RuntimeException runtime) {
                    throw runtime;
                }

                throw new AssertionError("mirror", failure);
            }
        } catch (ReflectiveOperationException failure) {
            throw new LinkageError("mirror", failure);
        }
    }

    private static void check(boolean value) {
        if (!value) {
            throw new AssertionError();
        }
    }

    private static void rejects(Runnable action) {
        try {
            action.run();
            throw new AssertionError("accepted invalid transition");
        } catch (IllegalArgumentException | IllegalStateException expected) {
            // The call must reject this input.
        }
    }

    public static void main(String[] args) {
        SyntheticPhonePeer p = new SyntheticPhonePeer();
        SyntheticPhonePeer.Contact first = new SyntheticPhonePeer.Contact("Имя Фамилия", "+10003");
        SyntheticPhonePeer.Contact second = new SyntheticPhonePeer.Contact("Second", "0004");

        check(p.contacts().isEmpty());
        check(p.callLog().isEmpty());
        rejects(() -> p.dial("+10001"));
        check(p.sequence() == 0 && p.outgoing().isEmpty());
        rejects(() -> p.configure("Test", Arrays.asList(first)));
        check(p.sequence() == 0);
        rejects(() -> new SyntheticPhonePeer.Contact("Имя", "12"));
        rejects(() -> new SyntheticPhonePeer.Contact("Имя", "+1-000"));
        rejects(() -> new SyntheticPhonePeer.Contact("Имя", "123456789012345678901"));
        rejects(() -> p.configure("Test", Arrays.asList(first, first)));
        rejects(() -> new SyntheticPhonePeer.Contact("Имя\tФамилия", "+10001"));
        rejects(() -> new SyntheticPhonePeer.Contact("\uD800", "+10001"));
        rejects(() ->
                new SyntheticPhonePeer.Contact(
                        new String(new char[65]).replace('\0', 'Ж'), "+10001"));
        p.connect();
        long sequence = p.sequence();
        rejects(() -> p.dial("1-0001"));
        rejects(() -> p.incoming("+"));
        check(p.sequence() == sequence && p.outgoing().isEmpty());
        rejects(p::connect);
        rejects(p::answer);
        rejects(p::hangup);
        rejects(() -> p.configure("Test", Arrays.asList(first, second)));
        check(p.sequence() == sequence);
        p.incoming("+10002");
        check(p.state() == 130 && !p.outgoingCall());
        sequence = p.sequence();
        rejects(() -> p.dial("+10001"));
        check(p.sequence() == sequence && p.outgoing().isEmpty());
        p.answer();
        check(p.state() == 128);
        p.hangup();
        check(p.state() == 131);
        p.dial("10001");
        check(p.number().equals("10001") && p.outgoing().get(0).equals("10001"));
        p.answer();
        check(p.state() == 128 && p.outgoingCall());
        p.disconnect();
        check(!p.connected() && p.state() == 131 && p.number().isEmpty());
        p.connect();
        check(p.contacts().isEmpty() && p.outgoing().size() == 1);

        for (int i = 0; i < 100; i++) {
            p.dial("+10001");
            p.hangup();
        }

        check(p.outgoing().size() == 32 && p.journal().size() == 64);
        p.disconnect();
        p.configure("Телефон", Arrays.asList(first, second));
        check(p.name().equals("Телефон") && p.contacts().get(0).name.equals("Имя Фамилия"));
        check(p.contacts().get(1).number.equals("0004"));

        p.outgoing().clear();
        check(p.outgoing().size() == 32);

        // Configured call log: a bounded replacement list with a journal marker.
        p.configureCallLog(
                Arrays.asList(
                        new SyntheticPhonePeer.CallLogEntry("+10005", 80, 0),
                        new SyntheticPhonePeer.CallLogEntry("1006", 81, 4102444800000L)));
        check(p.callLog().size() == 2 && p.callLog().get(0).number.equals("+10005"));
        check(p.callLog().get(0).direction == 80 && p.callLog().get(1).direction == 81);
        check(p.callLog().get(1).dateEpochMs == 4102444800000L);
        check(p.journal().get(p.journal().size() - 1).matches("[0-9]+:call_log"));
        rejects(() -> new SyntheticPhonePeer.CallLogEntry("+10001", 83, 0));
        rejects(() -> new SyntheticPhonePeer.CallLogEntry("+10001", 80, -1));
        rejects(() -> new SyntheticPhonePeer.CallLogEntry("+10001", 80, 4102444800001L));
        rejects(() -> new SyntheticPhonePeer.CallLogEntry("12", 80, 0));
        List<SyntheticPhonePeer.CallLogEntry> tooMany = new java.util.ArrayList<>();

        for (int i = 0; i < 17; i++) {
            tooMany.add(new SyntheticPhonePeer.CallLogEntry("+10001", 80, 0));
        }

        rejects(() -> p.configureCallLog(tooMany));
        rejects(() -> p.configureCallLog(null));
        List<SyntheticPhonePeer.CallLogEntry> withNull =
                new java.util.ArrayList<>(
                        Arrays.asList(new SyntheticPhonePeer.CallLogEntry("+10001", 80, 0)));
        withNull.add(null);
        rejects(() -> p.configureCallLog(withNull));
        check(p.callLog().size() == 2);

        p.connect();
        rejects(() -> p.configureCallLog(java.util.Collections.emptyList()));
        p.disconnect();

        // An empty entries list clears the configured call log without touching contacts.
        p.configureCallLog(java.util.Collections.emptyList());
        check(p.callLog().isEmpty() && p.contacts().size() == 2);
        check(p.journal().get(p.journal().size() - 1).matches("[0-9]+:call_log"));

        p.connect();
        check(p.callLog().isEmpty());

        // A mirrored snapshot replaces the call log alongside the other peer state.
        p.disconnect();
        mirror(
                p,
                "Телефон",
                Arrays.asList(first, second),
                false,
                131,
                "",
                false,
                p.sequence() + 1,
                Arrays.asList(new SyntheticPhonePeer.CallLogEntry("1007", 82, 1700000000000L)));
        check(p.callLog().size() == 1 && p.callLog().get(0).direction == 82);
        rejects(() ->
                mirror(
                        p,
                        "Телефон",
                        Arrays.asList(first, second),
                        false,
                        131,
                        "",
                        false,
                        p.sequence() + 1,
                        null));
        System.out.println("SyntheticPhonePeerTest PASS");
    }
}
