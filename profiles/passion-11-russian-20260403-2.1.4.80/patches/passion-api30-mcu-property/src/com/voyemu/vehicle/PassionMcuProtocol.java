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

    private PassionMcuProtocol(
            String boot, long generation, int soc, String sourceSha256, TirePressure tires) {
        this.boot = boot;
        this.generation = generation;
        this.soc = soc;
        this.sourceSha256 = sourceSha256;
        this.tires = tires;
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

    public static PassionMcuProtocol decode(Map<String, Object> input, String actualBoot) {
        HashSet<String> fields =
                new HashSet<String>(
                        Arrays.asList("schema", "boot", "sequence", "soc", "source_sha256"));
        boolean withTpms = input != null && Integer.valueOf(2).equals(input.get("schema"));

        if (withTpms) {
            fields.addAll(Arrays.asList(PRESSURES));
        }

        if (input == null
                || !input.keySet().equals(fields)
                || (!withTpms && !Integer.valueOf(1).equals(input.get("schema")))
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

        if (!actualBoot.matches("[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}")
                || sequence < 1
                || sequence > 0xffffffffL
                || soc < 0
                || soc > 100
                || sha.length() != 64
                || !sha.matches("[0-9a-f]{64}")) {
            throw new IllegalArgumentException("PASSION_MCU: projection value out of range");
        }

        return new PassionMcuProtocol(
                actualBoot, sequence, soc, sha, withTpms ? new TirePressure(input) : null);
    }
}
