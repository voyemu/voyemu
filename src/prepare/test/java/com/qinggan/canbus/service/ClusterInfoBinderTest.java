package com.qinggan.canbus.service;

import android.os.Binder;
import android.os.Bundle;
import android.os.Parcel;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

/**
 * Transactions 3..5, 8..12 and 22 of qg.cluster.service, written as the OEM QGAPI proxy writes
 * them, reach the IPK link; cluster presentation requests reach the subscribers as
 * setPresentationState.
 */
public final class ClusterInfoBinderTest {
    static void check(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }

    static Parcel arg() {
        Parcel p = Parcel.obtain();

        p.writeInterfaceToken(ClusterThemeBinder.DESCRIPTOR);

        return p;
    }

    /** writeParcelable of a QGAPI enum: creator name, ordinal and, for most enums, its value. */
    static void parcelEnum(Parcel p, int ordinal, boolean value) {
        p.writeString("com.qinggan.cluster.info.Enum");
        p.writeInt(ordinal);

        if (value) {
            p.writeInt(ordinal + 100);
        }
    }

    static Parcel media(int source, int state, String song, String artist) {
        Parcel p = arg();

        p.writeInt(1);
        parcelEnum(p, source, true);
        parcelEnum(p, 1, true);
        p.writeFloat(101.7f);
        parcelEnum(p, state, true);
        p.writeString(song);
        p.writeString(artist);
        p.writeString(null);

        return p;
    }

    static Parcel phone(String number, String name, int duration, int state, int vehicle) {
        Parcel p = arg();

        p.writeInt(1);
        p.writeString(number);
        p.writeString(name);
        p.writeInt(duration);
        parcelEnum(p, state, true);
        p.writeString("device");
        p.writeInt(1);
        p.writeInt(vehicle);
        p.writeInt(80);
        p.writeInt(4);
        p.writeInt(0);

        return p;
    }

    static Parcel navi(int guide, int distance, String current, String turn, int icon) {
        Parcel p = arg();

        p.writeInt(1);
        parcelEnum(p, guide, false);
        parcelEnum(p, 1, false);
        parcelEnum(p, 2, true);

        for (int value : new int[] {11, 12, 13}) {
            p.writeInt(value);
        }

        p.writeInt(distance);
        p.writeInt(60);
        p.writeInt(0);
        p.writeString(current);
        p.writeString(turn);
        p.writeInt(1);
        p.writeString("angle");
        p.writeInt(0);
        p.writeInt(0);
        p.writeString("destination");
        p.writeInt(0);
        p.writeInt(icon);

        return p;
    }

    /**
     * The card map as Parcel.writeMap writes it after the interface token: per pair of card value
     * and menu position a VAL_PARCELABLE CardInfo (creator name, ordinal, value) and a VAL_INTEGER.
     */
    static Parcel cards(String descriptor, int... pairs) {
        Parcel p = Parcel.obtain();

        p.writeInterfaceToken(descriptor);
        p.writeInt(pairs.length / 2);

        for (int i = 0; i < pairs.length; i += 2) {
            p.writeInt(4);
            p.writeString("com.qinggan.cluster.CardInfo");
            p.writeInt(i / 2);
            p.writeInt(pairs[i]);
            p.writeInt(1);
            p.writeInt(pairs[i + 1]);
        }

        return p;
    }

    static List<Integer> commands(IpkLink link, int from) {
        List<Integer> result = new ArrayList<>();
        List<byte[][]> pending = link.pendingFrames();

        for (int i = from; i < pending.size(); i++) {
            for (byte[] frame : pending.get(i)) {
                result.add(frame[5] & 255);
            }
        }

        return result;
    }

    static void transact(ClusterThemeBinder binder, int code, Parcel data) throws Exception {
        Parcel reply = Parcel.obtain();

        check(binder.transact(code, data, reply, 0), "transaction " + code);
        reply.readException();
    }

    static final class Presentation extends Binder {
        final List<String> seen = Collections.synchronizedList(new ArrayList<>());
        DeathRecipient death;
        Runnable duringDispatch;
        boolean queued = true;

