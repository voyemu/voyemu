package com.qinggan.canbus.service;

import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.RemoteException;
import android.util.Log;

import com.qinggan.canbus.VehicleState;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.Map;

/**
 * QGAPI IInstrumentClusterManagerService Binder endpoint: the cluster theme, and the head-unit
 * information, presentation readiness and cluster cards of the OEM InstrumentClusterService written
 * over the IPK link.
 */
final class ClusterThemeBinder extends Binder implements IpkInfoSync.PresentationListener {
    static final String DESCRIPTOR = "com.qinggan.cluster.IInstrumentClusterManagerService";
    static final String CALLBACK = "com.qinggan.cluster.IInstrumentClusterManagerCallback";
    private static final String CONCERN = "CONCERN_CLUSTER_STATE";
    private static final int MODE = 8, SKIN = 27;
    private final CanBusStubService canbus;
    private final Map<IBinder, Subscriber> callbacks = new HashMap<>();
    // Guarded by callbacks. Transaction 5 carries no request or callback identifier.
    private long registrations, shows, connection, observations, lastSurfaceEvent;
    private final java.util.BitSet usedSequences = new java.util.BitSet(256);
    private final java.util.BitSet openedViews = new java.util.BitSet(5);
    private Show active;
    private volatile Receiver receiver;
    private volatile int subscriberSequence;
    private Subscriber local;
    private Show attaching;

    // Only for the missing in-process cluster presenter. Never take over a remote callback.
    interface Receiver {
        boolean supports(int view);

        void open(Show show);

        void release(Show show);

        void write(Show show, java.io.OutputStream output) throws java.io.IOException;
    }

    void install(Receiver receiver) {
        synchronized (callbacks) {
            this.receiver = receiver;
            IpkLink link = canbus.ipk().link();
            link.navigationLocal = this::navigationLocal;
            link.navigationLayers = ClusterThemeBinder::navigationLayers;
        }
    }

    private String navigationLocal() {
        synchronized (callbacks) {
            return active != null && active.subscriber == local && active.sent > 0 && active.live()
                    ? "local task=" + active.task + active.identity()
                    : "";
        }
    }

    // Use the system service's ordinary dumpsys client, never a pipe created by su.
    // No caller-supplied arguments or raw compositor dump leave the DUMP-only query.
    private static String navigationLayers() {
        Process process = null;

        try {
            process =
                    new ProcessBuilder("/system/bin/dumpsys", "-t", "1", "SurfaceFlinger")
                            .redirectErrorStream(true)
                            .start();

            try (java.io.BufferedReader input =
                    new java.io.BufferedReader(
                            new java.io.InputStreamReader(
                                    process.getInputStream(),
                                    java.nio.charset.StandardCharsets.UTF_8))) {
                String layers = instrumentLayers(input);

                return process.waitFor(1, java.util.concurrent.TimeUnit.SECONDS)
                                && process.exitValue() == 0
                        ? layers
                        : "unavailable";
            }
        } catch (InterruptedException interrupted) {
            Thread.currentThread().interrupt();

            return "interrupted";
        } catch (java.io.IOException | RuntimeException unavailable) {
            // checkstyle-allow IllegalCatch: an OEM dump may report any failure as a runtime error
            return "unavailable";
        } finally {
            if (process != null) {
                process.destroy();
            }
        }
    }

    static String instrumentLayers(java.io.BufferedReader input) throws java.io.IOException {
        StringBuilder layers = new StringBuilder();
        boolean target = false;
        int remaining = 2 * 1024 * 1024;

        for (String raw; (raw = input.readLine()) != null; ) {
            remaining -= raw.length() + 1;
            String line = raw.trim();

            if (remaining < 0
                    || line.contains("FAILED_TRANSACTION")
                    || line.contains("Permission Denial")
                    || line.contains("DUMP TIMEOUT")
                    || line.contains("Error dumping service")) {
                return "unavailable";
            }

            if (line.startsWith("+ ")) {
                target =
                        (line.startsWith("+ BufferQueueLayer (")
                                        || line.startsWith("+ BufferStateLayer ("))
                                && line.contains(
                                        "com.baidu.naviauto/com.baidu.naviauto.instrument.InstrumentClusterActivity");

                if (target) {
                    layers.append(line).append('\n');
                }
            } else if (target && line.startsWith("layerStack=")) {
                int comma = line.indexOf(',');
                // Keep every stack field: the consumer refuses a second association.
                layers.append(comma < 0 ? line : line.substring(0, comma)).append('\n');
            }

            if (layers.length() > 4096) {
                return "unavailable";
            }
        }

        return layers.toString();
    }

