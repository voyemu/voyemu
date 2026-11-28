package com.voyemu.vehicle;

import android.util.SparseArray;

import com.mega.car.hal.IProperty;
import com.voyemu.vehicle.PassionMcuProtocol.TirePressure;

import mega.car.config.KeyInput;
import mega.car.hardware.CarPropertyConfig;
import mega.car.hardware.CarPropertyValue;
import mega.car.hardware.property.CarPropertyEvent;

import java.util.Arrays;
import java.util.Collections;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Objects;
import java.util.Set;

/**
 * Private source candidate: the original service retains Binder permissions and client delivery.
 */
public final class PassionMcuProperty implements IProperty {
    public static final int SOC = 0x0500001d;
    static final int TPMS = 0x09000001;
    static final int USAGE_MODE = 0x0900003f;
    private static final int KEY_INPUT = 0x17000001;
    private static final int KEY_PLAY = 0x07000016;
    private static final Set<String> WHEEL_FIELDS =
            Collections.unmodifiableSet(
                    new HashSet<>(
                            Arrays.asList(
                                    "boot",
                                    "service_pid",
                                    "service_started_ms",
                                    "event_sequence",
                                    "press_sequence",
                                    "button",
                                    "phase")));
    private final IProperty original;
    private final String boot;
    private String tpmsConfig = "unobserved_oem_config";
    private String usageModeConfig = "unobserved_oem_config";
    private volatile boolean usageModeProjected;
    private boolean usageModeSubscribed, notifyingUsageMode;
    private Integer attemptedUsageMode;
    private String usageModeOutcome = "pending";
    private boolean wheelHomeConfigured, wheelPlayConfigured, wheelInFlight;
    private final Set<Integer> wheelSubscriptions = new HashSet<>();
    private final Map<String, Long> heldWheelButtons = new HashMap<>();
    private final Set<String> uncertainWheelReleases = new HashSet<>();
    private Map<String, Object> wheelReceipt = Collections.emptyMap();
    private Map<String, Object> wheelPairReceipt = Collections.emptyMap();
    private boolean wheelPairInFlight;
    private long wheelSequence;
    private Receiver listener;
    private boolean subscribed;
    private boolean notifying;
    private boolean closed;
    private Snapshot snapshot;

    public static final class Snapshot {
        public final String boot, sourceSha256;
        public final long generation;
        public final int soc;
        public final boolean callbackReturned;
        final TirePressure tires;
        final Integer usageMode;

        private Snapshot(
                String boot,
                long generation,
                int soc,
                String sourceSha256,
                TirePressure tires,
                Integer usageMode,
                boolean returned) {
            this.boot = boot;
            this.generation = generation;
            this.soc = soc;
            this.sourceSha256 = sourceSha256;
            this.tires = tires;
            this.usageMode = usageMode;
            this.callbackReturned = returned;
        }
    }

    public PassionMcuProperty(IProperty original, String boot) {
        if (original == null
                || boot == null
                || !boot.matches("[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}")) {
            throw new IllegalArgumentException(
                    "PASSION_MCU: original transport and actual boot required");
        }

        this.original = original;
        this.boot = boot;
    }

    /** Only the protected in-process provider may call this after full host-state validation. */
    public synchronized Snapshot submit(
            String boot, long generation, int soc, String sourceSha256) {
        return submit(boot, generation, soc, sourceSha256, null, null);
    }

    Snapshot submit(PassionMcuProtocol input) {
        Snapshot submitted;

        synchronized (this) {
            submitted =
                    submit(
                            input.boot,
                            input.generation,
                            input.soc,
                            input.sourceSha256,
                            input.tires,
                            input.usageMode);
        }

        notifyUsageMode();

        return submitted;
    }

