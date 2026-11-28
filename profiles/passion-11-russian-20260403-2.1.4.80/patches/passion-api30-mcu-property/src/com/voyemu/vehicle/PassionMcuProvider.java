package com.voyemu.vehicle;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.pm.PackageManager;
import android.database.Cursor;
import android.net.Uri;
import android.os.Binder;
import android.os.Build;
import android.os.Bundle;
import android.os.Process;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.HashMap;
import java.util.Map;

/** Explicit projection submission and read-only publication receipt, not an OEM UI replacement. */
public final class PassionMcuProvider extends ContentProvider {
    @Override
    public boolean onCreate() {
        return true;
    }

    @Override
    public Bundle call(String method, String argument, Bundle extras) {
        int caller = Binder.getCallingUid();

        PassionMcuProtocol.authorize(
                caller,
                getContext().checkCallingPermission("android.permission.DUMP")
                        == PackageManager.PERMISSION_GRANTED,
                Process.myUid(),
                getContext().getPackageName());

        if ("input_wheel".equals(method)
                || "status_wheel".equals(method)
                || "input_wheel_pair".equals(method)
                || "status_wheel_pair".equals(method)) {
            return wheel(method, argument, extras);
        }

        boolean withUsageMode = "submit_vehicle".equals(method) || "status_vehicle".equals(method);
        boolean withTpms =
                withUsageMode || "submit_tpms".equals(method) || "status_tpms".equals(method);
        boolean submit =
                "submit".equals(method)
                        || "submit_tpms".equals(method)
                        || "submit_vehicle".equals(method);

        validateCall(method, argument, extras, submit, withTpms);

        long identity = Binder.clearCallingIdentity();

        try {
            String boot = PassionMcuBridge.boot();
            PassionMcuProperty bridge = PassionMcuBridge.current();

            if (submit) {
                submitProjection(bridge, extras, boot, withTpms, withUsageMode);
            }

            JSONObject receipt = new JSONObject();
            receipt.put("schema", withUsageMode ? 3 : (withTpms ? 2 : 1));
            receipt.put("boot", boot);
            receipt.put("service_uid", Process.myUid());
            receipt.put("service_pid", Process.myPid());

            if (withUsageMode) {
                receipt.put("service_started_ms", Process.getStartElapsedRealtime());
                addWheelState(receipt, bridge);
            }

            receipt.put("full_wire_verified", false);
            receipt.put("visible_effect_verified", false);
            JSONArray fields = new JSONArray().put("soc");

            if (withTpms) {
                fields.put("tpms");
            }

            if (withUsageMode) {
                fields.put("usage_mode");
            }

            receipt.put("supported_fields", fields);
            receipt.put("status", "not-ready");

            if (bridge != null) {
                addReadback(receipt, bridge, withTpms, withUsageMode);
            }

            return encode(receipt);
        } catch (org.json.JSONException error) {
            throw new IllegalStateException("PASSION_MCU: receipt encoding failed", error);
        } finally {
            Binder.restoreCallingIdentity(identity);
        }
    }

    private static void addWheelState(JSONObject receipt, PassionMcuProperty bridge)
            throws org.json.JSONException {
        if (bridge == null) {
            receipt.put("wheel_sequence", 0);
            receipt.put("wheel_idle", true);

            return;
        }

        synchronized (bridge) {
            receipt.put("wheel_sequence", bridge.wheelSequence());
            receipt.put("wheel_idle", bridge.wheelIdle());
        }
    }

    private static Bundle wheel(String method, String argument, Bundle extras) {
        boolean paired = method.endsWith("_pair");
        boolean submit = method.startsWith("input_wheel");

        if (!x86Guest()
                || argument != null
                || (submit
                        ? extras == null || extras.size() != (paired ? 9 : 7)
                        : extras != null && !extras.isEmpty())) {
            throw new IllegalArgumentException("PASSION_MCU: exact wheel operation required");
        }

        long identity = Binder.clearCallingIdentity();

        try {
            PassionMcuProperty bridge = PassionMcuBridge.current();

            if (bridge == null) {
                return encode(new JSONObject());
            }

            if (!submit) {
                return encode(
                        new JSONObject(paired ? bridge.wheelPairStatus() : bridge.wheelStatus()));
            }

            if (paired) {
                return encode(
                        new JSONObject(
                                bridge.submitWheelPair(
                                        extract(extras),
                                        Process.myPid(),
                                        Process.getStartElapsedRealtime())));
            }

            return encode(
                    new JSONObject(
                            bridge.submitWheel(
                                    extract(extras),
                                    Process.myPid(),
                                    Process.getStartElapsedRealtime())));
        } finally {
            Binder.restoreCallingIdentity(identity);
        }
    }