    private Subscriber presenter() {
        if (local == null) {
            local =
                    new Subscriber(
                            new Binder() {
                                @Override
                                protected boolean onTransact(
                                        int code, Parcel data, Parcel reply, int flags) {
                                    data.enforceInterface(CALLBACK);

                                    synchronized (callbacks) {
                                        return code == 3
                                                && flags == IBinder.FLAG_ONEWAY
                                                && "CONCERN_PRESENTATION".equals(data.readString())
                                                && active != null
                                                && active.subscriber == local
                                                && active.dispatching
                                                && active.category.equals(data.readString())
                                                && data.readInt() == 1;
                                    }
                                }
                            });

            observe("register local" + local.identity());
        }

        return local;
    }

    // In-process only. Do not expose the instrument stream through Binder dumps.
    void writeNavigationFrame(java.io.OutputStream output) throws java.io.IOException {
        Show show;

        synchronized (callbacks) {
            show = active;

            if (show == null || show.subscriber != local || !show.live() || show.sent == 0) {
                return;
            }
        }

        receiver.write(show, output);
    }

    private void observe(String event) {
        canbus.ipk().link().observeNavigation(event);
    }

    private final class Subscriber implements IBinder.DeathRecipient {
        final IBinder callback;
        final int pid = getCallingPid(), uid = getCallingUid();
        final long id = ++registrations;

        Subscriber(IBinder callback) {
            this.callback = callback;
        }

        String identity() {
            return " sub=" + id + " pid=" + pid + " uid=" + uid;
        }

        @Override
        public void binderDied() {
            synchronized (callbacks) {
                if (callbacks.remove(callback, this)) {
                    cancel();
                    observe("death" + identity());
                }
            }
        }
    }

    final class Show implements IpkLink.GuardedReceipt {
        @Override
        public Object guard() {
            return callbacks;
        }

        final long epoch = ++shows, ivc = connection;
        final int seq8;
        final String category;
        final Subscriber subscriber;
        final boolean needsProof;
        boolean dispatching, dispatched, answered;
        long observation, surfaceEvent, sent;

        boolean live() {
            synchronized (callbacks) {
                return current(canbus.ipk().link().connection());
            }
        }

        void lost() {
            synchronized (callbacks) {
                if (active == this) {
                    cancel();
                }
            }
        }

        int task;

        // Keep the identity of the local callback across asynchronous attachment.
        // A remote category-only call cannot claim this show.
        boolean attached(int display, long floor, int task) {
            synchronized (callbacks) {
                if (task <= 0
                        || display <= 0
                        || floor <= 0
                        || subscriber != local
                        || !live()
                        || answered
                        || !dispatched) {
                    return false;
                }

                // Local Binder.transact is synchronous. Only this exact call may consume the
                // attachment; a pending external transaction cannot enter the monitor.
                Parcel data = Parcel.obtain(), reply = Parcel.obtain();

                try {
                    data.writeInterfaceToken(DESCRIPTOR);
                    data.writeString(category);
                    attaching = this;

                    if (!ClusterThemeBinder.this.transact(5, data, reply, 0)) {
                        return false;
                    }

                    reply.readException();
                } catch (RemoteException failed) {
                    return false;
                } finally {
                    attaching = null;
                    reply.recycle();
                    data.recycle();
                }

                this.task = task;
                observe(
                        "attachment observation="
                                + observation
                                + " display="
                                + display
                                + " surfaceEvent="
                                + (lastSurfaceEvent + 1)
                                + " floor_ns="
                                + floor
                                + identity());

                return confirmSurface(
                        ivc,
                        epoch,
                        seq8,
                        category,
                        subscriber.id,
                        observation,
                        lastSurfaceEvent + 1);
            }
        }

        String header() {
            synchronized (callbacks) {
                if (!live() || sent == 0 || subscriber != local) {
                    return null;
                }

                return ivc
                        + " "
                        + epoch
                        + " "
                        + seq8
                        + " "
                        + IpkFrames.naviView(category)
                        + " "
                        + subscriber.pid
                        + " "
                        + subscriber.uid
                        + " "
                        + subscriber.id
                        + " "
                        + observation
                        + " "
                        + surfaceEvent
                        + " "
                        + sent;
            }
        }

