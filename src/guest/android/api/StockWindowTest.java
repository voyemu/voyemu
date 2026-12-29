package com.voyemu.api;

import com.voyemu.api.ViewServer.Window;

import java.util.Collections;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;

public final class StockWindowTest {
    private static final Set<Integer> PRIMARY = Collections.singleton(0);
    private static final Map<Integer, int[]> SIZES = Collections.singletonMap(0, new int[] {10, 8});
    private static final ObserverSource STOCK =
            ObserverSource.forPlatform(ObserverPlatform.QINGGAN11);
    private static final ObserverSource BRIDGE =
            ObserverSource.forPlatform(ObserverPlatform.PASSION);

    private static void sources() {
        require(ObserverSource.forPlatform("") == BRIDGE, "legacy source changed");
        require(BRIDGE.visible(null), "bridge clip policy changed");
        require(!STOCK.visible(null), "unknown clip treated as visible");
        require(!STOCK.visible(new int[] {2, 2, 2, 4}), "empty clip treated as visible");
        require(STOCK.visible(new int[] {2, 2, 3, 4}), "visible clip lost");
    }

    private static void require(boolean condition, String message) {
        if (!condition) {
            throw new AssertionError(message);
        }
    }

    private static Map<String, Window> inventory(boolean obscured) {
        Map<String, Window> windows = new LinkedHashMap<>();

        windows.put("ab", new Window("ab", "private title"));
        WindowMetadata.assignDisplays(
                windows,
                "  Window #1 Window{ab u0 app}:\n"
                        + "    mDisplayId=0\n"
                        + "    mViewVisibility=0x0 mHaveFrame=true mObscured="
                        + obscured
                        + "\n"
                        + "    mHasSurface=true isReadyForDisplay()=true\n"
                        + "    mFrame=[0,0][10,8]\n"
                        + "      mDrawState=HAS_DRAWN mLastHidden=false\n"
                        + "    isVisible=true\n");

        return windows;
    }

    private static void windows() {
        Window covered = inventory(true).get("ab");

        require(BRIDGE.window(covered, 10, 8), "existing source stays unchanged");
        require(!STOCK.window(covered, 10, 8), "WMS obscured window leaked");
        Window app = inventory(false).get("ab");
        Window overlay = new Window("cd", "translucent");
        overlay.visible = overlay.touchable = true;
        overlay.display = overlay.order = 0;
        overlay.frame = app.frame;
        require(
                WindowStack.cover(app, Collections.singleton(overlay), 10, 8) == overlay,
                "fixture must block touch");
        require(STOCK.window(app, 10, 8), "touch cover does not prove opacity");
        app.obscured = null;
        require(STOCK.window(app, 10, 8), "missing flag is not proof of cover");
        app.drawn = false;
        require(!STOCK.window(app, 10, 8), "undrawn window leaked");
        app.drawn = true;
        app.viewVisible = false;
        require(!STOCK.window(app, 10, 8), "hidden root leaked");
    }

    private static void dump() {
        String root =
                "Root@1 getVisibility()=7,VISIBLE drawing:getAlpha()=3,1.0 "
                        + "layout:mLeft=1,0 layout:mTop=1,0 layout:mRight=2,10 layout:mBottom=1,8 "
                        + "mID=7,id/root voyemu:bridge_version=1,1 voyemu:shown=5,false "
                        + "voyemu:resource_name=11,pkg:id/root\n";
        String dump = root + " Child@2 getVisibility()=4,GONE\nDONE.\n";

        for (boolean truncated : new boolean[] {false, true}) {
            List<ViewDump.Node> parsed =
                    STOCK.parse(truncated ? root + " Child@2 a=9,x" : dump, truncated);
            ViewDump.Node node = parsed.get(0);
            require(
                    !BridgeMetadata.present(node)
                            && !BridgeMetadata.textAllowed(node)
                            && !node.properties.containsKey("voyemu:resource_name"),
                    "bridge data trusted");
            require("id/root".equals(ViewProperties.resource(node)), "stock resource lost");
            Visibility.Tree tree =
                    Visibility.nodes(
                            parsed, Collections.emptyMap(), new int[] {0, 0, 10, 8}, 10, 8);
            require(tree.nodes.size() == 1 && tree.nodes.get(0) == node, "wrong stock nodes");
        }

        require(BridgeMetadata.present(BRIDGE.parse(dump, false).get(0)), "bridge path changed");

        try {
            STOCK.parse(root, false);
            throw new AssertionError("incomplete dump treated as a prefix");
        } catch (ViewDump.Incomplete expected) {
            require("dump_incomplete".equals(expected.getMessage()), "wrong failure");
        }
    }

