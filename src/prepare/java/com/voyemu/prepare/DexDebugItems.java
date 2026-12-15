package com.voyemu.prepare;

import org.jf.dexlib2.builder.MutableMethodImplementation;
import org.jf.dexlib2.iface.MethodImplementation;
import org.jf.dexlib2.iface.debug.DebugItem;
import org.jf.dexlib2.iface.debug.EndLocal;
import org.jf.dexlib2.iface.debug.RestartLocal;
import org.jf.dexlib2.immutable.debug.ImmutableEndLocal;
import org.jf.dexlib2.immutable.debug.ImmutableRestartLocal;

import java.util.ArrayList;
import java.util.List;

final class DexDebugItems {
    private DexDebugItems() {}

    static List<DebugItem> preserve(
            MethodImplementation origin, MutableMethodImplementation changed, String error) {
        var old = origin.getDebugItems().iterator();
        var result = new ArrayList<DebugItem>();

        for (DebugItem item : changed.getDebugItems()) {
            Failure.require(old.hasNext(), error, "extra debug item", 3);
            DebugItem before = old.next();
            Failure.require(
                    item.getDebugItemType() == before.getDebugItemType(),
                    error,
                    "debug item order",
                    3);

            if (item instanceof EndLocal local && before instanceof EndLocal previous) {
                result.add(
                        new ImmutableEndLocal(
                                item.getCodeAddress(),
                                local.getRegister(),
                                previous.getName(),
                                previous.getType(),
                                previous.getSignature()));
            } else if (item instanceof RestartLocal local
                    && before instanceof RestartLocal previous) {
                result.add(
                        new ImmutableRestartLocal(
                                item.getCodeAddress(),
                                local.getRegister(),
                                previous.getName(),
                                previous.getType(),
                                previous.getSignature()));
            } else {
                result.add(item);
            }
        }

        Failure.require(!old.hasNext(), error, "missing debug item", 3);

        return result;
    }
}
