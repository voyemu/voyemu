package com.voyemu.input;

import android.media.AudioManager;
import android.os.Bundle;

import org.json.JSONObject;

import java.lang.reflect.Field;
import java.util.Arrays;

/** Executes the production provider call dispatcher with Android boundary doubles. */
public final class FreeKeyInputProviderTest {
    private static final String ID = "free_input_test", TOKEN = "0123456789abcdef0123456789abcdef";
    private static final String BOOT = "01234567-89ab-cdef-0123-456789abcdef";
    private static final String NONCE = "abcdef0123456789abcdef0123456789";

    private static void check(boolean value, String reason) {
        if (!value) {
            throw new AssertionError(reason);
        }
    }

    private static void field(Object target, String name, Object value) throws Exception {
        Field f = target.getClass().getDeclaredField(name);

        f.setAccessible(true);
        f.set(target, value);
    }

    private static Bundle request() {
        Bundle b = new Bundle();

        b.putInt("schema", 1);
        b.putString("session", ID);
        b.putString("token", TOKEN);
        b.putString("save_nonce", NONCE);

        return b;
    }

    private static JSONObject success(Bundle result) {
        check(result.getString("error") == null, "unexpected error: " + result);

        return new JSONObject(result.getString("json"));
    }

    private static void denied(Bundle result) {
        check(result.getString("error") != null, "request accepted: " + result);
    }

    private static FreeKeyInputProvider provider() throws Exception {
        FreeKeyInputProvider p = new FreeKeyInputProvider();

        field(p, "storage", p.getContext().preferences);
        field(p, "connection", new FreeKeyConnection(p.getContext()));
        field(p, "boot", BOOT);

        return p;
    }

    private static void input(FreeKeyInputProvider p, long sequence, String phase) {
        Bundle b = request();

        b.putLong("sequence", sequence);
        b.putString("button", "volume_up");
        b.putString("phase", phase);
        b.putString("owner", "test");
        success(p.call("input", null, b));
    }

    public static void main(String[] args) throws Exception {
        FreeKeyInputProvider p = provider();
        AudioManager a = p.getContext().audio;

        Arrays.fill(a.volume, 7);
        success(p.call("bootstrap", null, request()));
        check(a.writes == 0 && a.volume[3] == 7, "bootstrap keeps the stream volumes");
        Bundle bad = request();
        bad.putString("token", "00000000000000000000000000000000");
        denied(p.call("presave", null, bad));

        for (String nonce :
                new String[] {"", "ABCDEF0123456789ABCDEF0123456789", "abc", NONCE + "0"}) {
            bad = request();
            bad.putString("save_nonce", nonce);
            denied(p.call("presave", null, bad));
        }

        bad = request();
        bad.remove("save_nonce");
        denied(p.call("presave", null, bad));
        input(p, 1, "down");
        denied(p.call("presave", null, request()));
        input(p, 2, "up");
        JSONObject receipt = success(p.call("presave", null, request()));
        check(
                receipt.getString("status").equals("presave-ready")
                        && receipt.getString("save_nonce").equals(NONCE)
                        && receipt.getString("session_id").equals(ID)
                        && receipt.getString("boot_id").equals(BOOT)
                        && Long.valueOf(2).equals(receipt.get("sequence"))
                        && Long.valueOf(1).equals(receipt.get("schema"))
                        && receipt.get("token") == null,
                "operation-bound direct receipt");
        check(a.writes == 0 && a.volume[3] == 7, "presave keeps the stream volumes");
        check(!p.getContext().preferences.contains("presave"), "no durable presave receipt");
        denied(p.call("status", "presave", request()));
        bad = request();
        bad.putString("save_nonce", "00000000000000000000000000000000");
        receipt = success(p.call("presave", null, bad));
        check(
                receipt.getString("save_nonce").equals(bad.getString("save_nonce")),
                "fresh nonce returned");
        field(p, "boot", "fedcba98-7654-3210-fedc-ba9876543210");
        success(p.call("bootstrap", null, request()));
        check(a.writes == 0, "new boot keeps the stream volumes");
        FreeKeyInputProvider pending = provider();
        success(pending.call("bootstrap", null, request()));
        FreeKeyConnection.failSubmit = true;
        Bundle down = request();
        down.putLong("sequence", 1);
        down.putString("button", "photo");
        down.putString("phase", "down");
        down.putString("owner", "test");
        denied(pending.call("input", null, down));
        FreeKeyConnection.failSubmit = false;
        denied(pending.call("presave", null, request()));
        FreeKeyInputProvider failed = provider();
        FreeKeyConnection.failEnsure = true;
        denied(failed.call("bootstrap", null, request()));
        FreeKeyConnection.failEnsure = false;
        check(
                !failed.getContext().preferences.contains("session"),
                "failed connection must not persist session");
        FreeKeyInputProvider deniedCaller = provider();
        android.os.Binder.uid = 1000;

        try {
            deniedCaller.call("bootstrap", null, request());
            throw new AssertionError("caller accepted");
        } catch (SecurityException expected) {
        } finally {
            android.os.Binder.uid = 2000;
        }

        check(
                !deniedCaller.getContext().preferences.contains("session"),
                "caller authorization before storage");
        System.out.println(
                "FreeKeyInputProviderTest PASS: actual provider"
                        + " bootstrap/auth/presave/direct receipt/lifecycle; no volume writes");
    }
}