    private static void writer() {
        String record =
                "Text@1 voyemu:bridge_version=1,1 voyemu:sensitive=5,false "
                        + "voyemu:editable=5,false voyemu:password=5,false voyemu:input_type=1,0 "
                        + "voyemu:text_status=9,available voyemu:resource_name=11,pkg:id/root "
                        + "mID=7,id/root layout:mLeft=1,0 layout:mTop=1,0 layout:mRight=2,10 "
                        + "layout:mBottom=1,8 drawing:getAlpha()=3,1.0 getVisibility()=1,0 "
                        + "text:mText=4,safe \n";
        ObserverSource framework = ObserverSource.FRAMEWORK;

        require(!framework.visible(null), "framework changed clip policy");
        require(!framework.window(inventory(true).get("ab"), 10, 8), "obscured framework window");

        for (boolean cut : new boolean[] {false, true}) {
            String dump = record + (cut ? " Child@2 a=9,x" : "DONE.\n");
            ViewDump.Node node = framework.parse(dump, cut).get(0);
            require(BridgeMetadata.privacyKnown(node), "missing framework verdict");
            require("safe".equals(BridgeMetadata.text(node)), "safe text lost");
            require("pkg:id/root".equals(BridgeMetadata.resourceId(node)), "full ID lost");
            List<ViewDump.Node> stock = ObserverSource.STOCK.parse(dump, cut);
            require(!BridgeMetadata.present(stock.get(0)), "dump selected the framework");
            require(
                    Visibility.nodes(stock, Collections.emptyMap(), new int[] {0, 0, 10, 8}, 10, 8)
                                    .nodes
                                    .size()
                            == 1,
                    "numeric visibility became an empty tree");

            for (String invalid :
                    new String[] {
                        dump.replace("Text@1 ", "Text@1 extra=1,x "),
                        dump.replace("id/root layout", "id/fake layout"),
                        dump.replace("password=5,false", "password=4,true"),
                        dump.replace("input_type=1,0", "input_type=3,129"),
                        dump.replace("voyemu:sensitive=5,false ", "")
                    }) {
                ViewDump.Node rejected = framework.parse(invalid, cut).get(0);
                require(!BridgeMetadata.present(rejected), "invalid verdict accepted");
                require(BridgeMetadata.text(rejected).isEmpty(), "untrusted text leaked");
                require(BridgeMetadata.resourceId(rejected) == null, "untrusted ID accepted");
            }
        }
    }

    // The rejected diagnostic keeps ASCII text, so the capture byte stream stays identical in any
    // platform charset; JDK 8 has no charset-explicit PrintStream constructor without a deprecated
    // charset-name argument, so the paired reader below fixes the decoding explicitly.
    private static String utf8Text(java.io.ByteArrayOutputStream out) {
        return new String(out.toByteArray(), java.nio.charset.StandardCharsets.UTF_8);
    }

    private static void rejectedRead() {
        Map<String, Window> before = inventory(false), after = inventory(false);
        String identity = WindowMetadata.identities(before, PRIMARY);
        java.io.PrintStream original = System.err;
        java.io.ByteArrayOutputStream log = new java.io.ByteArrayOutputStream();

        try (java.io.PrintStream capture = new java.io.PrintStream(log)) {
            System.setErr(capture);
            require(
                    STOCK.unchanged(identity, before, after, PRIMARY, SIZES),
                    "stable read rejected");
            after.get("ab").frame[2]--;
            require(
                    !BRIDGE.unchanged(identity, before, after, PRIMARY, SIZES),
                    "bridge fence lost");
            require(!STOCK.unchanged(identity, before, after, PRIMARY, SIZES), "stock fence lost");
        } finally {
            System.setErr(original);
        }

        require(
                "VOYEMU_UI_REJECTION window_geometry_changed".equals(utf8Text(log).trim()),
                "missing, duplicate or unsafe rejection detail");
    }

    private static void transition(
            Map<String, Window> before, Map<String, Window> after, String reason) {
        String identity = WindowMetadata.identities(before, PRIMARY);
        java.io.PrintStream original = System.err;
        java.io.ByteArrayOutputStream log = new java.io.ByteArrayOutputStream();

        try (java.io.PrintStream capture = new java.io.PrintStream(log)) {
            System.setErr(capture);
            require(
                    BRIDGE.unchanged(identity, before, after, PRIMARY, SIZES),
                    "legacy fence changed");

            for (ObserverSource source :
                    new ObserverSource[] {ObserverSource.STOCK, ObserverSource.FRAMEWORK}) {
                require(
                        source.unchanged(identity, before, after, PRIMARY, SIZES)
                                == (reason == null),
                        "wrong visibility verdict");
                String expected = reason == null ? "" : "VOYEMU_UI_REJECTION " + reason;
                require(expected.equals(utf8Text(log).trim()), "wrong visibility diagnostic");
                log.reset();
            }
        } finally {
            System.setErr(original);
        }
    }