        @Override
        public void linkToDeath(DeathRecipient recipient, int flags) {
            death = recipient;
        }

        @Override
        protected boolean onTransact(int code, Parcel d, Parcel r, int flags) {
            if (code == 4) {
                return true;
            }

            check(code == 3 && flags == 1 && r == null, "oneway setPresentationState");
            d.enforceInterface(ClusterThemeBinder.CALLBACK);
            check("CONCERN_PRESENTATION".equals(d.readString()), "concern");
            seen.add(d.readString() + "=" + d.readInt());

            if (duringDispatch != null) {
                duringDispatch.run();
            }

            return queued;
        }
    }

    static void information() throws Exception {
        CanBusStubService canbus = new CanBusStubService();
        ClusterThemeBinder binder = new ClusterThemeBinder(canbus);

        canbus.binder = binder;
        IpkLink link = canbus.ipk().link();
        transact(binder, 8, media(9, 1, "Песня", "Автор"));
        check(commands(link, 0).equals(List.of(0x6e, 0x6e)), "USB media: " + commands(link, 0));
        byte[] song = link.pendingFrames().get(0)[0];
        check(song[6] == 2 && song[7] == 2 && song[8] == 3 && song[12] == 1, "USB bytes");
        transact(binder, 8, media(1, 2, null, null));
        byte[] fm = link.pendingFrames().get(1)[0];
        check(fm[5] == 0x6f && fm[6] == 1 && fm[12] == 2 && fm[13] == 5, "paused FM station");
        transact(binder, 9, phone("+79990000001", "Иван", 0, 1, 1));
        byte[] call = link.pendingFrames().get(2)[0];
        check(call[5] == 0x6a && call[6] == 2 && call[7] == 1 && call[12] == 1, "incoming call");
        transact(binder, 9, phone("+79990000001", "", 65, 5, 0));
        byte[][] talk = link.pendingFrames().get(3);
        check(talk.length == 2 && talk[0][12] == 2 && talk[1][17] == 65, "number and duration");
        transact(binder, 11, navi(7, 0, "Тверская", null, 0));
        check(commands(link, 4).equals(List.of(0x68, 0x77)), "roaming: " + commands(link, 4));
        transact(binder, 11, navi(5, 1260, null, "Арбат", 3));
        check(commands(link, 6).equals(List.of(0x77, 0x68)), "guidance: " + commands(link, 6));
        Parcel lanes = arg();
        lanes.writeInt(1);
        lanes.writeInt(1);
        Bundle ids = new Bundle();
        ids.put("0", 0x21);
        lanes.writeBundle(ids);
        transact(binder, 12, lanes);
        Parcel hide = arg();
        hide.writeInt(0);
        hide.writeInt(0);
        transact(binder, 12, hide);
        check(commands(link, 8).equals(List.of(0x76, 0x76)), "lanes shown and hidden");
        check(link.pendingFrames().get(8)[0][8] == 0x21, "lane id");
        Parcel calls = arg();
        calls.writeInt(1);
        calls.writeBundle(new Bundle());
        transact(binder, 10, calls);
        transact(binder, 8, media(6, 1, "x", null));
        Parcel empty = arg();
        empty.writeInt(0);
        transact(binder, 9, empty);
        check(
                link.pendingFrames().size() == 10,
                "call list, phone source and null info send nothing");
        Parcel ready = arg();
        ready.writeString("qg.car.cluster.MEDIA");
        ready.writeInt(1);
        transact(binder, 3, ready);
        Parcel request = arg();
        request.writeString("qg.car.cluster.NAVI_FULL");
        request.writeInt(1);
        transact(binder, 4, request);
        Parcel show = arg();
        show.writeString("qg.car.cluster.MEDIA_SMALL");
        transact(binder, 5, show);
        check(commands(link, 10).equals(List.of(0x61, 0x60, 0x61)), "readiness frames");
        check(link.pendingFrames().get(10)[0][10] == 2, "media ready");
        check(link.pendingFrames().get(12)[0][11] == 1, "media ready to show");
        transact(binder, 22, cards(ClusterThemeBinder.DESCRIPTOR, 10, 4, 7, 0, 3, 1, 9, 3));
        check(
                Arrays.equals(
                        link.pendingFrames().get(13)[0],
                        new byte[] {10, 16, 0, 0, 6, 0x75, 4, 7, 3, 9, 10, 0, 13}),
                "cluster cards in menu order");
    }

