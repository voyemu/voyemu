package com.qinggan.canbus.service;

import android.content.ContentProvider;
import android.content.Context;
import android.os.Binder;

import dalvik.system.PathClassLoader;

import com.qinggan.os.SystemProperties;

public class VehicleProviderTest {
    static void check(boolean x) {
        if (!x) {
            throw new AssertionError();
        }
    }

    static void reject(VinIdentityProvider p) {
        int c = Binder.clears;

        try {
            p.call("getVehicleType", null, null);
            throw new AssertionError("unauthorized accepted");
        } catch (SecurityException ok) {
            check(c == Binder.clears);
        }
    }

    static void read(VinIdentityProvider p, int expected) {
        int clears = Binder.clears;
        int loads = PathClassLoader.loads;
        int calls = VehicleFixtureState.calls;
        var result = p.call("getVehicleType", null, null);

        check(Binder.clears == clears + 1 && Binder.restores == clears + 1 && !Binder.cleared);
        check(PathClassLoader.loads == loads + 1);
        check(VehicleFixtureState.calls == calls + (PathClassLoader.fixture == null ? 0 : 1));
        check(SystemProperties.nvramCalls == 0 && SystemProperties.calls == 0);
        check(expected == 0 ? result.isEmpty() : result.getInt("vehicle_type") == expected);
    }

    public static void main(String[] a) throws Exception {
        Context c = new Context();

        ContentProvider.context = c;
        byte[] der = java.nio.file.Files.readAllBytes(java.nio.file.Path.of(a[1]));
        VinIdentityProvider p = new VinIdentityProvider(OemProviderTest.sha256(der));
        p.onCreate();
        Binder.uid = 10130;
        c.manager.signature = 0;
        SystemProperties.nvram = "134";
        PathClassLoader.fixture = null;
        read(p, 0);
        PathClassLoader.fixture = a[2];
        read(p, 0);
        PathClassLoader.fixture = a[0];
        VehicleFixtureState.value = 134;
        read(p, 134);
        VehicleFixtureState.value = 135;
        read(p, 0);
        VehicleFixtureState.value = 0;
        read(p, 0);
        VehicleFixtureState.fail = true;
        read(p, 0);
        VehicleFixtureState.fail = false;
        c.manager.packages = new String[] {"com.baidu.naviauto", "other"};
        reject(p);
        c.manager.packages = new String[] {"other"};
        reject(p);
        c.manager.packages = new String[] {"com.baidu.naviauto"};
        Binder.uid = 1000;
        reject(p);
        Binder.uid = 10130;
        c.manager.signature = -1;
        c.manager.signingInfo = null;
        reject(p);
        android.content.pm.Signature cert = new android.content.pm.Signature(der);
        android.content.pm.SigningInfo info = new android.content.pm.SigningInfo();
        info.current = new android.content.pm.Signature[] {cert};
        info.history = new android.content.pm.Signature[] {cert};
        c.manager.signingInfo = info;
        VehicleFixtureState.value = 134;
        read(p, 134);
        info.multiple = true;
        reject(p);
        int n = VehicleFixtureState.calls;

        try {
            p.call("getVehicleType", "43", null);
            throw new AssertionError();
        } catch (IllegalArgumentException expected) {
        }

        check(VehicleFixtureState.calls == n && PathClassLoader.loads == 7);
        check(Binder.clears == 7 && Binder.restores == 7 && !Binder.cleared);
        info.multiple = false;
        SystemProperties.value = "synthetic";
        check("synthetic".equals(p.call("getVin", null, null).getString("vin")));
        check(SystemProperties.calls == 1 && SystemProperties.nvramCalls == 0);
        check(PathClassLoader.loads == 7 && VehicleFixtureState.calls == 6);
        check(Binder.clears == 8 && Binder.restores == 8 && !Binder.cleared);

        try {
            Class.forName("com.qinggan.vehicle.VehicleConfigHelper", false, c.getClassLoader());
            throw new AssertionError("parent polluted");
        } catch (ClassNotFoundException expected) {
        }

        System.out.println(
                "PASS external: 134 only, missing class/error/wrong type empty, no key 43,"
                        + " caller gates and identity");
    }
}
