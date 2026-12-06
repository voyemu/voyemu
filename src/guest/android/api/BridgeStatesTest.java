package com.voyemu.api;

import java.util.Map;

public final class BridgeStatesTest {
    private static void require(boolean condition) {
        if (!condition) {
            throw new AssertionError();
        }
    }

    private static String entry(String key, String value) {
        return key + "=" + value.length() + "," + value + " ";
    }

    /** One dump node as the pinned ViewDumpBridge frames it, with bridge privacy verdicts. */
    private static ViewDump.Node node(String klass, String... properties) {
        StringBuilder dump = new StringBuilder(klass + "@7f01 ");

        for (int i = 0; i < properties.length; i += 2) {
            dump.append(entry(properties[i], properties[i + 1]));
        }

        return ViewDump.parse(dump.append("\nDONE.\n").toString()).get(0);
    }

    private static ViewDump.Node view(String... properties) {
        String[] privacy = {
            "voyemu:bridge_version", "1",
            "voyemu:sensitive", "false",
            "voyemu:editable", "false",
            "voyemu:password", "false",
            "voyemu:input_type", "unknown",
            "voyemu:text_status", "none"
        };
        String[] all = new String[privacy.length + properties.length];

        System.arraycopy(privacy, 0, all, 0, privacy.length);
        System.arraycopy(properties, 0, all, privacy.length, properties.length);

        return node("android.widget.ImageView", all);
    }

    private static void states() {
        Map<String, Object> states =
                BridgeMetadata.states(
                        view(
                                "voyemu:pressed", "true",
                                "voyemu:activated", "false",
                                "voyemu:hovered", "false",
                                "voyemu:shown", "false",
                                "voyemu:transient_state", "true",
                                "voyemu:checkable", "true",
                                "voyemu:scrollable", "false",
                                "voyemu:elevation", "4.5",
                                "voyemu:translation_z", "unknown",
                                "voyemu:animation", "running"));

        require(Boolean.TRUE.equals(states.get("pressed")));
        require(Boolean.FALSE.equals(states.get("activated")));
        require(!states.containsKey("shown"));
        require(Boolean.TRUE.equals(states.get("transient_state")));
        require(Boolean.TRUE.equals(states.get("checkable")));
        require(Boolean.FALSE.equals(states.get("scrollable")));
        require(Double.valueOf(4.5).equals(states.get("elevation")));
        require(states.containsKey("translation_z") && states.get("translation_z") == null);
        require("running".equals(states.get("animation")));
        require(
                BridgeMetadata.states(view("voyemu:animation", "spinning")).get("animation")
                        == null);
        // A legacy node without the bridge has unknown states, whatever its dump says.
        Map<String, Object> legacy =
                BridgeMetadata.states(
                        node(
                                "android.view.View",
                                "voyemu:pressed",
                                "true",
                                "voyemu:animation",
                                "none"));
        require(legacy.get("pressed") == null && legacy.get("animation") == null);
    }

    private static void descriptions() {
        ViewDump.Node icon =
                view(
                        "voyemu:description_status", "available",
                        "voyemu:content_description", "Свет ON");

        require("Свет ON".equals(BridgeMetadata.description(icon)));
        require("available".equals(BridgeMetadata.descriptionStatus(icon)));
        ViewDump.Node none = view("voyemu:description_status", "none");
        require(
                BridgeMetadata.description(none).isEmpty()
                        && "none".equals(BridgeMetadata.descriptionStatus(none)));
        // A text view whose text is redacted keeps its description redacted too.
        ViewDump.Node password =
                node(
                        "android.widget.EditText",
                        "voyemu:bridge_version",
                        "1",
                        "voyemu:sensitive",
                        "true",
                        "voyemu:editable",
                        "true",
                        "voyemu:password",
                        "true",
                        "voyemu:input_type",
                        "129",
                        "voyemu:text_status",
                        "redacted",
                        "voyemu:description_status",
                        "available",
                        "voyemu:content_description",
                        "PRIVATE_VALUE");
        require(
                BridgeMetadata.description(password).isEmpty()
                        && "redacted".equals(BridgeMetadata.descriptionStatus(password)));
        ViewDump.Node legacy =
                node(
                        "android.view.View",
                        "voyemu:description_status",
                        "available",
                        "voyemu:content_description",
                        "legacy");
        require(
                BridgeMetadata.description(legacy).isEmpty()
                        && "unknown".equals(BridgeMetadata.descriptionStatus(legacy)));
    }