    static void show(ClusterThemeBinder binder, String category) throws Exception {
        Parcel data = arg();

        data.writeString(category);
        transact(binder, 5, data);
    }

    static void navigation(
            IpkLinkTest.Ivcd ivcd, IpkLink link, ClusterThemeBinder binder, Presentation callback)
            throws Exception {
        String full = "qg.car.cluster.NAVI_FULL", small = "qg.car.cluster.NAVI_SMALL";
        long connection = link.connection();
        long deadline = System.nanoTime() + 5_000_000_000L;

        show(binder, full);
        byte[] request = IpkLinkTest.reply(0x80, 1);
        request[2] = (byte) 255;
        request[8] = 4;
        ivcd.last().write(request);
        ivcd.last().write(IpkLinkTest.reply(0x80, 3)); // Invalid: must not replace seq8.
        ivcd.last().write(IpkLinkTest.reply(0x81, 1)); // Dispatch barrier.

        while (callback.seen.size() < 4 && System.nanoTime() < deadline) {
            Thread.sleep(10);
        }

        check(callback.seen.get(2).equals(full + "=1"), "navigation callback");
        show(binder, small);
        Binder.pid++;
        show(binder, full);
        Binder.pid--;
        show(binder, "qg.car.cluster.MEDIA_SMALL"); // Barrier: foreign PID sent nothing.
        show(binder, full);
        check(binder.confirmSurface(connection, 1, 255, full, 1, 1, 1), "first Surface");
        show(binder, full);

        while (ivcd.last().data().size() < 2 && System.nanoTime() < deadline) {
            Thread.sleep(10);
        }

        check(ivcd.last().data().get(0)[5] == 0x61, "foreign caller");
        check(Arrays.equals(ivcd.last().data().get(1), IpkFrames.readyToShow(full, 255)), "seq8");
        binder.navigation(full, 2, 0, connection);
        show(binder, full);
        binder.navigation(small, 1, 1, connection);
        show(binder, small);
        check(binder.confirmSurface(connection, 2, 1, small, 1, 2, 2), "small Surface");

        while (ivcd.last().data().size() < 3 && System.nanoTime() < deadline) {
            Thread.sleep(10);
        }

        check(Arrays.equals(ivcd.last().data().get(2), IpkFrames.readyToShow(small, 1)), "small");
        binder.navigation("qg.car.cluster.NVS", 1, 1, connection);
        show(binder, "qg.car.cluster.NVS"); // Reused seq8, even across views.
        Presentation other = new Presentation();
        Parcel register = arg();
        register.writeStrongBinder(other);
        transact(binder, 19, register);
        binder.navigation("qg.car.cluster.NAVI_AR", 1, 6, connection);
        show(binder, "qg.car.cluster.NAVI_AR"); // Ambiguous callbacks.
        other.death.binderDied();
        binder.navigation(full, 1, 2, connection);
        binder.navigation(full, 2, 3, connection);
        binder.navigation(full, 1, 4, connection);
        show(binder, full); // Late after reopen: no transaction identifier.
        binder.navigation(small, 1, 5, connection);
        callback.death.binderDied();
        show(binder, small);
        show(binder, "qg.car.cluster.MEDIA_SMALL");

        while (ivcd.last().data().size() < 4 && System.nanoTime() < deadline) {
            Thread.sleep(10);
        }

        check(
                ivcd.last().data().size() == 4 && ivcd.last().data().get(3)[5] == 0x61,
                "no late, duplicate, ambiguous or dead subscriber reply");
        Binder.pid++;
        register = arg();
        register.writeStrongBinder(new Presentation());
        transact(binder, 19, register);
        binder.navigation(small, 1, 7, connection);
        show(binder, small);
        ivcd.last().socket.close();

        while ((link.connection() <= connection || ivcd.connections.size() < 2)
                && System.nanoTime() < deadline) {
            Thread.sleep(10);
        }

        check(link.connection() > connection, "new IVC connection");
        check(
                !binder.confirmSurface(connection, 7, 7, small, 3, 5, 10),
                "stale proof after reconnect");
        show(binder, small);
        show(binder, "qg.car.cluster.MEDIA_SMALL");

        while (ivcd.last().data().isEmpty() && System.nanoTime() < deadline) {
            Thread.sleep(10);
        }

        check(ivcd.last().data().get(0)[5] == 0x61, "old IVC epoch");
        Binder.pid--;
    }

