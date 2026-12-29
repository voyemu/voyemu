package org.json;

import com.voyemu.prepare.PhonePeerJsonBridge;

import java.util.LinkedHashMap;
import java.util.Map;

/** The observer shutdown tests use flat requests and the ACK, encoded by the shared JSON double. */
public final class JSONObject {
    public static final Object NULL = null;
    private final Map<String, Object> values = new LinkedHashMap<>();

    public JSONObject() {}

    public JSONObject(Map<String, ?> values) {
        this.values.putAll(values);
    }

    @SuppressWarnings("unchecked")
    public JSONObject(String text) {
        this((Map<String, Object>) PhonePeerJsonBridge.parse(text));
    }

    public JSONObject put(String name, Object value) throws JSONException {
        values.put(name, value instanceof JSONObject ? ((JSONObject) value).values : value);

        return this;
    }

    public JSONObject put(String name, boolean value) throws JSONException {
        return put(name, (Object) value);
    }

    public JSONObject put(String name, int value) throws JSONException {
        return put(name, (Object) value);
    }

    public String optString(String name) {
        Object value = values.get(name);

        return value instanceof String ? (String) value : "";
    }

    public int optInt(String name) {
        Object value = values.get(name);

        return value instanceof Number ? ((Number) value).intValue() : 0;
    }

    public boolean optBoolean(String name) {
        return Boolean.TRUE.equals(values.get(name));
    }

    @Override
    public String toString() {
        return PhonePeerJsonBridge.write(values);
    }
}
