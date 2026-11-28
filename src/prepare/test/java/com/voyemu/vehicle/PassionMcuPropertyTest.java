package com.voyemu.vehicle;

import android.util.SparseArray;

import com.mega.car.hal.IProperty;

import mega.car.hardware.CarPropertyConfig;
import mega.car.hardware.CarPropertyValue;
import mega.car.hardware.property.CarPropertyEvent;

public final class PassionMcuPropertyTest {
    private static final String BOOT = "12345678-1234-1234-1234-123456789abc";
    private static final String SHA =
            "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
    private static final int SOC = PassionMcuProperty.SOC;
    private static final int TPMS = 0x09000001;

    private static final class Original implements IProperty {
        int reads, writes, subscriptions, errors, events, releases;
        final SparseArray<CarPropertyConfig<?>> configs = new SparseArray<>();

        @Override
        public boolean enableDispatchInitValue() {
            return true;
        }

        @Override
        public float getSampleRate(int property) {
            return -1;
        }

        @Override
        public void init() {}

        Receiver receiver;

        @Override
        public CarPropertyValue getProperty(int property, int area) {
            reads++;

            return null;
        }

        @Override
        public SparseArray<CarPropertyConfig<?>> getPropertyConfigMap() {
            return configs;
        }

        @Override
        public void setListener(Receiver receiver) {
            this.receiver = receiver;
        }

        @Override
        public void subscribeProperty(int property, float rate) {
            subscriptions++;
        }

        @Override
        public void unsubscribeProperty(int property) {
            subscriptions--;
        }

        @Override
        public void setProperty(CarPropertyValue value) {
            writes++;
        }

        @Override
        public String getPermission(int property) {
            return "original-permission";
        }

        @Override
        public void release() {
            releases++;
        }
    }

    private static void rejects(Runnable action) {
        try {
            action.run();
        } catch (IllegalArgumentException
                | IllegalStateException
                | UnsupportedOperationException expected) {
            return;
        }

        throw new AssertionError("operation unexpectedly accepted");
    }