    /** Byte position of the first pixel: after the ASCII header line of a navigation frame. */
    static int frameBytes(java.io.ByteArrayOutputStream frame) {
        String text = frame.toString(java.nio.charset.StandardCharsets.US_ASCII);
        int end = text.indexOf('\n');

        check(end > 0, "frame header");

        return end + 1;
    }

    /** Space-separated ASCII header field of a navigation frame. */
    static String frameField(java.io.ByteArrayOutputStream frame, int index) {
        String text = frame.toString(java.nio.charset.StandardCharsets.US_ASCII);
        String[] fields = text.substring(0, text.indexOf('\n')).split(" ");

        check(index < fields.length, "frame header field " + index);

        return fields[index];
    }

    private static void awaitFrames(IpkLinkTest.Ivcd ivcd, int count) throws Exception {
        long deadline = System.nanoTime() + 5_000_000_000L;

        while (ivcd.last().data().size() < count && System.nanoTime() < deadline) {
            Thread.sleep(10);
        }

        check(ivcd.last().data().size() == count, "frame count " + count);
    }

    static void cancellation(IpkLink link) throws Exception {
        // A zero-byte write forces a retry. Cancellation must still win before byte one.
        class Attempt implements IpkLink.GuardedReceipt, java.nio.channels.WritableByteChannel {
            final Object lock = new Object();
            boolean active = true;
            int attempts;

            public Object guard() {
                return lock;
            }

            public boolean current(long generation) {
                check(Thread.holdsLock(lock), "unguarded current");

                return active && generation != 0;
            }

            public int write(java.nio.ByteBuffer bytes) {
                check(Thread.holdsLock(lock), "cancellation gap before first byte");
                attempts++;

                return 0;
            }

            public boolean isOpen() {
                return active;
            }

            public void close() {
                synchronized (lock) {
                    active = false;
                }
            }

            public void completed(
                    long seq,
                    boolean sent,
                    IpkLink.Stage stage,
                    IpkLink.Reason reason,
                    IpkLink.IoClass io) {
                throw new AssertionError("unexpected receipt");
            }
        }
        Attempt attempt = new Attempt();
        java.nio.ByteBuffer frame = java.nio.ByteBuffer.allocate(10);
        check(link.writeStep(attempt, frame, attempt) == 0, "would block");
        attempt.close();
        check(
                link.writeStep(attempt, frame, attempt) < 0 && attempt.attempts == 1,
                "cancel between validation and first byte");
    }