    private static Bundle encode(JSONObject receipt) {
        Bundle result = new Bundle();

        result.putString("json", receipt.toString());

        return result;
    }

    private static boolean x86Guest() {
        return Build.SUPPORTED_64_BIT_ABIS.length != 0
                && "x86_64".equals(Build.SUPPORTED_64_BIT_ABIS[0]);
    }

    private static Map<String, Object> extract(Bundle extras) {
        Map<String, Object> values = new HashMap<>();

        for (String key : extras.keySet()) {
            values.put(key, extras.get(key));
        }

        return values;
    }

    private static void validateCall(
            String method, String argument, Bundle extras, boolean submit, boolean withTpms) {
        if (argument != null
                || (!submit
                        && !"status".equals(method)
                        && !"status_tpms".equals(method)
                        && !"status_vehicle".equals(method))
                || (!submit && extras != null && !extras.isEmpty())
                || (withTpms && !x86Guest())) {
            throw new IllegalArgumentException("PASSION_MCU: closed operation required");
        }
    }

    private static void submitProjection(
            PassionMcuProperty bridge,
            Bundle extras,
            String boot,
            boolean withTpms,
            boolean withUsageMode) {
        if (bridge == null
                || extras == null
                || extras.size() != (withUsageMode ? 12 : (withTpms ? 9 : 5))) {
            throw new IllegalStateException(
                    "PASSION_MCU: original transport not ready or invalid extent");
        }

        Map<String, Object> values = extract(extras);

        if (withUsageMode) {
            PassionMcuProtocol.requireOwner(
                    values.remove("service_pid"),
                    values.remove("service_started_ms"),
                    Process.myPid(),
                    Process.getStartElapsedRealtime());
        }

        PassionMcuProtocol input = PassionMcuProtocol.decode(values, boot);

        if (withTpms != (input.tires != null) || withUsageMode != (input.usageMode != null)) {
            throw new IllegalArgumentException("PASSION_MCU: projection method mismatch");
        }

        if (withTpms) {
            bridge.submit(input);
        } else {
            bridge.submit(input.boot, input.generation, input.soc, input.sourceSha256);
        }
    }

    private static void addReadback(
            JSONObject receipt, PassionMcuProperty bridge, boolean withTpms, boolean withUsageMode)
            throws org.json.JSONException {
        synchronized (bridge) {
            PassionMcuProperty.Snapshot snapshot = bridge.status();

            if (snapshot == null
                    || (withTpms && snapshot.tires == null)
                    || (withUsageMode && snapshot.usageMode == null)) {
                return;
            }

            receipt.put("status", "snapshot_published");
            receipt.put("sequence", snapshot.generation);
            receipt.put("soc", snapshot.soc);
            receipt.put("source_sha256", snapshot.sourceSha256);
            receipt.put("callback_returned", snapshot.callbackReturned);
            receipt.put("property", PassionMcuProperty.SOC);
            receipt.put("area", 0);
            receipt.put("type", "Float");
            receipt.put(
                    "snapshot_readback", bridge.getProperty(PassionMcuProperty.SOC, 0).getValue());

            if (withTpms) {
                String status = bridge.tpmsStatus();
                receipt.put("tpms_status", status);
                receipt.put(
                        "tpms_readback",
                        "available".equals(status)
                                ? new JSONObject(
                                        (String)
                                                bridge.getProperty(PassionMcuProperty.TPMS, 0)
                                                        .getValue())
                                : JSONObject.NULL);
            }

            if (withUsageMode) {
                String status = bridge.usageModeStatus();
                receipt.put("usage_mode_status", status);
                receipt.put(
                        "usage_mode_readback",
                        "available".equals(status)
                                ? bridge.getProperty(PassionMcuProperty.USAGE_MODE, 0).getValue()
                                : JSONObject.NULL);
                String callback = bridge.usageModeCallbackStatus();
                receipt.put("usage_mode_callback_status", callback);
                receipt.put("usage_mode_callback_returned", "returned".equals(callback));
            }
        }
    }

    @Override
    public Cursor query(
            Uri uri, String[] projection, String selection, String[] args, String order) {
        throw new UnsupportedOperationException();
    }

    @Override
    public String getType(Uri uri) {
        throw new UnsupportedOperationException();
    }

    @Override
    public Uri insert(Uri uri, ContentValues values) {
        throw new UnsupportedOperationException();
    }

    @Override
    public int delete(Uri uri, String selection, String[] args) {
        throw new UnsupportedOperationException();
    }

    @Override
    public int update(Uri uri, ContentValues values, String selection, String[] args) {
        throw new UnsupportedOperationException();
    }
}
