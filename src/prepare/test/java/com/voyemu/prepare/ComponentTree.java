package com.voyemu.prepare;

import java.nio.file.Files;
import java.nio.file.Path;

/** The source tree of a component as the build compiles it: its own files plus sourceFiles. */
public final class ComponentTree {
    private ComponentTree() {}

    static Path materialize(Path root, Path component, Path target) throws Exception {
        FilesSupport.copyTree(component, target);
        var definition =
                Json.object(Json.parse(Files.readString(target.resolve("component.json"))));

        if (definition.containsKey("sourceFiles")) {
            ComponentSources.copy(
                    Json.obj(definition, "sourceFiles"),
                    target,
                    resource ->
                            Files.readAllBytes(
                                    root.resolve(resource.substring("voyemu/".length()))));
        }

        return target;
    }

    /** Arguments: ROOT COMPONENT TARGET. */
    public static void main(String[] args) throws Exception {
        materialize(Path.of(args[0]), Path.of(args[1]), Path.of(args[2]));
    }
}