    public static void main(String[] args) {
        boolean assertions = false;

        assert assertions = true;

        if (!assertions) {
            throw new AssertionError("run with -ea");
        }

        Original original = new Original();
        PassionMcuProperty bridge = new PassionMcuProperty(original, BOOT);
        assert bridge.status() == null;
        assert bridge.getProperty(SOC, 0)
                == null; // Never invent the fixture SOC before host submission.
        rejects(() -> bridge.getPropertyConfigMap()); // No fabricated OEM config.
        rejects(() -> bridge.submit(BOOT, 0, 55, SHA));
        rejects(() -> bridge.submit(BOOT, 1, 101, SHA));
        rejects(() -> bridge.submit("22345678-1234-1234-1234-123456789abc", 1, 55, SHA));
        assert bridge.status() == null;
        assert !bridge.submit(BOOT, 1, 55, SHA).callbackReturned;
        assert bridge.getProperty(SOC, 0).getValue().equals(Float.valueOf(55));
        assert bridge.getProperty(SOC, 1) == null;
        final int[] callbacks = {0};
        bridge.setListener(
                new IProperty.Receiver() {
                    @Override
                    public void onPropertyChange(java.util.List<CarPropertyEvent> events) {
                        for (CarPropertyEvent event : events) {
                            onPropertyChange(event);
                        }
                    }

                    @Override
                    public void onPropertyChange(CarPropertyEvent event) {
                        callbacks[0]++;
                        assert event.getCarPropertyValue()
                                .getValue()
                                .equals(bridge.getProperty(SOC, 0).getValue());
                    }

                    @Override
                    public void onPropertySetError(int property, int area) {
                        original.errors++;
                    }
                });
        bridge.subscribeProperty(SOC, 0);
        assert callbacks[0] == 1 && bridge.status().callbackReturned;
        assert bridge.submit(BOOT, 1, 55, SHA).callbackReturned && callbacks[0] == 1;
        assert bridge.submit(BOOT, 2, 61, SHA).callbackReturned && callbacks[0] == 2;
        assert bridge.getProperty(SOC, 0).getValue().equals(Float.valueOf(61));
        rejects(() -> bridge.submit(BOOT, 1, 55, SHA));
        rejects(() -> bridge.submit(BOOT, 2, 55, SHA));
        assert bridge.status().generation == 2 && bridge.status().soc == 61;
        int target = 0x05000007;
        bridge.getProperty(target, 0);
        bridge.setProperty(new CarPropertyValue<Integer>(target, 0, Integer.valueOf(80)));
        assert original.writes == 1;
        rejects(() -> bridge.setProperty(new CarPropertyValue<Float>(SOC, 0, Float.valueOf(80))));
        bridge.unsubscribeProperty(SOC);
        bridge.submit(BOOT, 3, 0, SHA);
        assert !bridge.status().callbackReturned && callbacks[0] == 2;
        bridge.subscribeProperty(SOC, 0);
        assert bridge.status().callbackReturned && callbacks[0] == 3;
        bridge.release();
        assert original.releases == 1 && bridge.status() == null;
        rejects(() -> bridge.submit(BOOT, 4, 100, SHA));

        Original failingOriginal = new Original();
        PassionMcuProperty retry = new PassionMcuProperty(failingOriginal, BOOT);
        final boolean[] fail = {true};
        retry.setListener(
                new IProperty.Receiver() {
                    @Override
                    public void onPropertyChange(java.util.List<CarPropertyEvent> events) {
                        for (CarPropertyEvent event : events) {
                            onPropertyChange(event);
                        }
                    }

                    @Override
                    public void onPropertyChange(CarPropertyEvent event) {
                        if (fail[0]) {
                            throw new IllegalStateException("receiver unavailable");
                        }
                    }

                    @Override
                    public void onPropertySetError(int property, int area) {}
                });
        retry.subscribeProperty(SOC, 0);
        rejects(() -> retry.submit(BOOT, 7, 23, SHA));
        assert retry.status().generation == 7 && !retry.status().callbackReturned;
        assert retry.getProperty(SOC, 0).getValue().equals(Float.valueOf(23));
        fail[0] = false;
        assert retry.submit(BOOT, 7, 23, SHA).callbackReturned;
        rejects(() ->
                retry.submit(
                        BOOT,
                        7,
                        23,
                        "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"));
        final PassionMcuProperty reentrant = new PassionMcuProperty(new Original(), BOOT);
        reentrant.setListener(
                new IProperty.Receiver() {
                    @Override
                    public void onPropertyChange(java.util.List<CarPropertyEvent> events) {
                        for (CarPropertyEvent e : events) {
                            onPropertyChange(e);
                        }
                    }

                    @Override
                    public void onPropertyChange(CarPropertyEvent event) {
                        if (reentrant.status().generation == 1) {
                            reentrant.submit(BOOT, 2, 62, SHA);
                        }
                    }

                    @Override
                    public void onPropertySetError(int property, int area) {}
                });
        reentrant.subscribeProperty(SOC, 0);
        assert !reentrant.submit(BOOT, 1, 25, SHA).callbackReturned;
        assert reentrant.status().generation == 2 && reentrant.status().soc == 62;
        assert reentrant.submit(BOOT, 2, 62, SHA).callbackReturned;
        checkTpms();
        checkUsageMode();
        checkUsageModeDrain();
        checkWheel();
        checkWheelPair();
        System.out.println(
                "PASS MCU generations, receiver retry, reentrant ownership and original TPMS"
                        + " configuration");
    }