        Show(int seq8, String category, Subscriber subscriber, boolean needsProof) {
            this.needsProof = needsProof;
            this.seq8 = seq8;
            this.category = category;
            this.subscriber = subscriber;
        }

        String identity() {
            return " ivc="
                    + ivc
                    + " show="
                    + epoch
                    + " seq8="
                    + seq8
                    + " category="
                    + category
                    + subscriber.identity();
        }

        @Override
        public boolean current(long generation) {
            synchronized (callbacks) {
                return this == active && ivc != 0 && ivc == generation;
            }
        }

        @Override
        public void completed(
                long publication,
                boolean submitted,
                IpkLink.Stage stage,
                IpkLink.Reason reason,
                IpkLink.IoClass io) {
            synchronized (callbacks) {
                if (this == active && subscriber == local) {
                    if (submitted) {
                        sent = publication;
                    } else {
                        cancel();
                    }
                }
            }

            observe(
                    "0x60 submitted="
                            + submitted
                            + " publication="
                            + publication
                            + " observation="
                            + observation
                            + " surfaceEvent="
                            + surfaceEvent
                            + identity());
        }
    }

    // Private ingress for the trusted receiver-side observer, not a Binder operation.
    // The observer must correlate this exact txn5 with the receiver's callback and
    // Surface attachment. The presence of a Surface at the time of a call is not enough.
    boolean confirmSurface(
            long ivc,
            long epoch,
            int seq8,
            String category,
            long registration,
            long observation,
            long surfaceEvent) {
        synchronized (callbacks) {
            Show show = active;
            IpkInfoSync ipk = canbus.ipk();

            if (show == null
                    || !show.needsProof
                    || show.answered
                    || !show.dispatched
                    || !show.current(ipk.link().connection())
                    || show.ivc != ivc
                    || show.epoch != epoch
                    || show.seq8 != seq8
                    || !show.category.equals(category)
                    || show.subscriber.id != registration
                    || observation <= 0
                    || show.observation != observation
                    || surfaceEvent <= lastSurfaceEvent) {
                return false;
            }

            lastSurfaceEvent = surfaceEvent;
            show.surfaceEvent = surfaceEvent;
            show.answered = true;
            ipk.navigationReady(category, show.seq8, show);

            return true;
        }
    }

    private void cancel() {
        if (active != null) {
            observe("cancel" + active.identity());
            Show previous = active;
            active = null;

            if (previous.subscriber == local) {
                receiver.release(previous);
            }
        }
    }

    private final Object publicationLock = new Object();

    // Ordinals of the com.qinggan.cluster.info enums in the OEM QGAPI.
    private static final String[] MEDIA_SOURCES = {
        "OFF",
        "FM",
        "AM",
        "Disc",
        "TV",
        "Navi",
        "Phone",
        "IPod",
        "AUX",
        "USB",
        "SD",
        "DVBT",
        "A2DP",
        "Other",
        "CDC",
        "Network",
        "QQ",
        "IPDALink",
        "NetworkMusic",
        "NetworkRadio",
        "USB2",
        "USB1_DISMISS",
        "USB2_DISMISS",
        "A2DP_DISMISS",
        "XMLY"
    };
    private static final String[] MEDIA_STATES = {"CLEAN", "PLAY", "PAUSE", "STOP"};
    private static final String[] PHONE_STATES = {
        "NOTHING", "COMING_CALL", "HOLD", "HANG_UP", "GOING_CALL", "CONNECTED"
    };
    private static final String[] GUIDE_STATES = {
        "START",
        "AUTO_STOP",
        "MAN_STOP",
        "YAW_GUIDE",
        "OVER_PASS",
        "GUIDING",
        "SIMULATING",
        "ROAM",
        "UNKNOWN"
    };

    ClusterThemeBinder(CanBusStubService canbus) {
        this.canbus = canbus;
        attachInterface(null, DESCRIPTOR);
        canbus.ipk().onPresentation(this);
    }

    /**
     * Reads a Parcelable enum written by writeParcelable: creator name, ordinal, optional value.
     */
    private static String parcelEnum(Parcel data, String[] names, boolean value) {
        if (data.readString() == null) {
            return null;
        }

        int ordinal = data.readInt();

        if (value) {
            data.readInt();
        }

        return ordinal >= 0 && ordinal < names.length ? names[ordinal] : null;
    }

    private static boolean present(Parcel data) {
        return data.readInt() != 0;
    }