    private Snapshot submit(
            String boot,
            long generation,
            int soc,
            String sourceSha256,
            TirePressure tires,
            Integer usageMode) {
        if (closed
                || !this.boot.equals(boot)
                || generation < 1
                || generation > 0xffffffffL
                || soc < 0
                || soc > 100
                || sourceSha256 == null
                || !sourceSha256.matches("[0-9a-f]{64}")) {
            throw new IllegalArgumentException("PASSION_MCU: boot, generation or SOC mismatch");
        }

        if (snapshot != null
                && (generation < snapshot.generation
                        || (generation == snapshot.generation
                                && (soc != snapshot.soc
                                        || !TirePressure.same(tires, snapshot.tires)
                                        || !Objects.equals(usageMode, snapshot.usageMode)
                                        || !sourceSha256.equals(snapshot.sourceSha256))))) {
            throw new IllegalArgumentException("PASSION_MCU: stale or conflicting generation");
        }

        if (snapshot == null || generation != snapshot.generation || !snapshot.callbackReturned) {
            snapshot = new Snapshot(boot, generation, soc, sourceSha256, tires, usageMode, false);
            refreshUsageProjection();
            notifySoc();
        }

        return snapshot;
    }

    public synchronized Snapshot status() {
        return snapshot;
    }

    Map<String, Object> submitWheel(Map<String, Object> input, int pid, long start) {
        return submitWheel(input, pid, start, null);
    }

    private Map<String, Object> submitWheel(
            Map<String, Object> input, int pid, long start, WheelTiming timing) {
        final Map<String, Object> receipt = new HashMap<>(input);
        final boolean home = "passenger_home".equals(input.get("button"));
        final int property = home ? KEY_INPUT : KEY_PLAY;
        final boolean down = "down".equals(input.get("phase"));
        final String button = (String) input.get("button");
        final Receiver receiver;

        synchronized (this) {
            if (wheelPairInFlight != (timing != null)) {
                throw new IllegalStateException(
                        "PASSION_MCU: another wheel operation owns the pair");
            }

            wheelSequence = validateWheel(input, pid, start);
            receipt.put("service_uid", 1000);
            receipt.put("property", property);
            receipt.put("area", 0);

            Long press = (Long) input.get("press_sequence");
            Long held = heldWheelButtons.get(button);

            if (!down && held == null) {
                return recordWheel(receipt, "press_not_held");
            }

            if (!wheelReceiverReady(property, home)) {
                return recordWheel(receipt, "oem_unavailable");
            }

            if (down ? held != null : !press.equals(held)) {
                return recordWheel(receipt, "phase_mismatch");
            }

            if (down) {
                heldWheelButtons.put(button, press);
            } else if (!uncertainWheelReleases.add(button)) {
                return recordWheel(receipt, "outcome_unknown");
            }

            receiver = listener;
            wheelInFlight = true;
            // Consume the edge before entering a callback that may throw after acting.
            recordWheel(receipt, "outcome_unknown");
        }

        return dispatchWheel(receiver, receipt, property, home, down, button, timing);
    }

    private Map<String, Object> dispatchWheel(
            Receiver receiver,
            Map<String, Object> receipt,
            int property,
            boolean home,
            boolean down,
            String button,
            WheelTiming timing) {
        boolean returned = false;
        Map<String, Object> result;

        try {
            CarPropertyEvent edge =
                    new CarPropertyEvent(
                            0, new CarPropertyValue<>(property, 0, wheelPayload(home, down)));

            if (timing != null) {
                receipt.put("receiver_started_ns", timing.now());
            }

            receiver.onPropertyChange(edge);
            returned = true;
        } finally {
            result = finishWheel(receipt, returned, down ? null : button);
        }

        return result;
    }

    static class WheelTiming {
        long now() {
            return System.nanoTime();
        }

        void sleepNanos(long remaining) throws InterruptedException {
            Thread.sleep(remaining / 1_000_000L, (int) (remaining % 1_000_000L));
        }
    }

    Map<String, Object> submitWheelPair(Map<String, Object> input, int pid, long start) {
        return submitWheelPair(input, pid, start, new WheelTiming());
    }