    private static void checkTpms() {
        Original tpmsOriginal = new Original();

        tpmsOriginal.configs.put(SOC, new CarPropertyConfig<>(SOC, Float.class));
        var input = PassionMcuProtocolTest.valid();
        input.putAll(
                java.util.Map.of(
                        "schema",
                        2,
                        "pressure_fl",
                        21,
                        "pressure_fr",
                        22,
                        "pressure_rl",
                        23,
                        "pressure_rr",
                        24));
        var projection = PassionMcuProtocol.decode(input, BOOT);
        var missing = new PassionMcuProperty(tpmsOriginal, BOOT);
        assert missing.getPropertyConfigMap() == tpmsOriginal.configs;
        missing.submit(projection);
        assert missing.tpmsStatus().equals("missing_oem_config");
        assert missing.getProperty(TPMS, 0) == null;
        assert missing.getProperty(SOC, 0).getValue().equals(Float.valueOf(55));

        tpmsOriginal.configs.put(TPMS, new CarPropertyConfig<>(TPMS, Integer.class));
        var wrongType = new PassionMcuProperty(tpmsOriginal, BOOT);
        assert wrongType.getPropertyConfigMap() == tpmsOriginal.configs;
        wrongType.submit(projection);
        assert wrongType.tpmsStatus().equals("unexpected_oem_config");
        assert wrongType.getProperty(TPMS, 0) == null;

        tpmsOriginal.configs.put(TPMS, new CarPropertyConfig<>(TPMS, String.class));
        var tires = new PassionMcuProperty(tpmsOriginal, BOOT);
        assert tires.getPropertyConfigMap() == tpmsOriginal.configs;
        assert tires.getProperty(TPMS, 0) == null;
        tires.submit(projection);
        assert tires.tpmsStatus().equals("available");
        assert tires.getProperty(TPMS, 0)
                .getValue()
                .equals("{\"TirePressure\":{\"FL\":2.1,\"FR\":2.2,\"RL\":2.3,\"RR\":2.4}}");
        assert tires.getProperty(TPMS, 1) == null;
        assert tires.getPermission(TPMS).equals("original-permission");
        rejects(() -> tires.setProperty(new CarPropertyValue<String>(TPMS, 0, "arbitrary")));
        input.put("pressure_rr", 25);
        rejects(() -> tires.submit(PassionMcuProtocol.decode(input, BOOT)));
    }

    private static void subscribeOnChange(PassionMcuProperty bridge, int property) {
        if (0.0f > bridge.getSampleRate(property)) {
            bridge.subscribeProperty(property, 0.0f);
        }
    }

    private static void checkUsageMode() {
        final int mode = 0x0900003f;
        Original original = new Original();

        original.configs.put(SOC, new CarPropertyConfig<>(SOC, Float.class));
        original.configs.put(mode, new CarPropertyConfig<>(mode, Integer.class));
        PassionMcuProperty bridge = new PassionMcuProperty(original, BOOT);
        assert bridge.getPropertyConfigMap() == original.configs;
        assert bridge.getProperty(mode, 0) == null;
        java.util.List<Integer> events = new java.util.ArrayList<>();
        bridge.setListener(
                new IProperty.Receiver() {
                    @Override
                    public void onPropertyChange(java.util.List<CarPropertyEvent> batch) {
                        for (var event : batch) {
                            onPropertyChange(event);
                        }
                    }

                    @Override
                    public void onPropertyChange(CarPropertyEvent event) {
                        assert !Thread.holdsLock(bridge);
                        var property = event.getCarPropertyValue();

                        assert property.getPropertyId() == mode;
                        assert property.getAreaId() == 0;
                        assert property.getValue().equals(bridge.getProperty(mode, 0).getValue());
                        events.add((Integer) property.getValue());
                    }

                    @Override
                    public void onPropertySetError(int property, int area) {}
                });
        subscribeOnChange(bridge, mode);
        assert original.subscriptions == 1;
        var input = PassionMcuProtocolTest.valid();
        input.putAll(
                java.util.Map.of(
                        "schema",
                        3,
                        "pressure_fl",
                        21,
                        "pressure_fr",
                        22,
                        "pressure_rl",
                        23,
                        "pressure_rr",
                        24,
                        "usage_mode",
                        4));
        bridge.submit(PassionMcuProtocol.decode(input, BOOT));
        assert bridge.getProperty(mode, 0).getValue().equals(4);
        assert bridge.getProperty(mode, 1) == null;
        assert events.equals(java.util.List.of(4));

        input.put("sequence", 2L);
        bridge.submit(PassionMcuProtocol.decode(input, BOOT));
        assert events.equals(java.util.List.of(4));
        rejects(() -> bridge.setProperty(new CarPropertyValue<>(mode, 0, 0)));
        original.receiver.onPropertyChange(
                new CarPropertyEvent(0, new CarPropertyValue<>(mode, 0, 2)));
        assert events.equals(java.util.List.of(4));

        input.put("sequence", 3L);
        input.put("usage_mode", 0);
        bridge.submit(PassionMcuProtocol.decode(input, BOOT));
        bridge.submit(PassionMcuProtocol.decode(input, BOOT));
        assert events.equals(java.util.List.of(4, 0));
    }