    private static void visibilityFence() {
        Map<String, Window> before = inventory(false), after = inventory(true);
        Window app = before.get("ab"), changed = after.get("ab");

        transition(before, after, "window_obscured_changed");
        transition(after, before, "window_obscured_changed");
        changed.drawn = false;
        transition(before, after, "window_obscured_changed");
        changed.obscured = false;
        transition(before, after, "window_drawn_changed");
        transition(after, before, "window_drawn_changed");
        changed.drawn = null;
        transition(before, after, "window_drawn_changed");
        transition(after, before, "window_drawn_changed");
        changed.drawn = true;
        changed.obscured = null;
        changed.touchable = false;
        changed.currentFocus = true;
        transition(before, after, null);
        changed.obscured = true;
        app.display = changed.display = null;
        transition(before, after, "window_obscured_changed");
        app.display = changed.display = 1;
        transition(before, after, null);
        app.display = changed.display = 0;
        app.frame[0] = changed.frame[0] = 10;
        app.frame[2] = changed.frame[2] = 20;
        transition(before, after, null);
        app.frame[0] = changed.frame[0] = 0;
        app.visible = changed.visible = false;
        transition(before, after, null);
        app.visible = changed.visible = true;
        app.hasSurface = changed.hasSurface = false;
        transition(before, after, null);
    }

    private static void participationFence() {
        Map<String, Window> before = inventory(false), after = inventory(false);
        Window app = before.get("ab"), changed = after.get("ab");
        String reason = "window_participation_changed";

        for (Boolean hidden : new Boolean[] {false, null}) {
            changed.visible = hidden;
            transition(before, after, reason);
            transition(after, before, reason);
            changed.visible = true;
            changed.viewVisible = hidden;
            transition(before, after, reason);
            transition(after, before, reason);
            changed.viewVisible = true;
        }

        // An unknown surface stays inside the identity fence but cannot supply nodes.
        changed.hasSurface = null;
        transition(before, after, reason);
        transition(after, before, reason);
        app.display = changed.display = null;
        transition(before, after, reason);
        transition(after, before, reason);
        app.display = changed.display = 1;
        transition(before, after, null);
        app.display = changed.display = 0;
        app.visible = false;
        transition(before, after, null);
    }

    private static void fence() {
        Map<String, Window> before = inventory(false), after = inventory(true);
        Window changed = after.get("ab");

        changed.drawn = false;
        after.put("cd", new Window("cd", "other"));
        after.get("cd").display = 1;
        require(
                WindowMetadata.rejectionDetail(before, after, PRIMARY) == null,
                "transient or foreign display change");
        changed.frame[2]--;
        require(
                "window_geometry_changed"
                        .equals(WindowMetadata.rejectionDetail(before, after, PRIMARY)),
                "missed geometry");
        changed.frame[2]++;
        changed.client = "123";
        require(
                "window_identity_changed"
                        .equals(WindowMetadata.rejectionDetail(before, after, PRIMARY)),
                "missed owner replacement");
        changed.client = null;
        changed.display = null;
        require(
                "window_display_changed"
                        .equals(WindowMetadata.rejectionDetail(before, after, PRIMARY)),
                "lost display");
        changed.hasSurface = false;
        require(
                "window_left_scope".equals(WindowMetadata.rejectionDetail(before, after, PRIMARY)),
                "lost surface");
        require(
                "window_entered_scope"
                        .equals(WindowMetadata.rejectionDetail(after, before, PRIMARY)),
                "new surface");
        changed.hasSurface = true;
        changed.display = 0;
        after.get("cd").display = 0;
        before.put("cd", after.get("cd"));
        after.remove("ab");
        after.put("ab", changed);
        require(
                "window_list_reordered"
                        .equals(WindowMetadata.rejectionDetail(before, after, PRIMARY)),
                "LIST order changed without WMS order change");
    }

    public static void main(String[] args) {
        sources();
        rejectedRead();
        visibilityFence();
        participationFence();
        fence();
        windows();
        dump();
        writer();
        System.out.println("ok");
    }
}
