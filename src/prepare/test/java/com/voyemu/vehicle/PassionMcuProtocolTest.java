package com.voyemu.vehicle;

import java.util.HashMap;
import java.util.Map;

public final class PassionMcuProtocolTest {
    static final String BOOT = "12345678-1234-1234-1234-123456789abc",
            SHA = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";

    static Map<String, Object> valid() {
        Map<String, Object> v = new HashMap<>();

        v.put("schema", 1);
        v.put("boot", BOOT);
        v.put("sequence", 1L);
        v.put("soc", 55);
        v.put("source_sha256", SHA);

        return v;
    }

    static void rejects(Runnable r) {
        try {
            r.run();
        } catch (IllegalArgumentException | SecurityException expected) {
            return;
        }

        throw new AssertionError("invalid protocol accepted");
    }

    public static void main(String[] args) {
        boolean ea = false;

        assert ea = true;

        if (!ea) {
            throw new AssertionError("-ea required");
        }

        PassionMcuProtocol.authorize(0, true, 1000, "com.mega.car");
        PassionMcuProtocol.authorize(2000, true, 1000, "com.mega.car");

        for (int caller : new int[] {1000, 1001, 10000, -1}) {
            rejects(() -> PassionMcuProtocol.authorize(caller, true, 1000, "com.mega.car"));
        }

        rejects(() -> PassionMcuProtocol.authorize(0, false, 1000, "com.mega.car"));
        rejects(() -> PassionMcuProtocol.authorize(0, true, 10000, "com.mega.car"));
        rejects(() -> PassionMcuProtocol.authorize(0, true, 1000, "foreign"));
        var v = valid();
        assert PassionMcuProtocol.decode(v, BOOT).soc == 55;
        var pressures = valid();
        pressures.putAll(
                Map.of(
                        "schema",
                        2,
                        "pressure_fl",
                        0,
                        "pressure_fr",
                        27,
                        "pressure_rl",
                        70,
                        "pressure_rr",
                        255));
        var tpms = PassionMcuProtocol.decode(pressures, BOOT);
        assert tpms.soc == 55;
        assert tpms.tires
                .payload()
                .equals("{\"TirePressure\":{\"FL\":0.0,\"FR\":2.7,\"RL\":7.0,\"RR\":null}}");

        for (Object invalid : new Object[] {-1, 71, 254, 256, 27L, "27", null}) {
            var bad = new HashMap<>(pressures);
            bad.put("pressure_fl", invalid);
            rejects(() -> PassionMcuProtocol.decode(bad, BOOT));
        }

        var mode = new HashMap<>(pressures);
        mode.put("schema", 3);
        mode.put("usage_mode", 4);
        assert PassionMcuProtocol.decode(mode, BOOT).soc == 55;
        PassionMcuProtocol.requireOwner(42, 100L, 42, 100L);
        rejects(() -> PassionMcuProtocol.requireOwner(42, 100L, 42, 101L));
        rejects(() -> PassionMcuProtocol.requireOwner(42, 100L, 51, 100L));
        rejects(() -> PassionMcuProtocol.requireOwner(42L, 100, 42, 100L));

        for (Object value : new Object[] {-1, 5, 255, 4L, "4", null}) {
            var bad = new HashMap<>(mode);
            bad.put("usage_mode", value);
            rejects(() -> PassionMcuProtocol.decode(bad, BOOT));
        }

        var incomplete = new HashMap<>(pressures);
        incomplete.remove("pressure_rl");
        rejects(() -> PassionMcuProtocol.decode(incomplete, BOOT));

        for (var entry :
                Map.<String, Object>of(
                                "schema",
                                1L,
                                "boot",
                                "22345678-1234-1234-1234-123456789abc",
                                "sequence",
                                1,
                                "soc",
                                55.0,
                                "source_sha256",
                                SHA + "a")
                        .entrySet()) {
            var bad = valid();
            bad.put(entry.getKey(), entry.getValue());
            rejects(() -> PassionMcuProtocol.decode(bad, BOOT));
        }

        for (Object seq : new Object[] {0L, -1L, 0x100000000L, 1.0, null}) {
            var bad = valid();
            bad.put("sequence", seq);
            rejects(() -> PassionMcuProtocol.decode(bad, BOOT));
        }

        for (Object soc : new Object[] {-1, 101, 55L, "55", null}) {
            var bad = valid();
            bad.put("soc", soc);
            rejects(() -> PassionMcuProtocol.decode(bad, BOOT));
        }

        for (String key : valid().keySet()) {
            var bad = valid();
            bad.remove(key);
            rejects(() -> PassionMcuProtocol.decode(bad, BOOT));
        }

        var bad = valid();
        bad.put("target", 80);
        rejects(() -> PassionMcuProtocol.decode(bad, BOOT));
        var max = valid();
        max.put("sequence", 0xffffffffL);
        max.put("soc", 100);
        assert PassionMcuProtocol.decode(max, BOOT).generation == 0xffffffffL;
        System.out.println(
                "PASS typed partial projection and caller/owner/boot/range/shape guards");
    }
}