    private static void checkUsageModeDrain() {
        final int mode = 0x0900003f;
        Original original = new Original();

        original.configs.put(SOC, new CarPropertyConfig<>(SOC, Float.class));
        original.configs.put(mode, new CarPropertyConfig<>(mode, Integer.class));
        PassionMcuProperty bridge = new PassionMcuProperty(original, BOOT);
        bridge.getPropertyConfigMap();
        var updates = new java.util.ArrayList<Integer>();
        var input = PassionMcuProtocolTest.valid();
        input.putAll(
                java.util.Map.of(
                        "schema",
                        3,
                        "usage_mode",
                        4,
                        "pressure_fl",
                        21,
                        "pressure_fr",
                        22,
                        "pressure_rl",
                        23,
                        "pressure_rr",
                        24));
        bridge.setListener(
                new IProperty.Receiver() {
                    @Override
                    public void onPropertyChange(java.util.List<CarPropertyEvent> batch) {
                        for (var event : batch) {
                            onPropertyChange(event);
                        }
                    }

                    @Override
                    public void onPropertyChange(CarPropertyEvent event) {
                        int value = (Integer) event.getCarPropertyValue().getValue();

                        updates.add(value);

                        if (value == 4) {
                            input.put("sequence", 2L);
                            input.put("usage_mode", 0);
                            bridge.submit(PassionMcuProtocol.decode(input, BOOT));
                            assert bridge.usageModeCallbackStatus().equals("pending");
                        }

                        if (value != 0) {
                            throw new IllegalStateException(
                                    "receiver threw after entering the transition");
                        }
                    }

                    @Override
                    public void onPropertySetError(int property, int area) {}
                });
        subscribeOnChange(bridge, mode);
        bridge.submit(PassionMcuProtocol.decode(input, BOOT));
        assert updates.equals(java.util.List.of(4, 0));
        assert bridge.usageModeCallbackStatus().equals("returned");

        input.put("sequence", 3L);
        input.put("usage_mode", 3);
        bridge.submit(PassionMcuProtocol.decode(input, BOOT));
        assert bridge.usageModeCallbackStatus().equals("outcome_unknown");

        input.put("sequence", 4L);
        bridge.submit(PassionMcuProtocol.decode(input, BOOT));
        assert updates.equals(java.util.List.of(4, 0, 3));
        assert bridge.usageModeCallbackStatus().equals("outcome_unknown");
    }

