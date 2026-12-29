package org.json;

import java.util.ArrayList;
import java.util.List;

/** Keep object identity when the observer completes an earlier window or surface. */
public final class JSONArray {
    final List<Object> values = new ArrayList<>();

    public JSONArray() {}

    public JSONArray(java.util.Collection<?> source) {
        values.addAll(source);
    }

    public JSONArray(Object array) {
        for (int value : (int[]) array) {
            put(value);
        }
    }

    public JSONArray put(Object value) {
        values.add(value);

        return this;
    }

    public int length() {
        return values.size();
    }

    public JSONObject getJSONObject(int index) {
        return (JSONObject) values.get(index);
    }

    @Override
    public String toString() {
        return com.voyemu.prepare.PhonePeerJsonBridge.write(JSONObject.raw(this));
    }
}