    Map<String, Object> submitWheelPair(
            Map<String, Object> input, int pid, long start, WheelTiming timing) {
        Map<String, Object> down = new HashMap<>(input);
        Object upSequence = down.remove("up_sequence");
        Object duration = down.remove("hold_ms");
        final long holdNanos;

        synchronized (this) {
            long downSequence = validateWheel(down, pid, start);

            if (wheelPairInFlight
                    || !"down".equals(down.get("phase"))
                    || !(upSequence instanceof Long)
                    || (Long) upSequence != downSequence + 1
                    || (Long) upSequence > 0xffffffffL
                    || !(duration instanceof Integer)
                    || (Integer) duration < 1
                    || (Integer) duration > 2000) {
                throw new IllegalArgumentException(
                        "PASSION_MCU: exact bounded wheel pair required");
            }

            holdNanos = (Integer) duration * 1_000_000L;
            wheelPairInFlight = true;
            wheelPairReceipt = Collections.emptyMap();
        }

        Map<String, Object> up = new HashMap<>(down);
        up.put("phase", "up");
        up.put("event_sequence", upSequence);
        boolean interrupted = false;

        try {
            Map<String, Object> downReceipt = pairEdge(down, pid, start, timing);
            Long downNanos = (Long) downReceipt.get("receiver_started_ns");

            if (downNanos != null) {
                try {
                    awaitHold(timing, downNanos, holdNanos);
                } catch (InterruptedException failure) {
                    // Pair ownership remains active until the matching UP has been attempted.
                    interrupted = true;
                }
            }

            Map<String, Object> upReceipt = pairEdge(up, pid, start, timing);
            Long upNanos = (Long) upReceipt.get("receiver_started_ns");
            Long elapsedNanos = downNanos == null || upNanos == null ? null : upNanos - downNanos;

            synchronized (this) {
                Map<String, Object> receipt = new HashMap<>();
                receipt.put("down", downReceipt);
                receipt.put("up", upReceipt);
                receipt.put("hold_ms", duration);
                receipt.put("elapsed_ns", elapsedNanos);
                receipt.put("interrupted", interrupted);
                wheelPairReceipt = Collections.unmodifiableMap(receipt);

                return wheelPairReceipt;
            }
        } finally {
            synchronized (this) {
                wheelPairInFlight = false;
            }

            if (interrupted) {
                Thread.currentThread().interrupt();
            }
        }
    }

    synchronized Map<String, Object> wheelPairStatus() {
        return wheelPairReceipt;
    }

    private static void awaitHold(WheelTiming timing, long startNanos, long holdNanos)
            throws InterruptedException {
        long remaining = holdNanos - (timing.now() - startNanos);

        while (remaining > 0) {
            timing.sleepNanos(remaining);
            remaining = holdNanos - (timing.now() - startNanos);
        }
    }

    private Map<String, Object> pairEdge(
            Map<String, Object> input, int pid, long start, WheelTiming timing) {
        try {
            return submitWheel(input, pid, start, timing);
        } catch (RuntimeException failure) {
            // checkstyle-allow IllegalCatch: a receiver may throw after consuming the edge.
            synchronized (this) {
                if (Objects.equals(
                        input.get("event_sequence"), wheelReceipt.get("event_sequence"))) {
                    return wheelReceipt;
                }
            }

            throw failure;
        }
    }

    private boolean wheelReceiverReady(int property, boolean home) {
        return listener != null
                && wheelSubscriptions.contains(property)
                && (home ? wheelHomeConfigured : wheelPlayConfigured);
    }

    private synchronized Map<String, Object> finishWheel(
            Map<String, Object> receipt, boolean returned, String releasedButton) {
        wheelInFlight = false;

        if (closed) {
            return wheelReceipt;
        }

        if (!returned) {
            return recordWheel(receipt, "outcome_unknown");
        }

        if (releasedButton != null) {
            heldWheelButtons.remove(releasedButton);
            uncertainWheelReleases.remove(releasedButton);
        }

        return recordWheel(receipt, "oem_callback_returned");
    }

    private static Object wheelPayload(boolean home, boolean down) {
        if (!home) {
            return Integer.valueOf(down ? 1 : 0);
        }

        KeyInput.Entry entry = new KeyInput.Entry();
        entry.keyCode = 18;
        entry.status = down;

        return entry;
    }

    private long validateWheel(Map<String, Object> input, int pid, long start) {
        if (closed
                || wheelInFlight
                || snapshot == null
                || snapshot.usageMode == null
                || !input.keySet().equals(WHEEL_FIELDS)
                || !boot.equals(input.get("boot"))
                || !(input.get("event_sequence") instanceof Long)) {
            throw new IllegalArgumentException("PASSION_MCU: exact current wheel owner required");
        }

        PassionMcuProtocol.requireOwner(
                input.get("service_pid"), input.get("service_started_ms"), pid, start);
        long sequence = (Long) input.get("event_sequence");
        Object button = input.get("button");
        Object phase = input.get("phase");

        if (sequence <= wheelSequence
                || sequence > 0xffffffffL
                || (!"ok".equals(button) && !"passenger_home".equals(button))
                || (!"down".equals(phase) && !"up".equals(phase) && !"cancel".equals(phase))
                || !wheelPressMatches(
                        input.get("press_sequence"), sequence, "down".equals(phase))) {
            throw new IllegalArgumentException("PASSION_MCU: invalid or stale wheel edge");
        }

        return sequence;
    }