    private static void checkWheel() {
        var original = new Original();

        original.configs.put(SOC, new CarPropertyConfig<>(SOC, Float.class));
        original.configs.put(
                0x17000001,
                new CarPropertyConfig<>(0x17000001, mega.car.config.KeyInput.Entry.class));
        original.configs.put(0x07000016, new CarPropertyConfig<>(0x07000016, Integer.class));
        var bridge = new PassionMcuProperty(original, BOOT);
        assert bridge.getPropertyConfigMap() == original.configs;
        var projection = PassionMcuProtocolTest.valid();
        projection.putAll(
                java.util.Map.of(
                        "schema",
                        3,
                        "usage_mode",
                        0,
                        "pressure_fl",
                        21,
                        "pressure_fr",
                        22,
                        "pressure_rl",
                        23,
                        "pressure_rr",
                        24));
        bridge.submit(PassionMcuProtocol.decode(projection, BOOT));

        var phases = new java.util.ArrayList<String>();
        final boolean[] failRelease = {false};
        bridge.setListener(
                new IProperty.Receiver() {
                    @Override
                    public void onPropertyChange(java.util.List<CarPropertyEvent> batch) {
                        for (var event : batch) {
                            onPropertyChange(event);
                        }
                    }

                    @Override
                    public void onPropertyChange(CarPropertyEvent event) {
                        assert !Thread.holdsLock(bridge);
                        var value = event.getCarPropertyValue();

                        assert value.getAreaId() == 0;

                        if (value.getValue() instanceof mega.car.config.KeyInput.Entry entry) {
                            assert value.getPropertyId() == 0x17000001;
                            assert entry.keyCode == 18;

                            if (!entry.status && failRelease[0]) {
                                throw new IllegalStateException("receiver failed before release");
                            }

                            phases.add("home:" + entry.status);
                        } else {
                            assert value.getPropertyId() == 0x07000016;
                            phases.add("media:" + value.getValue());
                        }
                    }

                    @Override
                    public void onPropertySetError(int property, int area) {}
                });
        subscribeOnChange(bridge, 0x17000001);
        subscribeOnChange(bridge, 0x07000016);

        java.util.function.Function<java.util.Map<String, Object>, java.util.Map<String, Object>>
                send = event -> bridge.submitWheel(event, 42, 100L);
        java.util.Map<String, Object> edge =
                new java.util.HashMap<>(
                        java.util.Map.of(
                                "boot",
                                BOOT,
                                "service_pid",
                                42,
                                "service_started_ms",
                                100L,
                                "press_sequence",
                                1L,
                                "event_sequence",
                                1L,
                                "button",
                                "passenger_home",
                                "phase",
                                "down"));
        assert send.apply(edge).get("status").equals("oem_callback_returned");
        rejects(() -> send.apply(edge));
        edge.put("event_sequence", 2L);
        edge.put("phase", "up");
        edge.put("service_started_ms", 101L);
        rejects(() -> send.apply(edge));
        edge.put("service_started_ms", 100L);
        bridge.unsubscribeProperty(0x17000001);
        assert send.apply(edge).get("status").equals("oem_unavailable");
        subscribeOnChange(bridge, 0x17000001);

        edge.put("event_sequence", 3L);
        edge.put("press_sequence", 3L);
        edge.put("phase", "down");
        assert send.apply(edge).get("status").equals("phase_mismatch");
        edge.put("event_sequence", 4L);
        edge.put("phase", "up");
        assert send.apply(edge).get("status").equals("phase_mismatch");
        assert phases.equals(java.util.List.of("home:true"));

        edge.put("event_sequence", 5L);
        edge.put("press_sequence", 1L);
        edge.put("phase", "cancel");
        assert send.apply(edge).get("status").equals("oem_callback_returned");
        edge.put("event_sequence", 6L);
        assert send.apply(edge).get("status").equals("press_not_held");

        edge.put("button", "ok");
        edge.put("event_sequence", 7L);
        edge.put("press_sequence", 7L);
        edge.put("phase", "down");
        assert send.apply(edge).get("status").equals("oem_callback_returned");
        edge.put("event_sequence", 8L);
        edge.put("phase", "cancel");
        assert send.apply(edge).get("status").equals("oem_callback_returned");
        assert phases.equals(java.util.List.of("home:true", "home:false", "media:1", "media:0"));
        assert bridge.wheelIdle() && bridge.wheelSequence() == 8;

        edge.put("event_sequence", 9L);
        edge.put("press_sequence", 9L);
        edge.put("button", "passenger_home");
        edge.put("phase", "down");
        assert send.apply(edge).get("status").equals("oem_callback_returned");
        edge.put("event_sequence", 10L);
        edge.put("phase", "up");
        failRelease[0] = true;
        rejects(() -> send.apply(edge));
        failRelease[0] = false;
        assert bridge.wheelStatus().get("status").equals("outcome_unknown");
        edge.put("event_sequence", 11L);
        edge.put("phase", "cancel");
        assert send.apply(edge).get("status").equals("outcome_unknown");
        assert !bridge.wheelIdle() && bridge.wheelSequence() == 11;
        assert phases.equals(
                java.util.List.of("home:true", "home:false", "media:1", "media:0", "home:true"));
    }