    static void reopen() throws Exception {
        try (IpkLinkTest.Ivcd ivcd = new IpkLinkTest.Ivcd()) {
            CanBusStubService canbus = new CanBusStubService();
            IpkLink link = new IpkLink(ivcd.address(), 100, 400, 50, 200);
            canbus.ipk = new IpkInfoSync(link);
            ClusterThemeBinder binder = new ClusterThemeBinder(canbus);
            binder.install(new ClusterTheme.Projection(new android.content.Context(), "2x2"));
            Presentation callback = new Presentation();
            Parcel register = arg();
            register.writeStrongBinder(callback);
            transact(binder, 19, register);
            link.start();

            try {
                long deadline = System.nanoTime() + 5_000_000_000L;

                while ((ivcd.connections.isEmpty() || link.connection() == 0)
                        && System.nanoTime() < deadline) {
                    Thread.sleep(10);
                }

                long ivc = link.connection();
                String full = "qg.car.cluster.NAVI_FULL";
                callback.duringDispatch =
                        () -> {
                            try {
                                show(binder, full);
                                check(link.pendingFrames().isEmpty(), "must await callback result");
                            } catch (Exception e) {
                                throw new AssertionError(e);
                            }
                        };
                binder.navigation(full, 1, 40, ivc);
                callback.duringDispatch = null;
                check(
                        link.navigationEvents().stream()
                                .anyMatch(e -> e.contains("txn5 observation=1")),
                        "fast txn5 before transact returns");
                check(
                        binder.confirmSurface(ivc, 1, 40, full, 1, 1, 10),
                        "first verified attachment");
                awaitFrames(ivcd, 1);
                check(
                        Arrays.equals(ivcd.last().data().get(0), IpkFrames.readyToShow(full, 40)),
                        "A");
                binder.navigation(full, 2, 41, ivc);
                binder.navigation(full, 1, 42, ivc);
                show(binder, full); // Delayed duplicate from A, now observation 2.
                check(!binder.confirmSurface(ivc, 1, 40, full, 1, 1, 11), "old show");
                show(binder, "qg.car.cluster.MEDIA_SMALL"); // A FIFO barrier on the same IVC.
                awaitFrames(ivcd, 2);
                check(ivcd.last().data().get(1)[5] == 0x61, "late txn5 cannot answer B");
                show(binder, full); // Independent observer correlates observation 3 with B.
                check(!binder.confirmSurface(ivc, 2, 42, full, 1, 2, 12), "old observation");
                check(!binder.confirmSurface(ivc, 2, 42, full, 2, 3, 12), "wrong registration");
                check(binder.confirmSurface(ivc, 2, 42, full, 1, 3, 12), "verified reopen");
                check(!binder.confirmSurface(ivc, 2, 42, full, 1, 3, 13), "once");
                awaitFrames(ivcd, 3);
                check(
                        Arrays.equals(ivcd.last().data().get(2), IpkFrames.readyToShow(full, 42)),
                        "B");
                binder.navigation(full, 1, 43, ivc);
                show(binder, full);
                check(!binder.confirmSurface(ivc, 3, 43, full, 1, 4, 12), "old Surface event");
                binder.navigation(full, 2, 44, ivc);
                check(!binder.confirmSurface(ivc, 3, 43, full, 1, 4, 13), "closed");
                binder.navigation(full, 1, 45, ivc);
                show(binder, full);
                check(binder.confirmSurface(ivc, 4, 45, full, 1, 5, 14), "no PID blacklist");
                awaitFrames(ivcd, 4);
                binder.navigation(full, 1, 46, ivc);
                show(binder, full);
                cancellation(link);
                String small = "qg.car.cluster.NAVI_SMALL";
                callback.queued = false;
                callback.duringDispatch =
                        () -> {
                            try {
                                show(binder, small);
                            } catch (Exception e) {
                                throw new AssertionError(e);
                            }
                        };
                binder.navigation(small, 1, 47, ivc);
                callback.queued = true;
                callback.duringDispatch = null;
                show(binder, small);
                show(binder, "qg.car.cluster.MEDIA_SMALL");
                awaitFrames(ivcd, 5);
                check(ivcd.last().data().get(4)[5] == 0x61, "failed dispatch cannot answer");
                ivcd.last().socket.close();

                while ((link.connection() <= ivc || ivcd.connections.size() < 2)
                        && System.nanoTime() < deadline) {
                    Thread.sleep(10);
                }

                ivc = link.connection();
                String nvs = "qg.car.cluster.NVS";
                binder.navigation(nvs, 1, 40, ivc);
                show(binder, nvs);
                show(binder, "qg.car.cluster.MEDIA_SMALL");
                awaitFrames(ivcd, 1);
                check(ivcd.last().data().get(0)[5] == 0x61, "seq8 reuse after reconnect");
                callback.death.binderDied();
                check(!binder.confirmSurface(ivc, 7, 40, nvs, 1, 8, 15), "subscriber lost");
                Presentation next = new Presentation();
                Parcel again = arg();
                again.writeStrongBinder(next);
                transact(binder, 19, again);
                String ar = "qg.car.cluster.NAVI_AR";
                next.duringDispatch =
                        () -> {
                            try {
                                show(binder, ar);
                                next.death.binderDied();
                            } catch (Exception e) {
                                throw new AssertionError(e);
                            }
                        };
                binder.navigation(ar, 1, 49, ivc);
                show(binder, "qg.car.cluster.MEDIA_SMALL");
                awaitFrames(ivcd, 2);
                check(ivcd.last().data().get(1)[5] == 0x61, "death before callback return");
            } finally {
                link.stop();
            }
        }
    }

