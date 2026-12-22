package com.qinggan.canbus.service;

final class VehicleStateProvider {
    interface Navigation {
        void write(java.io.OutputStream output) throws java.io.IOException;
    }

    static volatile Navigation navigation;
}