    private static boolean wheelPressMatches(Object press, long sequence, boolean down) {
        if (!(press instanceof Long) || (Long) press < 1) {
            return false;
        }

        return down ? (Long) press == sequence : (Long) press < sequence;
    }

    private Map<String, Object> recordWheel(Map<String, Object> receipt, String status) {
        receipt.put("status", status);
        wheelReceipt = Collections.unmodifiableMap(new HashMap<>(receipt));

        return wheelReceipt;
    }

    synchronized Map<String, Object> wheelStatus() {
        return wheelReceipt;
    }

    synchronized long wheelSequence() {
        return wheelSequence;
    }

    synchronized boolean wheelIdle() {
        return heldWheelButtons.isEmpty() && !wheelInFlight && !wheelPairInFlight;
    }

    private CarPropertyValue<Float> value() {
        return new CarPropertyValue<Float>(SOC, 0, Float.valueOf(snapshot.soc));
    }

    private void notifySoc() {
        if (closed || notifying || snapshot == null || listener == null || !subscribed) {
            return;
        }

        Snapshot pending = snapshot;
        // State is already readable if the original receiver synchronously reenters getProperty.
        notifying = true;

        try {
            listener.onPropertyChange(new CarPropertyEvent(0, value()));

            if (snapshot == pending) {
                snapshot =
                        new Snapshot(
                                boot,
                                pending.generation,
                                pending.soc,
                                pending.sourceSha256,
                                pending.tires,
                                pending.usageMode,
                                true);
            }
        } finally {
            notifying = false;
        }
    }

    private void refreshUsageProjection() {
        usageModeProjected =
                snapshot != null
                        && snapshot.usageMode != null
                        && "available".equals(usageModeConfig);

        if (!usageModeProjected) {
            attemptedUsageMode = null;
            usageModeOutcome = "pending";
        }
    }

    private void notifyUsageMode() {
        for (; ; ) {
            final Receiver receiver;
            final Integer mode;

            synchronized (this) {
                if (closed
                        || !usageModeProjected
                        || !usageModeSubscribed
                        || listener == null
                        || notifyingUsageMode
                        || snapshot.usageMode.equals(attemptedUsageMode)) {
                    return;
                }

                receiver = listener;
                mode = snapshot.usageMode;
                attemptedUsageMode = mode;
                usageModeOutcome = "pending";
                notifyingUsageMode = true;
            }

            String outcome = "outcome_unknown";

            try {
                // CarPropertyService also takes its registry lock before changing subscriptions.
                receiver.onPropertyChange(
                        new CarPropertyEvent(0, new CarPropertyValue<>(USAGE_MODE, 0, mode)));
                outcome = "returned";
            } catch (RuntimeException failure) {
                // checkstyle-allow IllegalCatch: the OEM receiver may throw after acting.
                outcome = "outcome_unknown";
            } finally {
                synchronized (this) {
                    if (mode.equals(attemptedUsageMode)) {
                        usageModeOutcome = outcome;
                    }

                    notifyingUsageMode = false;
                }
            }
        }
    }

    synchronized String usageModeStatus() {
        return usageModeConfig;
    }

    synchronized String usageModeCallbackStatus() {
        return usageModeProjected && snapshot.usageMode.equals(attemptedUsageMode)
                ? usageModeOutcome
                : "pending";
    }

    @Override
    public synchronized CarPropertyValue getProperty(int property, int area) {
        if (property == SOC && area == 0 && snapshot != null) {
            return value();
        }

        if (property == TPMS && area == 0 && tpmsPublished()) {
            return new CarPropertyValue<String>(TPMS, 0, snapshot.tires.payload());
        }

        if (property == USAGE_MODE && area == 0 && usageModeProjected) {
            return new CarPropertyValue<>(USAGE_MODE, 0, snapshot.usageMode);
        }

        return original.getProperty(property, area);
    }

    private boolean tpmsPublished() {
        return snapshot != null && snapshot.tires != null && "available".equals(tpmsConfig);
    }