    /** Transactions 3..5, 8..12 and 22 go to the cluster; other OEM operations are unsupported. */
    private void other(int code, Parcel data) {
        if ((code < 3 || code > 5) && (code < 8 || code > 12) && code != 22) {
            Log.w("CanBusStub", "unsupported cluster operation " + code);

            return;
        }

        try {
            info(code, data);
        } catch (IllegalStateException rejected) {
            Log.w("CanBusStub", "cluster information rejected: " + rejected.getMessage());
        }
    }

    private void info(int code, Parcel data) {
        IpkInfoSync ipk = canbus.ipk();

        switch (code) {
            case 3:
                {
                    String category = data.readString();
                    int state = data.readInt();

                    if ("qg.car.cluster.NAVI".equals(category)) {
                        observe("txn3 pid=" + getCallingPid() + " state=" + state);

                        if (state != 1) {
                            synchronized (callbacks) {
                                cancel();
                            }
                        }
                    }

                    ipk.ready("cluster", category, state);
                    break;
                }
            case 4:
                {
                    String category = data.readString();
                    int value = data.readInt();

                    if (IpkFrames.naviView(category) != 0) {
                        observe(
                                "txn4 pid="
                                        + getCallingPid()
                                        + " category="
                                        + category
                                        + " switch="
                                        + value);

                        if (value == 2) {
                            synchronized (callbacks) {
                                cancel();
                            }
                        }
                    }

                    ipk.presentation("cluster", category, value);
                    break;
                }
            case 5:
                readyToShow(ipk, data.readString());
                break;
            case 8:
                if (present(data)) {
                    media(ipk, data);
                }

                break;
            case 9:
                if (present(data)) {
                    phone(ipk, data);
                }

                break;
            case 11:
                if (present(data)) {
                    navi(ipk, data);
                }

                break;
            case 12:
                {
                    boolean shown = data.readInt() != 0;
                    android.os.Bundle lanes = present(data) ? data.readBundle() : null;
                    ipk.lanes("cluster", shown, IpkInfoSync.laneIds(shown ? lanes : null));
                    break;
                }
            case 22:
                ipk.cards("cluster", ClusterCards.read(data));
                break;
            default:
                // 10 updateCallListInfo: the OEM cluster service sends no IVC frame for it.
                break;
        }
    }

    /** MediaSrcInfo: srcType, mediaType, frequency, mediaState, songName, artist, albumName. */
    private static void media(IpkInfoSync ipk, Parcel data) {
        String source = parcelEnum(data, MEDIA_SOURCES, true);

        parcelEnum(data, new String[0], true);
        float frequency = data.readFloat();
        String state = parcelEnum(data, MEDIA_STATES, true);
        String song = data.readString(), artist = data.readString();
        ipk.media("cluster", source, state, frequency, song, artist, data.readString());
    }

    /**
     * PhoneInfo: phoneNum, name, duration, phoneState, deviceName, connectedStatus, isVehicleCall.
     */
    private static void phone(IpkInfoSync ipk, Parcel data) {
        String number = data.readString(), name = data.readString();
        int duration = data.readInt();
        String state = parcelEnum(data, PHONE_STATES, true);

        data.readString();
        data.readInt();
        int vehicleCall = data.readInt();

        if (state != null) {
            ipk.phone("cluster", state, vehicleCall, duration, name, number, null);
        }
    }

    /** NaviInfo up to tbtIconId in the order of its writeToParcel. */
    private static void navi(IpkInfoSync ipk, Parcel data) {
        String guide = parcelEnum(data, GUIDE_STATES, false);

        parcelEnum(data, new String[0], false);
        parcelEnum(data, new String[0], true);

        for (int i = 0; i < 3; i++) {
            data.readInt();
        }

        int nextDistance = data.readInt();
        data.readInt();
        data.readInt();
        String currentRoad = data.readString(), turnRoad = data.readString();
        data.readInt();
        data.readString();
        data.readInt();
        data.readInt();
        data.readString();
        data.readInt();
        int icon = data.readInt();
        ipk.navi("cluster", guide, icon, nextDistance, turnRoad, currentRoad);
    }