    private static void progress() {
        Map<String, Object> volume =
                BridgeMetadata.progress(
                        view(
                                "voyemu:progress_indeterminate", "false",
                                "voyemu:progress", "35",
                                "voyemu:progress_min", "0",
                                "voyemu:progress_max", "100"));

        require("available".equals(volume.get("status")));
        require(Integer.valueOf(35).equals(volume.get("progress")));
        require(Integer.valueOf(100).equals(volume.get("max")));
        require(Boolean.FALSE.equals(volume.get("indeterminate")));
        require(BridgeMetadata.progress(view()).isEmpty());
        Map<String, Object> outside =
                BridgeMetadata.progress(
                        view(
                                "voyemu:progress_indeterminate", "false",
                                "voyemu:progress", "101",
                                "voyemu:progress_min", "0",
                                "voyemu:progress_max", "100"));
        require("unavailable".equals(outside.get("status")) && !outside.containsKey("progress"));
    }

    /** One editor node as the bridge frames it, with its hint and selection. */
    private static ViewDump.Node editor(String sensitive, String password, String inputType) {
        return node(
                "android.widget.EditText",
                "voyemu:bridge_version",
                "1",
                "voyemu:sensitive",
                sensitive,
                "voyemu:editable",
                "true",
                "voyemu:password",
                password,
                "voyemu:input_type",
                inputType,
                "voyemu:text_status",
                "true".equals(sensitive) ? "redacted" : "available",
                "voyemu:hint",
                "Город",
                "voyemu:showing_hint",
                "false",
                "voyemu:selection_start",
                "1",
                "voyemu:selection_end",
                "6",
                "text:mText",
                "Москва");
    }

    private static void editors() {
        Map<String, Object> city = BridgeMetadata.editor(editor("false", "false", "1"));

        require("available".equals(city.get("editor_status")));
        require("Город".equals(city.get("hint")) && Boolean.FALSE.equals(city.get("showing_hint")));
        require(
                Integer.valueOf(1).equals(city.get("selection_start"))
                        && Integer.valueOf(6).equals(city.get("selection_end")));
        require(
                "available".equals(city.get("selection_status"))
                        && "utf16".equals(city.get("selection_unit")));
        require("Москва".equals(BridgeMetadata.text(editor("false", "false", "1"))));
        Map<String, Object> secret = BridgeMetadata.editor(editor("true", "true", "129"));
        require(
                "redacted".equals(secret.get("editor_status"))
                        && "redacted".equals(secret.get("selection_status"))
                        && !secret.containsKey("hint")
                        && !secret.containsKey("selection_start")
                        && secret.get("selection_unit") == null);
        require(BridgeMetadata.text(editor("true", "true", "129")).isEmpty());
        Map<String, Object> label = BridgeMetadata.editor(view());
        require(
                "unsupported".equals(label.get("editor_status"))
                        && "unsupported".equals(label.get("selection_status"))
                        && !label.containsKey("hint"));
        Map<String, Object> legacy =
                BridgeMetadata.editor(node("android.widget.EditText", "voyemu:hint", "Город"));
        require(
                "unknown".equals(legacy.get("editor_status"))
                        && "unknown".equals(legacy.get("selection_status"))
                        && legacy.containsKey("selection_unit")
                        && legacy.get("selection_unit") == null);
    }

    public static void main(String[] args) {
        states();
        editors();
        descriptions();
        progress();
        System.out.println("Bridge state, editor, description and progress metadata tests passed");
    }
}