    static void presentation() throws Exception {
        try (IpkLinkTest.Ivcd ivcd = new IpkLinkTest.Ivcd()) {
            CanBusStubService canbus = new CanBusStubService();
            canbus.ipk = new IpkInfoSync(new IpkLink(ivcd.address(), 100, 400, 50, 200));
            ClusterThemeBinder binder = new ClusterThemeBinder(canbus);
            canbus.binder = binder;
            Presentation callback = new Presentation();
            Parcel register = arg();
            register.writeStrongBinder(callback);
            transact(binder, 19, register);
            canbus.ipk().link().start();
            long deadline = System.nanoTime() + 5_000_000_000L;

            while (ivcd.connections.isEmpty() && System.nanoTime() < deadline) {
                Thread.sleep(10);
            }

            ivcd.last().write(IpkLinkTest.reply(0x81, 1));
            ivcd.last().write(IpkLinkTest.reply(0x9b, 2));

            while (callback.seen.size() < 2 && System.nanoTime() < deadline) {
                Thread.sleep(10);
            }

            check(
                    callback.seen.equals(
                            List.of("qg.car.cluster.MEDIA_SMALL=1", "qg.car.cluster.REST=2")),
                    "presentation callbacks: " + callback.seen);

            try {
                binder.install(new ClusterTheme.Projection(new android.content.Context(), "2x2"));
                navigation(ivcd, canbus.ipk().link(), binder, callback);
            } finally {
                canbus.ipk().link().stop();
            }
        }
    }

    static void subscriberWithoutVideoInput() throws Exception {
        try (IpkLinkTest.Ivcd ivcd = new IpkLinkTest.Ivcd()) {
            CanBusStubService canbus = new CanBusStubService();
            IpkLink link = new IpkLink(ivcd.address(), 100, 400, 50, 200);
            canbus.ipk = new IpkInfoSync(link);
            ClusterThemeBinder binder = new ClusterThemeBinder(canbus);
            Presentation callback = new Presentation();
            Parcel register = arg();
            register.writeStrongBinder(callback);
            transact(binder, 19, register);
            link.start();

            try {
                long deadline = System.nanoTime() + 5_000_000_000L;

                while (ivcd.connections.isEmpty() && System.nanoTime() < deadline) {
                    Thread.sleep(10);
                }

                String full = "qg.car.cluster.NAVI_FULL";
                binder.navigation(full, 1, 42, link.connection());
                check(callback.seen.equals(List.of(full + "=1")), "OEM presentation callback");
                show(binder, full);
                awaitFrames(ivcd, 1);
                check(
                        Arrays.equals(ivcd.last().data().get(0), IpkFrames.readyToShow(full, 42)),
                        "OEM subscriber still controls readiness without a video input");
            } finally {
                link.stop();
            }
        }
    }

