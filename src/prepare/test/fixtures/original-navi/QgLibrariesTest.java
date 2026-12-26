package com.voyemu.compat;

import com.android.server.pm.parsing.library.QgLibraries;
import com.android.server.pm.parsing.pkg.ParsedPackage;

import java.util.ArrayList;
import java.util.List;
import java.util.function.Consumer;

public class QgLibrariesTest {
    static void ok(boolean x) {
        if (!x) {
            throw new AssertionError();
        }
    }

    static class P implements ParsedPackage {
        String name;
        List<String> req = new ArrayList<>(), opt = new ArrayList<>();
        int calls, fail = -1;

        P(String n) {
            name = n;
        }

        public String getPackageName() {
            return name;
        }

        public List<String> getUsesLibraries() {
            return req;
        }

        public List<String> getUsesOptionalLibraries() {
            return opt;
        }

        public ParsedPackage addUsesLibrary(int i, String s) {
            if (calls++ == fail) {
                throw new IllegalStateException("failure");
            }

            req.add(i, s);

            return this;
        }

        public ParsedPackage removeUsesOptionalLibrary(String s) {
            if (calls++ == fail) {
                throw new IllegalStateException("failure");
            }

            opt.remove(s);

            return this;
        }
    }

    static void verify(Consumer<ParsedPackage> apply, List<String> required) {
        apply.accept(null);
        P other = new P("other");
        other.req.add("existing");
        apply.accept(other);
        ok(other.req.equals(List.of("existing")) && other.calls == 0);

        for (var optional : List.of(List.of("optional"), List.of("optional", "QGAPI", "QGAPI"))) {
            P p = new P("com.baidu.naviauto");
            p.req.add("existing");
            p.opt.addAll(optional);
            var expected = new ArrayList<>(required);
            expected.removeAll(optional);
            expected.add("existing");

            for (int pass = 0; pass < 2; pass++) {
                apply.accept(p);
                ok(
                        p.req.equals(expected)
                                && p.opt.equals(optional)
                                && p.calls == expected.size() - 1);
            }
        }

        P fail = new P("com.baidu.naviauto");
        fail.fail = 1;

        try {
            apply.accept(fail);
            throw new AssertionError("exception swallowed");
        } catch (IllegalStateException expected) {
            ok(fail.req.equals(List.of(required.getLast())) && fail.calls == 2);
        }
    }

    public static void main(String[] x) {
        verify(QgLibraries::apply, List.of("QGAPI", "QGMOD", "QGVehicle"));
        verify(QgLibraries::applyEmbedded, List.of("QGAPI", "QGMOD"));
        System.out.println(
                "PASS external and embedded libraries, order, scope, optional, idempotence,"
                        + " failure");
    }
}