    private void readyToShow(IpkInfoSync ipk, String category) {
        if (IpkFrames.naviView(category) == 0) {
            ipk.readyToShow("cluster", category);

            return;
        }

        // Without a prepared video input the OEM subscriber still owns the presentation.
        if (receiver == null) {
            ipk.navigationReady(category, subscriberSequence, null);

            return;
        }

        synchronized (callbacks) {
            Show show = active;

            if (show == null
                    || (show.subscriber == local && attaching != show)
                    || (!show.dispatching && !show.dispatched)
                    || show.answered
                    || (!show.needsProof && show.observation != 0)
                    || !show.category.equals(category)
                    || !show.current(ipk.link().connection())
                    || show.subscriber.pid != getCallingPid()
                    || show.subscriber.uid != getCallingUid()) {
                observe("txn5 rejected pid=" + getCallingPid() + " category=" + category);

                return;
            }

            show.observation = ++observations;
            observe(
                    "txn5 observation="
                            + show.observation
                            + " ambiguous="
                            + show.needsProof
                            + show.identity());
            answerFirst(ipk, show);
        }
    }

    // Called under callbacks from both sides of the oneway race. Neither a queued
    // callback nor txn5 alone is enough. This exchange is never a frame permit.
    private void answerFirst(IpkInfoSync ipk, Show show) {
        if (show.dispatched
                && !show.needsProof
                && !show.answered
                && show.observation != 0
                && show.current(ipk.link().connection())) {
            show.answered = true;

            try {
                ipk.navigationReady(show.category, show.seq8, show);
            } catch (IllegalStateException rejected) {
                observe("0x60 rejected" + show.identity());
            }
        }
    }

    @Override
    public void navigation(String category, int value, int seq8, long generation) {
        if (receiver == null) {
            subscriberSequence = seq8;
            presentation(category, value);

            return;
        }

        ArrayList<Subscriber> snapshot;
        Show show = null;

        synchronized (callbacks) {
            snapshot = new ArrayList<>(callbacks.values());
            // The local receiver can prove its exact callback and attachment. OEM listeners
            // still receive the notification, but cannot answer for that receiver via txn5.
            boolean presenting =
                    value == 1
                            && receiver.supports(IpkFrames.naviView(category))
                            && generation != 0
                            && generation == canbus.ipk().link().connection();

            if (presenting) {
                snapshot.add(presenter());
            }

            cancel();
            observe(
                    "0x80 ivc="
                            + generation
                            + " seq8="
                            + seq8
                            + " category="
                            + category
                            + " switch="
                            + value
                            + " subscribers="
                            + snapshot.size());
            // A delayed txn5 does not identify the IVC connection either.
            connection = generation;

            if (value == 1) {
                int view = IpkFrames.naviView(category);
                Subscriber target =
                        presenting ? local : snapshot.size() == 1 ? snapshot.get(0) : null;

                if (generation != 0 && target != null && target.pid > 0) {
                    boolean needsProof =
                            view == 1
                                    || view == 4
                                    || openedViews.get(view)
                                    || usedSequences.get(seq8);
                    show = new Show(seq8, category, target, needsProof);
                    active = show;
                    observe("open" + show.identity());
                }

                openedViews.set(view);
            }

            usedSequences.set(seq8);
        }

        dispatch(snapshot, category, value, show);
    }

    @Override
    public void presentation(String category, int value) {
        ArrayList<Subscriber> snapshot;

        synchronized (callbacks) {
            snapshot = new ArrayList<>(callbacks.values());
        }

        dispatch(snapshot, category, value, null);
    }

    /** A successful oneway call only means queued, not that the receiver drew a Surface. */
    private void dispatch(
            ArrayList<Subscriber> snapshot, String category, int value, Show request) {
        for (Subscriber subscriber : snapshot) {
            Show show = request != null && request.subscriber == subscriber ? request : null;
            Parcel data = Parcel.obtain();

            try {
                data.writeInterfaceToken(CALLBACK);
                data.writeString("CONCERN_PRESENTATION");
                data.writeString(category);
                data.writeInt(value);

                if (show != null) {
                    synchronized (callbacks) {
                        if (active != show) {
                            continue;
                        }

                        show.dispatching = true;
                    }
                }

                boolean queued = subscriber.callback.transact(3, data, null, IBinder.FLAG_ONEWAY);

                synchronized (callbacks) {
                    observe(
                            "callback queued="
                                    + queued
                                    + " category="
                                    + category
                                    + " switch="
                                    + value
                                    + subscriber.identity());

                    if (show != null && active == show) {
                        show.dispatching = false;
                        show.dispatched = queued;

                        if (queued && subscriber == local) {
                            receiver.open(show);
                        }

                        answerFirst(canbus.ipk(), show);
                    }
                }
            } catch (RemoteException e) {
                observe("callback failed" + subscriber.identity());
                Log.w("CanBusStub", "cluster presentation callback failed", e);
            } finally {
                if (show != null) {
                    synchronized (callbacks) {
                        show.dispatching = false;

                        if (active == show && !show.dispatched) {
                            cancel();
                        }
                    }
                }

                data.recycle();
            }
        }
    }

