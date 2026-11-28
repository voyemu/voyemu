package com.voyemu.vehicle;

import java.util.Arrays;
import java.util.HashSet;
import java.util.Map;

/** Closed projection of the host vehicle model. */
public final class PassionMcuProtocol {
    private static final String[] PRESSURES = {
        "pressure_fl", "pressure_fr", "pressure_rl", "pressure_rr"
    };
    public final String boot, sourceSha256;
    public final long generation;
    public final int soc;
    final TirePressure tires;
    final Integer usageMode;

    private PassionMcuProtocol(
            String boot,
            long generation,
            int soc,
            String sourceSha256,
            TirePressure tires,
            Integer usageMode) {
        this.boot = boot;
        this.generation = generation;
        this.soc = soc;
        this.sourceSha256 = sourceSha256;
        this.tires = tires;
        this.usageMode = usageMode;
    }

    static final class TirePressure {
        private final int[] raw;

        TirePressure(Map<String, Object> input) {
            raw = new int[PRESSURES.length];

            for (int i = 0; i < raw.length; i++) {
                Object value = input.get(PRESSURES[i]);

                if (!(value instanceof Integer)) {
                    throw new IllegalArgumentException("PASSION_MCU: exact TPMS integers required");
                }

                int pressure = (Integer) value;

                if (pressure != 255 && (pressure < 0 || pressure > 70)) {
                    throw new IllegalArgumentException("PASSION_MCU: TPMS pressure out of range");
                }

                raw[i] = pressure;
            }
        }

        static boolean same(TirePressure left, TirePressure right) {
            return left == right
                    || (left != null && right != null && Arrays.equals(left.raw, right.raw));
        }

        private static String bar(int value) {
            return value == 255 ? "null" : (value / 10) + "." + (value % 10);
        }

        String payload() {
            return "{\"TirePressure\":{\"FL\":"
                    + bar(raw[0])
                    + ",\"FR\":"
                    + bar(raw[1])
                    + ",\"RL\":"
                    + bar(raw[2])
                    + ",\"RR\":"
                    + bar(raw[3])
                    + "}}";
        }
    }

    public static void authorize(
            int caller, boolean dumpPermission, int serviceUid, String servicePackage) {
        if ((caller != 0 && caller != 2000)
                || !dumpPermission
                || serviceUid != 1000
                || !"com.mega.car".equals(servicePackage)) {
            throw new SecurityException(
                    "PASSION_MCU: root/shell DUMP and original system-UID Monza owner required");
        }
    }

    static void requireOwner(Object expectedPid, Object expectedStart, int pid, long start) {
        if (pid <= 0
                || start <= 0
                || !Integer.valueOf(pid).equals(expectedPid)
                || !Long.valueOf(start).equals(expectedStart)) {
            throw new IllegalArgumentException("PASSION_MCU: exact current process required");
        }
    }

    public static PassionMcuProtocol decode(Map<String, Object> input, String actualBoot) {
        HashSet<String> fields =
                new HashSet<String>(
                        Arrays.asList("schema", "boot", "sequence", "soc", "source_sha256"));
        Object schema = input == null ? null : input.get("schema");
        boolean withUsageMode = Integer.valueOf(3).equals(schema);
        boolean withTpms = withUsageMode || Integer.valueOf(2).equals(schema);

        if (withUsageMode) {
            fields.add("usage_mode");
        }

        if (withTpms) {
            fields.addAll(Arrays.asList(PRESSURES));
        }

        if (input == null
                || !input.keySet().equals(fields)
                || (!withTpms && !Integer.valueOf(1).equals(schema))
                || !(input.get("boot") instanceof String)
                || !actualBoot.equals(input.get("boot"))
                || !(input.get("sequence") instanceof Long)
                || !(input.get("soc") instanceof Integer)
                || !(input.get("source_sha256") instanceof String)) {
            throw new IllegalArgumentException("PASSION_MCU: exact typed projection required");
        }

        long sequence = (Long) input.get("sequence");
        int soc = (Integer) input.get("soc");
        String sha = (String) input.get("source_sha256");

        validateSource(actualBoot, sequence, soc, sha);
        Integer usageMode = withUsageMode ? usageMode(input.get("usage_mode")) : null;

        return new PassionMcuProtocol(
                actualBoot,
                sequence,
                soc,
                sha,
                withTpms ? new TirePressure(input) : null,
                usageMode);
    }

    private static void validateSource(String boot, long sequence, int soc, String sha) {
        if (!boot.matches("[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}")
                || sequence < 1
                || sequence > 0xffffffffL
                || soc < 0
                || soc > 100
                || sha.length() != 64
                || !sha.matches("[0-9a-f]{64}")) {
            throw new IllegalArgumentException("PASSION_MCU: projection value out of range");
        }
    }

    private static Integer usageMode(Object value) {
        if (!(value instanceof Integer) || (Integer) value < 0 || (Integer) value > 4) {
            throw new IllegalArgumentException("PASSION_MCU: usage mode out of range");
        }

        return (Integer) value;
    }
}