    static void projection() throws Exception {
        check(
                ClusterTheme.Projection.layout("") == null
                        && ClusterTheme.Projection.layout("0x1@1") == null
                        && ClusterTheme.Projection.layout("4096x4096@1") == null,
                "no assumed geometry");

        try (IpkLinkTest.Ivcd ivcd = new IpkLinkTest.Ivcd()) {
            CanBusStubService canbus = new CanBusStubService();
            IpkLink link = new IpkLink(ivcd.address(), 100, 400, 50, 200);
            canbus.ipk = new IpkInfoSync(link);
            ClusterThemeBinder binder = new ClusterThemeBinder(canbus);
            android.content.Context context = new android.content.Context();
            ClusterTheme.Projection projection = new ClusterTheme.Projection(context, "2x2");
            check(!projection.supports(4), "missing Baidu package");
            context.getPackageManager().dpi = 123;
            check(!new ClusterTheme.Projection(context, "").supports(4), "missing NAV input");
            binder.install(projection);
            Presentation observer = new Presentation();
            Parcel registration = arg();
            registration.writeStrongBinder(observer);
            transact(binder, 19, registration);
            link.start();

            try {
                long deadline = System.nanoTime() + 5_000_000_000L;

                while ((ivcd.connections.isEmpty() || link.connection() == 0)
                        && System.nanoTime() < deadline) {
                    Thread.sleep(10);
                }

                long ivc = link.connection();
                String full = "qg.car.cluster.NAVI_FULL", small = "qg.car.cluster.NAVI_SMALL";
                byte[] request = IpkLinkTest.reply(0x80, 1);
                request[2] = 43;
                request[8] = 4;
                ivcd.last().write(request);

                while (android.os.Handler.delayed == null && System.nanoTime() < deadline) {
                    Thread.sleep(10);
                }

                Runnable first = android.os.Handler.delayed;
                android.media.ImageReader reader = android.media.ImageReader.current;
                check(observer.seen.contains(full + "=1"), "OEM callback retained");
                check(first != null && reader != null, "private output");
                check(context.displays.output.display.dpi == 123, "Baidu resource density");
                show(binder, full);
                show(binder, "qg.car.cluster.MEDIA_SMALL");
                awaitFrames(ivcd, 1);
                check(
                        ivcd.last().data().get(0)[5] == 0x61,
                        "category-only txn5 cannot answer local callback");
                reader.image = new android.media.Image();
                reader.image.timestamp = 1;
                first.run();
                reader.image = new android.media.Image();
                first.run();
                awaitFrames(ivcd, 2);
                check(
                        Arrays.equals(ivcd.last().data().get(1), IpkFrames.readyToShow(full, 43)),
                        "local receipt");

                projectionTransfers(binder, ivcd, link, reader, first, context, ivc);
            } finally {
                link.stop();
            }
        }
    }

