package com.qinggan.canbus.service;

import android.content.Context;

import java.nio.channels.SocketChannel;

/** Exercises the actual binder's journal window without opening a connection. */
public final class IpkHistoryTest {
    private static final String CHALLENGE = "0123456789abcdef0123456789abcdef";
    private static final String QUERY =
            "{\"schema\":1,\"navigation\":true,\"stream_v1\":\"" + CHALLENGE + "\"}";

    private static void reject(CanBusStubService service, String query, String reason)
            throws Exception {
        try {
            service.ipkHistory(query);
            throw new AssertionError("bad query accepted");
        } catch (IllegalArgumentException expected) {
            if (!expected.getMessage().equals(reason)) {
                throw expected;
            }
        }
    }

    private static void generation(IpkLink link, long value) {
        try {
            var field = IpkLink.class.getDeclaredField("generation");
            field.setAccessible(true);
            field.setLong(link, value);
        } catch (ReflectiveOperationException failure) {
            throw new AssertionError(failure);
        }
    }

    public static void main(String[] args) throws Exception {
        var service = new CanBusStubService(new Context(), new BaseCanBusComponent());
        var link = service.ipk().link();
        var badCursor =
                QUERY.replace(
                        "\"schema\":1",
                        "\"schema\":1,\"cursor\":{\"source_instance\":\"other\",\"after_seq\":\"01\"}");

        reject(service, badCursor.replace(CHALLENGE, "bad"), "invalid stream challenge");
        reject(service, badCursor, "invalid IPK history cursor");
        reject(service, QUERY.replace("\"navigation\":true,", ""), "unknown IPK history argument");

        if (service.ipkHistory("{\"schema\":1}").has("stream_v1")) {
            throw new AssertionError("unexpected proof without challenge");
        }

        try (var channel = SocketChannel.open()) {
            var field = IpkLink.class.getDeclaredField("channel");
            field.setAccessible(true);
            field.set(link, channel);
            generation(link, 1);
            var stable = service.ipkHistory(QUERY).getJSONArray("stream_v1");

            if (stable.length() != 2 || !CHALLENGE.equals(stable.getString(0))) {
                throw new AssertionError("stable window lost its witness slot");
            }

            link.navigationLocal =
                    () -> {
                        if (Thread.holdsLock(link)) {
                            throw new AssertionError("navigation view under journal lock");
                        }

                        generation(link, 2);

                        return "";
                    };
            var changed = service.ipkHistory(QUERY).getJSONArray("stream_v1");

            if (link.connection() != 2
                    || changed.length() != 1
                    || !CHALLENGE.equals(changed.getString(0))) {
                throw new AssertionError("proof escaped its connection");
            }
        }
    }
}
