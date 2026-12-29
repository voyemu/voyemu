package com.voyemu.prepare;

import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.Path;

/** Runs against a synthetic checkout, never the developer's actual work directory. */
final class TestWorkspaceTest {
    private static void reject(Path root, Path requested) throws IOException {
        try {
            HostTestRunner.createJob(root, requested);
        } catch (AssertionError | IOException expected) {
            return;
        }

        throw new AssertionError("Accepted " + requested);
    }

    public static void main(String[] args) throws IOException {
        Path root = Path.of(args[0]);

        if (args.length == 1) {
            try {
                TestWorkspace.scratch(root);
            } catch (IllegalArgumentException | IOException expected) {
                return;
            }

            throw new AssertionError("Accepted invalid workspace");
        }

        Path tmp = Path.of(args[1]);
        Path work = tmp.resolve("nested/job");

        if (!HostTestRunner.createJob(root, work).equals(work) || !Files.isDirectory(work)) {
            throw new AssertionError("Wrong host job location");
        }

        reject(root, work);
        reject(root, tmp);
        reject(root, tmp.resolve("../outside"));
        reject(root, root.resolve(".local/work/tmp/escape"));

        if (Files.isSymbolicLink(tmp.resolve("linked"))) {
            reject(root, tmp.resolve("linked/escape"));
        }
    }
}