    // The bounded frame transfers of one held projection output: the ring and the layer filter,
    // the held and the superseded buffer, owner loss, the next assignment, cancel and disconnect.
    static void projectionTransfers(
            ClusterThemeBinder binder,
            IpkLinkTest.Ivcd ivcd,
            IpkLink link,
            android.media.ImageReader reader,
            Runnable first,
            android.content.Context context,
            long ivc)
            throws Exception {
        String full = "qg.car.cluster.NAVI_FULL", small = "qg.car.cluster.NAVI_SMALL";
        long deadline = System.nanoTime() + 5_000_000_000L;

        while (link.navigationEvents().stream().noneMatch(e -> e.contains("0x60 submitted=true"))
                && System.nanoTime() < deadline) {
            Thread.sleep(10);
        }

        String local = link.navigationLocal.get();
        check(local.startsWith("local task=1 ivc=" + ivc + " show=1 seq8=43 "), "live local");

        for (int n = 0; n < 64; n++) {
            link.observeNavigation("fixture");
        }

        check(
                link.navigationEvents().size() == 64 && link.navigationLocal.get().equals(local),
                "ring rollover retains the live local subscriber");
        String layer =
                "+ BufferQueueLayer (com.baidu.naviauto/com.baidu.naviauto.instrument."
                        + "InstrumentClusterActivity#0)\n";
        String dump = layer + "  Region visibleRegion\n    layerStack=  9, z=  1\n";

        for (String text : new String[] {dump, dump + dump, dump + "FAILED_TRANSACTION"}) {
            String result =
                    ClusterThemeBinder.instrumentLayers(
                            new java.io.BufferedReader(new java.io.StringReader(text)));
            String record = layer + "layerStack=  9\n";
            check(
                    result.equals(
                            text.equals(dump)
                                    ? record
                                    : text.equals(dump + dump) ? record + record : "unavailable"),
                    "bounded layer observation");
        }

        // The first usable buffer must survive until submission, even if the map is still.
        var output = new java.io.ByteArrayOutputStream();
        binder.writeNavigationFrame(output);
        byte[] data = output.toByteArray();
        int start = new String(data, java.nio.charset.StandardCharsets.US_ASCII).indexOf('\n') + 1;
        check(start > 0 && data.length == start + 16, "bounded frame");

        for (int n = 0; n < 16; n++) {
            check(data[start + n] == n + 1, "unpadded row");
        }

        output.reset();
        binder.writeNavigationFrame(output);
        check(output.size() == 0, "no duplicate buffer");
        // The next buffer after the held one is delivered too, once.
        android.media.Image next = new android.media.Image();
        android.media.ImageReader.current.image = next;
        var followed = new java.io.ByteArrayOutputStream();
        binder.writeNavigationFrame(followed);
        check(followed.size() == frameBytes(followed) + 16, "next buffer after the first");
        check(
                frameField(followed, 15).equals(String.valueOf(next.timestamp)),
                "next buffer timestamp: " + frameField(followed, 15));
        followed.reset();
        binder.writeNavigationFrame(followed);
        check(followed.size() == 0, "next buffer once");
        binder.navigation(small, 1, 43, ivc);
        check(reader.closed, "release on change");
        first.run();
        android.media.ImageReader.current.image = new android.media.Image();
        android.os.Handler.delayed.run();
        awaitFrames(ivcd, 3);
        check(
                Arrays.equals(ivcd.last().data().get(2), IpkFrames.readyToShow(small, 43)),
                "same sequence new Surface");
        // A newer buffer replaces an undelivered held one.
        android.media.Image replacement = new android.media.Image();
        android.media.ImageReader.current.image = replacement;
        var superseded = new java.io.ByteArrayOutputStream();
        binder.writeNavigationFrame(superseded);
        check(
                superseded.size() == frameBytes(superseded) + 16,
                "newer buffer replaces the held one");
        check(
                frameField(superseded, 15).equals(String.valueOf(replacement.timestamp)),
                "held replaced: " + frameField(superseded, 15));
        android.media.ImageReader.current.image = new android.media.Image();
        var interrupted =
                new java.io.ByteArrayOutputStream() {
                    @Override
                    public void write(byte[] bytes, int offset, int count) {
                        super.write(bytes, offset, count);

                        if (count == 15) {
                            context.tasks.tasks.get(0).displayId++;
                        }
                    }
                };
        binder.writeNavigationFrame(interrupted);
        int header =
                interrupted.toString(java.nio.charset.StandardCharsets.US_ASCII).indexOf('\n') + 1;
        check(
                header > 0 && interrupted.size() == header + 15,
                "lost owner during transfer must leave a truncated frame");
        check(android.media.ImageReader.current.closed, "foreign task");
        check(link.navigationLocal.get().isEmpty(), "task loss revokes the registration");
        binder.navigation(full, 1, 43, ivc);
        show(binder, full);
        android.media.ImageReader.current.image = new android.media.Image();
        android.os.Handler.delayed.run();
        awaitFrames(ivcd, 4);
        binder.navigation(full, 2, 44, ivc);
        check(android.media.ImageReader.current.closed, "close");
        // Cancellation before any transfer must release the held buffer without a frame.
        var discarded = new java.io.ByteArrayOutputStream();
        binder.writeNavigationFrame(discarded);
        check(discarded.size() == 0, "no frame after cancel before transfer");
        binder.navigation(full, 1, 45, ivc);
        ivcd.last().socket.close();

        while (link.connection() == ivc && System.nanoTime() < deadline) {
            Thread.sleep(10);
        }

        android.os.Handler.delayed.run();
        check(android.media.ImageReader.current.closed, "disconnect");
    }

    public static void main(String[] args) throws Exception {
        subscriberWithoutVideoInput();
        projection();

        information();
        presentation();
        reopen();
        System.out.println("ClusterInfoBinderTest PASS");
    }
}
