package com.qinggan.vehicle;

import com.qinggan.canbus.service.VehicleFixtureState;

/** A plausible value with the wrong OEM return type must not enter the QGAPI parser. */
public class VehicleConfigHelper {
    public static String getVehicleTypeID() {
        VehicleFixtureState.calls++;

        return "134";
    }
}
