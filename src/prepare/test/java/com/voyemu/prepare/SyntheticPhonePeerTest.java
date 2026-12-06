package com.voyemu.prepare;

import com.qinggan.bluetooth.internal.ivt8.SyntheticPhonePeer;

import java.util.Arrays;

public final class SyntheticPhonePeerTest {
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
        System.out.println("SyntheticPhonePeerTest PASS");
    }
}