    synchronized String tpmsStatus() {
        return tpmsConfig;
    }

    @Override
    public synchronized SparseArray<CarPropertyConfig<?>> getPropertyConfigMap() {
        SparseArray<CarPropertyConfig<?>> configs = original.getPropertyConfigMap();

        if (configs.get(SOC) == null) {
            throw new IllegalStateException("PASSION_MCU: original SOC config missing");
        }

        tpmsConfig = configStatus(configs, TPMS, String.class);
        usageModeConfig = configStatus(configs, USAGE_MODE, Integer.class);
        refreshUsageProjection();
        wheelHomeConfigured =
                "available".equals(configStatus(configs, KEY_INPUT, KeyInput.Entry.class));
        wheelPlayConfigured = "available".equals(configStatus(configs, KEY_PLAY, Integer.class));

        return configs;
    }

    private static String configStatus(
            SparseArray<CarPropertyConfig<?>> configs, int property, Class<?> type) {
        CarPropertyConfig<?> config = configs.get(property);

        if (config == null) {
            return "missing_oem_config";
        }

        return config.getPropertyId() == property && type.equals(config.getPropertyType())
                ? "available"
                : "unexpected_oem_config";
    }

    @Override
    public void setListener(final Receiver receiver) {
        synchronized (this) {
            original.setListener(
                    receiver == null
                            ? null
                            : new Receiver() {
                                @Override
                                public void onPropertyChange(
                                        java.util.List<CarPropertyEvent> events) {
                                    for (CarPropertyEvent event : events) {
                                        onPropertyChange(event);
                                    }
                                }

                                @Override
                                public void onPropertyChange(CarPropertyEvent event) {
                                    CarPropertyValue<?> value = event.getCarPropertyValue();

                                    if (value.getPropertyId() != SOC
                                            && !(value.getPropertyId() == USAGE_MODE
                                                    && value.getAreaId() == 0
                                                    && usageModeProjected)) {
                                        receiver.onPropertyChange(event);
                                    }
                                }

                                @Override
                                public void onPropertySetError(int property, int area) {
                                    if (property != SOC) {
                                        receiver.onPropertySetError(property, area);
                                    }
                                }
                            });

            listener = receiver;
            notifySoc();
        }

        notifyUsageMode();
    }

    @Override
    public void subscribeProperty(int property, float rate) {
        synchronized (this) {
            if (property == SOC) {
                subscribed = true;
                notifySoc();

                return;
            }

            original.subscribeProperty(property, rate);

            if (property == USAGE_MODE) {
                usageModeSubscribed = true;
            } else if (property == KEY_INPUT || property == KEY_PLAY) {
                wheelSubscriptions.add(property);
            }
        }

        if (property == USAGE_MODE) {
            notifyUsageMode();
        }
    }

    @Override
    public synchronized void unsubscribeProperty(int property) {
        if (property == SOC) {
            subscribed = false;
        } else {
            original.unsubscribeProperty(property);

            if (property == USAGE_MODE) {
                usageModeSubscribed = false;
            } else {
                wheelSubscriptions.remove(property);
            }
        }
    }

    @Override
    public synchronized void setProperty(CarPropertyValue value) {
        if (value != null
                && (value.getPropertyId() == SOC
                        || (value.getPropertyId() == TPMS && tpmsPublished())
                        || (value.getPropertyId() == USAGE_MODE
                                && value.getAreaId() == 0
                                && usageModeProjected))) {
            throw new UnsupportedOperationException("PASSION_MCU: projected input is read-only");
        }

        original.setProperty(value);
    }

    @Override
    public String getPermission(int property) {
        return original.getPermission(property);
    }

    @Override
    public float getSampleRate(int property) {
        return original.getSampleRate(property);
    }

    @Override
    public boolean enableDispatchInitValue() {
        return original.enableDispatchInitValue();
    }

    @Override
    public void init() {
        original.init();
    }

    @Override
    public synchronized void release() {
        closed = true;
        listener = null;
        subscribed = false;
        snapshot = null;
        refreshUsageProjection();
        wheelSubscriptions.clear();
        heldWheelButtons.clear();
        uncertainWheelReleases.clear();
        wheelReceipt = Collections.emptyMap();
        wheelPairReceipt = Collections.emptyMap();
        original.release();
    }
}
