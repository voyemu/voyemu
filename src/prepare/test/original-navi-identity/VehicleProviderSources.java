package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;

/** Exercise the same CAN source selection and edits as the guest Java build. */
public class VehicleProviderSources {
    public static void main(String[] args) throws Exception {
        Path root = Path.of(args[0]);
        Path work = Path.of(args[1]);

        for (String id :
                new String[] {
                    "free-11-chinese-20260731-7.3.1", "free-11-chinese-20250710-6.11.1"
                }) {
            Path profile = root.resolve("profiles").resolve(id);
            var data = Json.object(Json.parse(Files.readString(profile.resolve("profile.json"))));
            boolean external = Json.obj(data, "original").containsKey("QGVehicle");
            Path component = profile.resolve(Json.str(Json.obj(data, "components"), "canbus"));
            var definition =
                    Json.object(Json.parse(Files.readString(component.resolve("component.json"))));
            Path stage = work.resolve(external ? "external" : "embedded");
            ComponentSources.copy(
                    Json.obj(definition, "sourceFiles"),
                    stage,
                    resource ->
                            Files.readAllBytes(
                                    root.resolve(resource.substring("voyemu/".length()))));
            String edits = Json.str(definition, "sourceEdits");
            Files.copy(component.resolve(edits), stage.resolve(edits));
            ComponentSources.editDeclared(definition, stage);
        }
    }
}
