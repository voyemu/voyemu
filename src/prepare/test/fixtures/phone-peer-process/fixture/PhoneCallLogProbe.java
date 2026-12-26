package fixture;

import android.content.Context;
import android.os.Handler;

import com.qinggan.bluetooth.bean.BTCallLogItem;
import com.qinggan.bluetooth.internal.ivt8.Ivt8BTAdapter;
import com.qinggan.bluetooth.profile.IPbapCallback;

import java.lang.reflect.Proxy;
import java.util.List;
import java.util.concurrent.CopyOnWriteArrayList;

/** 6.11 copy of the call log control, mirror and donor BTCallLogItem delivery contract. */
public final class PhoneCallLogProbe {
    private static void check(boolean value, String message) {
        if (!value) {
            throw new AssertionError(message);
        }
    }

    private static void rejected(Ivt8BTAdapter adapter, String payload) throws Exception {
        try {
            adapter.control("call_log", payload);
            throw new AssertionError("invalid call log accepted");
        } catch (IllegalArgumentException | IllegalStateException expected) {
            // The payload or peer state is rejected without any durable change.
        }
    }

    public static void run() throws Exception {
        android.os.PeerTestRuntime.enter("phone");
        Handler.immediate = true;
        Ivt8BTAdapter adapter = Ivt8BTAdapter.getInstance(new Context(), null);
        android.os.PeerTestRuntime.install(adapter);
        adapter.control(
                "configure",
                "{\"peer_name\":\"Test Phone\",\"contacts\":[{\"name\":\"First"
                        + " Contact\",\"number\":\"+10001\"},{\"name\":\"Second"
                        + " Contact\",\"number\":\"10002\"}]}");

        List<Object> items = new CopyOnWriteArrayList<>();
        int[] counts = {0};
        int[] finished = {0};
        IPbapCallback callback =
                (IPbapCallback)
                        Proxy.newProxyInstance(
                                PhoneCallLogProbe.class.getClassLoader(),
                                new Class[] {IPbapCallback.class},
                                (object, method, values) -> {
                                    if (method.getDeclaringClass() == Object.class) {
                                        if (method.getName().equals("equals")) {
                                            return object == values[0];
                                        }

                                        if (method.getName().equals("hashCode")) {
                                            return System.identityHashCode(object);
                                        }

                                        return "pbap";
                                    }

                                    switch (method.getName()) {
                                        case "onCallLogItemCountUpdated":
                                            counts[0] = (Integer) values[1];
                                            break;
                                        case "onCallLogItemFetched":
                                            items.add(values[0]);
                                            break;
                                        case "onSyncStateChanged":
                                            if ((Integer) values[1] == 97) {
                                                finished[0]++;
                                            }

                                            break;
                                        default:
                                    }

                                    return null;
                                });
        adapter.getPbap(callback);

        rejected(adapter, "{}");
        rejected(adapter, "{\"entries\":\"bad\"}");
        rejected(adapter, "{\"entries\":[{\"number\":\"+10001\",\"direction\":\"outgoing\"}]}");
        rejected(
                adapter,
                "{\"entries\":[{\"number\":\"12\",\"direction\":\"missed\","
                        + "\"date_epoch_ms\":0}]}");
        rejected(
                adapter,
                "{\"entries\":[{\"number\":\"+10001\",\"direction\":\"vcard\","
                        + "\"date_epoch_ms\":0}]}");
        rejected(
                adapter,
                "{\"entries\":[{\"number\":\"+10001\",\"direction\":\"missed\","
                        + "\"date_epoch_ms\":-1}]}");
        rejected(
                adapter,
                "{\"entries\":[{\"number\":\"+10001\",\"direction\":\"missed\","
                        + "\"date_epoch_ms\":4102444800001}]}");

        StringBuilder seventeen = new StringBuilder("{\"entries\":[");

        for (int i = 0; i < 17; i++) {
            seventeen.append(
                    "{\"number\":\"+10001\",\"direction\":\"missed\"," + "\"date_epoch_ms\":0},");
        }

        seventeen.setLength(seventeen.length() - 1);
        seventeen.append("]}");
        rejected(adapter, seventeen.toString());

        String snapshot =
                adapter.control(
                        "call_log",
                        "{\"entries\":["
                            + "{\"number\":\"+10001\",\"direction\":\"outgoing\",\"date_epoch_ms\":1000},"
                            + "{\"number\":\"10002\",\"direction\":\"missed\","
                            + "\"date_epoch_ms\":4102444800000}]}");

        check(snapshot.contains("\"call_log\":[{\"number\":\"+10001\""), "call log snapshot");
        check(snapshot.contains("\"direction\":\"outgoing\""), "outgoing direction");
        check(snapshot.contains("\"date_epoch_ms\":4102444800000"), "date range");
        check(
                snapshot.contains(
                        "\"capabilities\":{\"contact_structured\":true,"
                                + "\"contact_vcard\":false,\"call_log_entries\":true}"),
                "capability announcement");

        check(
                adapter.control("call_log", "{\"entries\":[]}").contains("\"call_log\":[]"),
                "clear call log");
        adapter.control(
                "call_log",
                "{\"entries\":["
                    + "{\"number\":\"+10001\",\"direction\":\"incoming\",\"date_epoch_ms\":1000}]}");
        adapter.control("connect", "{}");
        check(adapter.getPbap(callback).startCallLogSync(), "call log sync unstarted");

        long end = System.nanoTime() + 8_000_000_000L;

        while (finished[0] < 1 && System.nanoTime() < end) {
            Thread.sleep(20);
        }

        check(finished[0] == 1 && counts[0] == 1 && items.size() == 1, "call log delivery");

        BTCallLogItem item = (BTCallLogItem) items.get(0);

        check(
                item.name.equals("+10001")
                        && item.number.equals("+10001")
                        && item.type == 81
                        && item.time != null
                        && item.time.matches("[0-9]{2}\u6708[0-9]{2}\u65e5 [0-9]{2}:[0-9]{2}"),
                "donor call log item ABI");

        // Mirrored snapshots carry the same closed call log envelope as the host command.
        java.lang.reflect.Method remoteCallLog =
                Ivt8BTAdapter.class.getDeclaredMethod("remoteCallLog", org.json.JSONArray.class);

        remoteCallLog.setAccessible(true);
        org.json.JSONArray valid = new org.json.JSONObject(snapshot).getJSONArray("call_log");
        List<?> mirrored = (List<?>) remoteCallLog.invoke(null, valid);

        check(mirrored.size() == 2, "mirror call log size");

        org.json.JSONArray oversize = new org.json.JSONArray();

        for (int i = 0; i < 17; i++) {
            oversize.put(valid.getJSONObject(0));
        }

        try {
            remoteCallLog.invoke(null, oversize);
            throw new AssertionError("oversized mirror call log accepted");
        } catch (java.lang.reflect.InvocationTargetException expected) {
            check(
                    expected.getCause() instanceof IllegalArgumentException,
                    "closed mirror rejection");
        }
    }
}
