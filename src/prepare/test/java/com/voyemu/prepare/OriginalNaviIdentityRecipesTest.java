package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

public final class OriginalNaviIdentityRecipesTest {
    static final class Target implements Recipes.Target {
        final String expected;

        @Override
        public String originalPin() {
            return expected;
        }

        String pin;
        int validate, apply;

        Target(String p) {
            expected = p;
            pin = p;
        }

        @Override
        public int api() {
            return 30;
        }

        @Override
        public String abi() {
            return "arm64-v8a";
        }

        @Override
        public String profile() {
            return "free-11-chinese-20260731-7.3.1";
        }

        @Override
        public Path work() {
            return Path.of(".");
        }

        @Override
        public Path output() {
            return Path.of(".");
        }

        @Override
        public Map<String, Path> uses() {
            return Map.of();
        }

        @Override
        public String originalSha256() {
            return pin;
        }

        @Override
        public void addDex(String s) {
            throw new AssertionError();
        }

        @Override
        public void putEntry(Path p, String s) {
            throw new AssertionError();
        }

        @Override
        public void removeEntry(String s) {
            throw new AssertionError();
        }

        @Override
        public void useLibraries(List<String> s) {
            throw new AssertionError();
        }

        @Override
        public void guardOriginalNaviVin(boolean b) {
            if (b) {
                apply++;
            } else {
                validate++;
            }
        }

        @Override
        public void guardOriginalNaviVehicle(boolean b) {
            if (b) {
                apply++;
            } else {
                validate++;
            }
        }
    }

    static void check(boolean b) {
        if (!b) {
            throw new AssertionError();
        }
    }

    static void check(boolean b, String why) {
        if (!b) {
            throw new AssertionError(why);
        }
    }

    static void reject(String n, Map<String, Object> m, Target t) throws Exception {
        try {
            Recipes.apply(n, m, t);
            throw new AssertionError("invalid recipe accepted");
        } catch (Failure expected) {
            // Rejection is the expected outcome.
        }
    }

    public static void main(String[] args) throws Exception {
        for (String profile :
                List.of("free-11-chinese-20250710-6.11.1", "free-11-chinese-20260731-7.3.1")) {
            // The vehicle guard follows the QGVehicle JAR of the profile that ships one and rides
            // the QGAPI JAR otherwise; the VIN guard always rides the QGAPI JAR.
            var definition =
                    Json.object(
                            Json.parse(
                                    Files.readString(
                                            Path.of("profiles", profile, "profile.json"))));
            boolean external = Json.obj(definition, "original").containsKey("QGVehicle");
            var patches = Json.obj(definition, "patches");

            if (external) {
                check(
                        Json.obj(patches, "original-navi-vehicle")
                                .equals(
                                        Map.of(
                                                "input", "original:QGVehicle",
                                                "type", "jar",
                                                "steps", List.of("original-navi-vehicle.json"))),
                        "vehicle patch input differs");
            } else {
                check(
                        Json.list(Json.obj(patches, "QGAPI").get("steps"))
                                .contains("original-navi-vehicle.json"),
                        "QGAPI vehicle step missing");
            }

            for (String name : List.of("original-navi-vin.json", "original-navi-vehicle.json")) {
                Path p = Path.of("profiles", profile, "patches", name);
                Map<String, Object> m = new HashMap<>(Json.object(Json.parse(Files.readString(p))));
                m.put("sourceSha256", "a".repeat(64));
                String pin =
                        (String)
                                Json.list(Json.obj(m, "constants").get("original_sha256_allowlist"))
                                        .get(0);
                Target t = new Target(pin);
                Recipes.validateApi30(name, m, t);
                check(t.validate == 1 && t.apply == 0);
                Recipes.apply(name, m, t);
                check(t.validate == 2 && t.apply == 1);
                t.pin = "0".repeat(64);
                reject(name, m, t);
                t.pin = pin;
                Map<String, Object> bad = new HashMap<>(m);
                bad.put("helper", "other");
                reject(name, bad, t);
            }
        }

        System.out.println("PASS inactive identity recipe dispatch and helper/pin negatives");
    }
}
