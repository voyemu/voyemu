package com.voyemu.output;

import android.view.Display;
import android.view.IWindowManager;

/**
 * Only the default display takes the AOSP navigation bar. The head unit draws navigation on its
 * other displays itself, so the stock bar asks the window manager and is answered here.
 */
public final class StockNavigationBarWindow {
    private StockNavigationBarWindow() {}

    public static boolean hasNavigationBar(IWindowManager service, int displayId) {
        if (displayId != Display.DEFAULT_DISPLAY) {
            return false;
        }

        return service != null && service.hasNavigationBar(displayId);
    }
}