    private static int state(Parcel data) {
        if (data.readInt() != 1) {
            throw new IllegalArgumentException("cluster state required");
        }

        int ordinal = data.readInt(), value = data.readInt();

        if ((ordinal == MODE && value != 9) || (ordinal == SKIN && value != 28)) {
            throw new IllegalArgumentException("invalid cluster state");
        }

        return ordinal == MODE || ordinal == SKIN ? ordinal : -1;
    }

    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags)
            throws RemoteException {
        if (code == INTERFACE_TRANSACTION) {
            reply.writeString(DESCRIPTOR);

            return true;
        }

        if (code != 1 && code != 6 && code != 7 && code != 19 && code != 20) {
            if (code >= 1 && code <= 23) {
                data.enforceInterface(DESCRIPTOR);
                other(code, data);
                reply.writeNoException();

                return true;
            }

            return super.onTransact(code, data, reply, flags);
        }

        data.enforceInterface(DESCRIPTOR);

        switch (code) {
            case 1:
                reply.writeNoException();
                reply.writeInt(1);

                return true;
            case 6:
                {
                    int which = state(data), value = data.readInt();

                    if (which == -1) {
                        Log.w("CanBusStub", "unsupported cluster state write");
                        reply.writeNoException();

                        return true;
                    }

                    if (which == SKIN
                            ? !ClusterTheme.validSkin(value)
                            : !ClusterTheme.validMode(value)) {
                        throw new IllegalArgumentException("unsupported theme");
                    }

                    canbus.setVehicleState(
                            which == SKIN
                                    ? VehicleState.IPK_THEME_SKIN
                                    : VehicleState.IPK_THEM_MODE,
                            value);
                    reply.writeNoException();

                    return true;
                }
            case 7:
                {
                    int which = state(data);
                    // QGAPI returns -1 when the cluster state is unavailable.
                    int value =
                            which == -1
                                    ? -1
                                    : canbus.getVehicleState(
                                            which == SKIN
                                                    ? VehicleState.IPK_THEME_SKIN
                                                    : VehicleState.IPK_THEM_MODE);
                    reply.writeNoException();
                    reply.writeInt(value);

                    return true;
                }
            case 19:
                {
                    final IBinder callback = data.readStrongBinder();

                    if (callback != null) {
                        synchronized (callbacks) {
                            if (!callbacks.containsKey(callback)) {
                                Subscriber subscriber = new Subscriber(callback);
                                callback.linkToDeath(subscriber, 0);
                                cancel();
                                callbacks.put(callback, subscriber);
                                observe("register" + subscriber.identity());
                            }
                        }
                    }

                    reply.writeNoException();

                    if (callback != null) {
                        publish(callback);
                    }

                    return true;
                }
            default:
                {
                    IBinder callback = data.readStrongBinder();

                    synchronized (callbacks) {
                        Subscriber subscriber = callbacks.remove(callback);

                        if (subscriber != null) {
                            cancel();
                            observe("unregister" + subscriber.identity());
                            callback.unlinkToDeath(subscriber, 0);
                        }
                    }

                    reply.writeNoException();

                    return true;
                }
        }
    }

    void changed() {
        publish(null);
    }

    private void publish(IBinder initial) {
        synchronized (publicationLock) {
            int[] theme = canbus.clusterThemeSnapshot();
            ArrayList<IBinder> snapshot;

            synchronized (callbacks) {
                snapshot = new ArrayList<>();

                if (initial == null) {
                    snapshot.addAll(callbacks.keySet());
                } else if (callbacks.containsKey(initial)) {
                    snapshot.add(initial);
                }
            }

            for (IBinder callback : snapshot) {
                send(callback, MODE, theme[0]);
                send(callback, SKIN, theme[1]);
            }
        }
    }

    private void send(IBinder callback, int state, int value) {
        Parcel data = Parcel.obtain();

        try {
            data.writeInterfaceToken(CALLBACK);
            data.writeString(CONCERN);
            data.writeInt(1);
            data.writeInt(state);
            data.writeInt(state == MODE ? 9 : 28);
            data.writeInt(value);
            callback.transact(4, data, null, IBinder.FLAG_ONEWAY);
        } catch (RemoteException e) {
            Log.w("CanBusStub", "cluster callback failed", e);
        } finally {
            data.recycle();
        }
    }
}
