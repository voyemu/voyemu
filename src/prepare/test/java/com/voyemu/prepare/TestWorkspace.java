package com.voyemu.prepare;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;

/** Scratch for host tests only. Never redirect a simulated installation's runtime storage. */
final class TestWorkspace {
    private TestWorkspace() {}

    static Path scratch(Path root) throws IOException {
        String selected = System.getenv("VOYEMU_WORK_DIR");
        Path project = root.toRealPath();
        Path base = project.resolve(".local/work");

        if (selected != null && !selected.isEmpty()) {
            Path workspace = Path.of(selected);

            if (!workspace.isAbsolute()
                    || workspace.getParent() == null
                    || workspace.equals(project)
                    || !Files.isDirectory(workspace)
                    || !workspace.equals(workspace.toRealPath())
                    || (Files.exists(base) && Files.isSameFile(workspace, base))) {
                throw new IllegalArgumentException("Expected an absolute private VOYEMU_WORK_DIR");
            }

            base = workspace;
        }

        Path scratch = base.resolve("tmp");

        for (Path path = scratch; path != null; path = path.getParent()) {
            if (Files.isSymbolicLink(path)) {
                throw new IOException("Linked test directory: " + path);
            }
        }

        Files.createDirectories(scratch);

        if (!scratch.equals(scratch.toRealPath())) {
            throw new IOException("Noncanonical test directory: " + scratch);
        }

        return scratch;
    }
}