    private static void checkWheelPair() {
        Original original = new Original();

        original.configs.put(SOC, new CarPropertyConfig<>(SOC, Float.class));
        original.configs.put(
                0x17000001,
                new CarPropertyConfig<>(0x17000001, mega.car.config.KeyInput.Entry.class));
        PassionMcuProperty bridge = new PassionMcuProperty(original, BOOT);
        bridge.getPropertyConfigMap();
        var projection = PassionMcuProtocolTest.valid();
        projection.putAll(
                java.util.Map.of(
                        "schema",
                        3,
                        "usage_mode",
                        0,
                        "pressure_fl",
                        21,
                        "pressure_fr",
                        22,
                        "pressure_rl",
                        23,
                        "pressure_rr",
                        24));
        bridge.submit(PassionMcuProtocol.decode(projection, BOOT));

        final long[] clock = {100_000_000L};
        final int[] sleepCount = {0};
        var timing =
                new PassionMcuProperty.WheelTiming() {
                    @Override
                    long now() {
                        return clock[0];
                    }

                    @Override
                    void sleepNanos(long remaining) {
                        assert remaining > 0;
                        ++sleepCount[0];
                        clock[0] += Math.min(remaining, 50_000_000L);
                    }
                };
        var observed = new java.util.ArrayList<Long>();
        final boolean[] failedRelease = {false};
        bridge.setListener(
                new IProperty.Receiver() {
                    @Override
                    public void onPropertyChange(java.util.List<CarPropertyEvent> batch) {
                        for (var event : batch) {
                            onPropertyChange(event);
                        }
                    }

                    @Override
                    public void onPropertyChange(CarPropertyEvent event) {
                        var key =
                                (mega.car.config.KeyInput.Entry)
                                        event.getCarPropertyValue().getValue();

                        assert key.keyCode == 18;
                        observed.add(clock[0]);

                        if (key.status) {
                            clock[0] += 30_000_000L;
                        } else if (failedRelease[0]) {
                            throw new IllegalStateException("OEM release outcome unknown");
                        }
                    }

                    @Override
                    public void onPropertySetError(int property, int area) {}
                });
        subscribeOnChange(bridge, 0x17000001);

        var pair =
                new java.util.HashMap<String, Object>(
                        java.util.Map.of(
                                "boot",
                                BOOT,
                                "service_pid",
                                42,
                                "service_started_ms",
                                100L,
                                "press_sequence",
                                1L,
                                "event_sequence",
                                1L,
                                "up_sequence",
                                2L,
                                "button",
                                "passenger_home",
                                "phase",
                                "down",
                                "hold_ms",
                                150));
        var result = bridge.submitWheelPair(pair, 42, 100L, timing);
        assert observed.equals(java.util.List.of(100_000_000L, 250_000_000L));
        assert sleepCount[0] == 3;
        assert Boolean.FALSE.equals(result.get("interrupted"));
        assert Long.valueOf(150_000_000L).equals(result.get("elapsed_ns"));
        assert ((java.util.Map<?, ?>) result.get("down"))
                .get("receiver_started_ns")
                .equals(observed.get(0));
        assert ((java.util.Map<?, ?>) result.get("up"))
                .get("receiver_started_ns")
                .equals(observed.get(1));
        assert bridge.wheelIdle();
        assert bridge.wheelPairStatus().equals(result);
        rejects(() -> bridge.submitWheelPair(pair, 42, 100L, timing));
        assert observed.size() == 2;

        pair.put("event_sequence", 3L);
        pair.put("press_sequence", 3L);
        pair.put("up_sequence", 4L);
        pair.put("hold_ms", 2001);
        rejects(() -> bridge.submitWheelPair(pair, 42, 100L, timing));
        pair.put("hold_ms", 2000);
        bridge.unsubscribeProperty(0x17000001);
        result = bridge.submitWheelPair(pair, 42, 100L, timing);
        assert ((java.util.Map<?, ?>) result.get("down")).get("status").equals("oem_unavailable");
        assert ((java.util.Map<?, ?>) result.get("up")).get("status").equals("press_not_held");
        assert observed.size() == 2 && sleepCount[0] == 3;
        assert result.containsKey("elapsed_ns") && result.get("elapsed_ns") == null;

        subscribeOnChange(bridge, 0x17000001);
        failedRelease[0] = true;
        pair.put("event_sequence", 5L);
        pair.put("press_sequence", 5L);
        pair.put("up_sequence", 6L);
        pair.put("hold_ms", 50);
        result = bridge.submitWheelPair(pair, 42, 100L, timing);
        assert ((java.util.Map<?, ?>) result.get("down"))
                .get("status")
                .equals("oem_callback_returned");
        assert ((java.util.Map<?, ?>) result.get("up")).get("status").equals("outcome_unknown");
        assert !bridge.wheelIdle();
        assert observed.size() == 4 && observed.get(3) - observed.get(2) == 50_000_000L;
        rejects(() -> bridge.submitWheelPair(pair, 42, 100L, timing));
        assert observed.size() == 4;
    }
}
