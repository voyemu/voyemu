package com.voyemu.api;

import android.os.SystemClock;
import android.view.Display;

import org.json.JSONArray;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.FutureTask;
import java.util.concurrent.TimeUnit;

/** Exercise the real attached-surface read and pass its wire output to the host input test. */
public final class RootFilterTest {
    private static final String STATE =
            """
                mDisplayId=0
                mViewVisibility=0x0 mObscured=false
                mHasSurface=true
                mDrawState=HAS_DRAWN
                isVisible=true
                Surface: shown=true layer=0 alpha=1.0
            """;
    private static final String TARGET =
            " Window{ab u0 target}:\n"
                    + STATE
                    + "    ty=BASE_APPLICATION mOwnerUid=10001 package=example\n"
                    + "    fl=LAYOUT_IN_SCREEN}\n    mFrame=[0,0][20,720]\n";
    private static final String OVERLAY =
            " Window{cd u0 overlay}:\n"
                    + STATE
                    + "    ty=APPLICATION_OVERLAY\n"
                    + "    fl=NOT_FOCUSABLE}\n"
                    + "    mFrame=[25,30][35,50]\n";
    private static final String ROOT =
            "View@1 voyemu:bridge_version=1,1 voyemu:sensitive=5,false voyemu:editable=5,false"
                + " voyemu:password=5,false voyemu:input_type=7,unknown voyemu:text_status=4,none"
                + " voyemu:resource_name=15,example:id/city mID=7,id/city layout:mLeft=1,0"
                + " layout:mTop=1,0 layout:mRight=2,10 layout:mBottom=2,40"
                + " layout:getLocationOnScreen_x()=2,10 layout:getLocationOnScreen_y()=2,20"
                + " drawing:getScaleX()=1,1 drawing:getScaleY()=1,1 drawing:getRotation()=1,0"
                + " drawing:getRotationX()=1,0 drawing:getRotationY()=1,0 getVisibility()=1,0"
                + " voyemu:shown=4,true drawing:getAlpha()=1,1 isEnabled()=4,true"
                + " isClickable()=4,true \n";
    private static final String ZERO = ROOT.replace("getAlpha()=1,1", "getAlpha()=1,0");
    private static final String END = "DONE.\n";

    private static Map<String, ViewServer.Window> inventory(String overlay, boolean above) {
        var windows = ViewServer.parseList("ab target\r\ncd overlay\r\nDONE.\r\n");

        ViewServer.assignDisplays(
                windows,
                "  Window #1"
                        + (above ? overlay : TARGET)
                        + "  Window #2"
                        + (above ? TARGET : overlay));

        return windows;
    }

    private static Field field(Class<?> type, String name) throws ReflectiveOperationException {
        Field field = type.getDeclaredField(name);

        field.setAccessible(true);

        return field;
    }

    private static Method method(String name, Class<?>... types)
            throws ReflectiveOperationException {
        Method method = ObserverMain.class.getDeclaredMethod(name, types);

        method.setAccessible(true);

        return method;
    }

    private static JSONObject read(
            ObserverSource source, String overlay, boolean above, boolean endsAbove, String dump)
            throws Exception {
        var before = inventory(overlay, above);
        Set<Integer> displays = Set.of(0);
        String identity = WindowMetadata.identities(before, displays);
        var type = Class.forName("com.voyemu.api.ObserverMain$AttachedScope");
        var constructor =
                type.getDeclaredConstructor(
                        JSONObject.class,
                        Map.class,
                        List.class,
                        String.class,
                        DisplayFence.Sample.class,
                        boolean.class);

        constructor.setAccessible(true);
        var scope =
                constructor.newInstance(
                        null, before, List.of(), "boot", new DisplayFence.Sample(), false);
        field(ObserverMain.class, "source").set(null, source);
        Object server = field(ObserverMain.class, "VIEW_SERVER").get(null);
        @SuppressWarnings("unchecked")
        ThreadLocal<Long> deadline =
                (ThreadLocal<Long>) field(ObserverMain.class, "DEADLINES").get(null);
        deadline.set(SystemClock.uptimeMillis() + 15000);
        JSONObject surface;

        try (ServerSocket listener =
                new ServerSocket(0, 1, InetAddress.getByAddress(new byte[] {127, 0, 0, 1}))) {
            listener.setSoTimeout(5000);
            field(ViewServer.class, "port").setInt(server, listener.getLocalPort());
            FutureTask<Void> replies =
                    new FutureTask<>(() -> {
                        for (var window : before.values()) {
                            if (!Integer.valueOf(0).equals(window.display)
                                    || !source.window(window, 1920, 720)) {
                                continue;
                            }

                            try (Socket client = listener.accept()) {
                                client.setSoTimeout(5000);
                                String command =
                                        new BufferedReader(
                                                        new InputStreamReader(
                                                                client.getInputStream(),
                                                                StandardCharsets.US_ASCII))
                                                .readLine();

                                if (!("DUMP " + window.hash).equals(command)) {
                                    throw new AssertionError(command);
                                }

                                String reply = window.hash.equals("ab") ? ROOT + END : dump;
                                client.getOutputStream()
                                        .write(reply.getBytes(StandardCharsets.UTF_8));
                            }
                        }

                        return null;
                    });
            Thread.startVirtualThread(replies);
            // The Android SDK has no public constructor; only the host display double does.
            Display display =
                    Display.class.getConstructor(int.class, String.class).newInstance(0, "primary");
            surface =
                    (JSONObject)
                            method("attachedSurface", type, int.class, Display.class)
                                    .invoke(null, scope, 0, display);
            replies.get(10, TimeUnit.SECONDS);
        } finally {
            deadline.remove();
        }

        var after = inventory(overlay, endsAbove);

        if (!source.unchanged(
                identity, before, after, displays, Map.of(0, new int[] {1920, 720}))) {
            throw new AssertionError("unexpected inventory change");
        }

        method("finishWindows", JSONArray.class, Map.class, Map.class, List.class)
                .invoke(null, new JSONArray().put(surface), before, after, List.of());

        return surface;
    }

