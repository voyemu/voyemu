package com.qinggan.canbus.service;

import android.content.ContentProvider;
import android.content.Context;
import android.os.Binder;

import dalvik.system.PathClassLoader;

import com.qinggan.os.SystemProperties;

/**
 * The car type read of a firmware that ships no QGVehicle JAR: the fixed answer still comes from
 * the system-uid key store behind the same OEM wrapper, with the same caller gates.
 */
public class NvramVehicleProviderTest {
    static void check(boolean x) {
        if (!x) {
            throw new AssertionError();
        }
    }

    static void reject(VinIdentityProvider p) {
        int before = Binder.clears;

        try {
            p.call("getVehicleType", null, null);
            throw new AssertionError("unauthorized accepted");
        } catch (SecurityException ok) {
            check(Binder.clears == before);
        }
    }

    static void read(VinIdentityProvider p, String raw, int expected) {
        int clears = Binder.clears;
        int calls = SystemProperties.nvramCalls;

        SystemProperties.nvram = raw;
        var result = p.call("getVehicleType", null, null);

        check(Binder.clears == clears + 1 && Binder.restores == clears + 1 && !Binder.cleared);
        check(PathClassLoader.loads == 0 && VehicleFixtureState.calls == 0);
        check(SystemProperties.nvramCalls == calls + 1 && SystemProperties.calls == 0);
        check(expected == 0 ? result.isEmpty() : result.getInt("vehicle_type") == expected);
    }

    public static void main(String[] a) {
        PathClassLoader.fixture = null;
        Context c = new Context();
        ContentProvider.context = c;
        VinIdentityProvider p = new VinIdentityProvider();
        p.onCreate();
        Binder.uid = 10130;
        c.manager.signature = 0;
        c.manager.packages = new String[] {"com.baidu.naviauto"};
        read(p, "134", 134);
        PathClassLoader.fixture = a[0];
        VehicleFixtureState.value = 134;
        read(p, " 134x", 134);
        read(p, "135", 0);
        read(p, "", 0);
        read(p, "vehicle", 0);
        read(p, null, 0);
        SystemProperties.fail = true;
        read(p, "134", 0);
        SystemProperties.fail = false;
        SystemProperties.value = "synthetic";
        check("synthetic".equals(p.call("getVin", null, null).getString("vin")));
        c.manager.packages = new String[] {"other"};
        reject(p);
        Binder.uid = 1000;
        reject(p);
        check(PathClassLoader.loads == 0 && VehicleFixtureState.calls == 0);
        check(SystemProperties.nvramCalls == 7 && SystemProperties.calls == 1);
        check(Binder.clears == 8 && Binder.restores == 8 && !Binder.cleared);
        System.out.println(
                "PASS embedded: QGAPI key 43 only, no external lookup, caller gates and identity");
    }
}
