package com.qinggan.canbus.service;

import android.content.ContentProvider;
import android.content.Context;
import android.os.Binder;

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

    public static void main(String[] a) throws Exception {
        dalvik.system.PathClassLoader.fixture = null;
        Context c = new Context();
        ContentProvider.context = c;
        VinIdentityProvider p = new VinIdentityProvider();
        p.onCreate();
        Binder.uid = 10130;
        c.manager.signature = 0;
        c.manager.packages = new String[] {"com.baidu.naviauto"};
        int before = SystemProperties.nvramCalls;
        SystemProperties.nvram = "134";
        check(p.call("getVehicleType", null, null).getInt("vehicle_type") == 134);
        check(SystemProperties.nvramCalls == before + 1);
        SystemProperties.nvram = " 134x";
        check(p.call("getVehicleType", null, null).getInt("vehicle_type") == 134);
        SystemProperties.nvram = "135";
        check(p.call("getVehicleType", null, null).isEmpty());
        SystemProperties.nvram = "";
        check(p.call("getVehicleType", null, null).isEmpty());
        SystemProperties.nvram = "vehicle";
        check(p.call("getVehicleType", null, null).isEmpty());
        SystemProperties.fail = true;
        check(p.call("getVehicleType", null, null).isEmpty());
        SystemProperties.fail = false;
        c.manager.packages = new String[] {"other"};
        reject(p);
        Binder.uid = 1000;
        reject(p);
        System.out.println(
                "PASS fixed vehicle getter without a QGVehicle JAR: key-134 only,"
                        + " digits parsed, caller gates intact");
    }
}