    private static void filtered(JSONObject surface, String region) throws Exception {
        if (surface.getJSONArray("windows").length() != 1
                || surface.getJSONArray("nodes").length() != 1
                || !surface.optBoolean("enumeration_complete")
                || surface.getJSONArray("window_read_failures").length() != 0
                || !region.equals(surface.getJSONArray("input_blockers").toString())) {
            throw new AssertionError("root filter lost a touch frame or exposed an invisible view");
        }
    }

    private static void filters() throws Exception {
        ObserverSource framework = ObserverSource.FRAMEWORK;

        for (String root :
                List.of(
                        ZERO,
                        ROOT.replace("getAlpha()=1,1", "getAlpha()=1,x"),
                        ROOT.replace("getVisibility()=1,0", "getVisibility()=1,4"),
                        ROOT.replace("layout:mTop=1,0 ", ""),
                        ROOT.replace("mRight=2,10", "mRight=1,0"))) {
            for (ObserverSource source : List.of(framework, ObserverSource.STOCK)) {
                JSONObject surface = read(source, OVERLAY, false, true, root + " Child@2 \n" + END);
                filtered(surface, "[[2,25,30,35,50]]");

                if (surface.optBoolean("complete") != (source == framework)) {
                    throw new AssertionError("root changed metadata coverage");
                }
            }
        }

        String absent = ROOT.replace("shown=4,true", "shown=5,false");
        filtered(read(framework, OVERLAY, false, true, absent + END), "[[2,25,30,35,50]]");
        JSONObject child =
                read(
                        framework,
                        OVERLAY,
                        true,
                        true,
                        ROOT + " " + ZERO.replace("View@1", "View@2") + END);

        if (!child.optBoolean("complete")
                || child.getJSONArray("nodes").length() != 2
                || child.getJSONArray("windows").length() != 2
                || child.getJSONArray("input_blockers").length() != 0) {
            throw new AssertionError("a filtered child hid or duplicated its window");
        }
    }

    private static void coverage() throws Exception {
        ObserverSource framework = ObserverSource.FRAMEWORK;
        String full = OVERLAY.replace("[25,30][35,50]", "[-1,0][2000,720]");
        JSONObject cover = read(framework, full, true, true, ZERO + END);

        filtered(cover, "[[1,0,0,1920,720]]");
        JSONObject target = cover.getJSONArray("nodes").getJSONObject(0);

        if (cover.getJSONArray("windows").getJSONObject(0).has("covered_by")
                || !"unknown".equals(target.getString("occlusion"))
                || target.optBoolean("actionable_candidate")) {
            throw new AssertionError("hidden input cover leaked into visible occlusion");
        }

        JSONObject visible = read(framework, full, true, true, ROOT + END);

        if (!"cd".equals(visible.getJSONArray("windows").getJSONObject(0).getString("covered_by"))
                || !"covered_by_window"
                        .equals(
                                visible.getJSONArray("nodes")
                                        .getJSONObject(0)
                                        .getString("occlusion"))) {
            throw new AssertionError("visible cover lost");
        }

        JSONObject transformed =
                read(framework, OVERLAY + "    mHScale=1.5\n", false, true, ZERO + END);

        if (transformed.optBoolean("complete")
                || !transformed.has("input_blockers")
                || !transformed.isNull("input_blockers")) {
            throw new AssertionError("uncertain geometry treated as clear");
        }

        for (String dump : List.of(END, "not a dump\n" + END)) {
            JSONObject failed = read(framework, OVERLAY, true, true, dump);

            if (failed.optBoolean("complete")
                    || failed.optBoolean("enumeration_complete")
                    || failed.getJSONArray("window_read_failures").length() != 1
                    || failed.has("partial_reason")) {
                throw new AssertionError("failed DUMP treated as a filtered root");
            }
        }
    }

    public static void main(String[] args) throws Exception {
        System.setProperty("voyemu.test.sdk", "30");
        filters();
        coverage();
        ObserverSource framework = ObserverSource.FRAMEWORK;
        String overlap = OVERLAY.replace("[25,30]", "[12,30]");
        String tooLong = ZERO + " Child@2 text:mText=3145728," + "x".repeat(ViewServer.DUMP_LIMIT);
        JSONObject cut = read(framework, OVERLAY, false, false, tooLong);
        filtered(cut, "[[2,25,30,35,50]]");

        if (cut.optBoolean("complete") || !"dump_limit".equals(cut.optString("partial_reason"))) {
            throw new AssertionError("a filtered DUMP prefix hid the cut");
        }

        String untouchable = OVERLAY.replace("NOT_FOCUSABLE", "NOT_TOUCHABLE");
        String hidden = OVERLAY.replace("shown=true", "shown=false");
        String other = OVERLAY.replace("mDisplayId=0", "mDisplayId=1");
        JSONObject cases =
                new JSONObject()
                        .put("rises", read(framework, OVERLAY, false, true, ZERO + END))
                        .put("falls", read(framework, OVERLAY, true, false, ZERO + END))
                        .put("above", read(framework, overlap, true, true, ZERO + END))
                        .put("below", read(framework, overlap, false, false, ZERO + END))
                        .put("untouchable", read(framework, untouchable, false, true, ZERO + END))
                        .put("hidden", read(framework, hidden, true, true, ZERO + END))
                        .put("other", read(framework, other, true, true, ZERO + END))
                        .put("cut", cut);
        Files.writeString(Path.of(args[1]), cases.toString());
    }
}
