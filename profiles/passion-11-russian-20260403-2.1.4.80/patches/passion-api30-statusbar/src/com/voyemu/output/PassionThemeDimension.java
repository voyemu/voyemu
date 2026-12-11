package com.voyemu.output;

import android.content.Context;
import android.content.res.TypedArray;

/** The SDK theme may specify the media settings button radius as a literal dimension. */
public final class PassionThemeDimension {
    private PassionThemeDimension() {}

    public static int pixels(Context context, int attribute) {
        TypedArray values = context.obtainStyledAttributes(new int[] {attribute});

        try {
            return values.getDimensionPixelSize(0, 0);
        } finally {
            values.recycle();
        }
    }
}
