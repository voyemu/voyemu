package org.json;

import com.voyemu.prepare.PhonePeerJsonBridge;

import java.util.LinkedHashMap;
import java.util.Map;

/** Requests, acknowledgements and nested observation results use the shared JSON codec. */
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
        values.put(name, value);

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

    public JSONObject put(String name, double value) throws JSONException {
        return put(name, (Object) value);
    }

    public boolean has(String name) {
        return values.containsKey(name);
    }

    public boolean isNull(String name) {
        return values.get(name) == null;
    }

    public JSONArray getJSONArray(String name) {
        return (JSONArray) values.get(name);
    }

    public String getString(String name) {
        return (String) values.get(name);
    }

    static Object raw(Object value) {
        if (value instanceof JSONObject object) {
            Map<String, Object> result = new LinkedHashMap<>();
            object.values.forEach((key, field) -> result.put(key, raw(field)));

            return result;
        }

        if (value instanceof JSONArray array) {
            return array.values.stream().map(JSONObject::raw).toList();
        }

        return value;
    }

    @Override
    public String toString() {
        return PhonePeerJsonBridge.write(raw(this));
    }
}
