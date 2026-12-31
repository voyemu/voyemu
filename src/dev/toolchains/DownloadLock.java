package com.voyemu.prepare;

import java.io.IOException;
import java.nio.channels.FileChannel;
import java.nio.file.FileAlreadyExistsException;
import java.nio.file.Files;
import java.nio.file.LinkOption;
import java.nio.file.Path;
import java.nio.file.StandardOpenOption;
import java.nio.file.attribute.PosixFilePermissions;
import java.nio.file.attribute.UserPrincipal;
import java.util.LinkedHashMap;
import java.util.Map;

/** Shared by the two source builders only. Matches the launcher's ToolLock byte range. */
record DownloadLock(Path path, Map<String, Object> stamp) {
    @FunctionalInterface
    interface Publication<T> {
        T run(DownloadLock lock) throws Exception;
    }

    private static void require(boolean ok) throws IOException {
        if (!ok) {
            throw new IOException("Unsafe or changed download lock");
        }
    }

    static DownloadLock inspect(Path store) throws IOException {
        Path path = store.resolve("download.lock");

        for (Path at = path; at != null; at = at.getParent()) {
            require(!Files.isSymbolicLink(at));
        }

        if (Files.notExists(path, LinkOption.NOFOLLOW_LINKS)) {
            return new DownloadLock(path, Map.of());
        }

        boolean unix = path.getFileSystem().supportedFileAttributeViews().contains("unix");
        var stamp =
                Files.readAttributes(
                        path,
                        unix
                                ? "unix:dev,ino,nlink,creationTime,lastModifiedTime,ctime,size,mode,owner,isRegularFile"
                                : "basic:fileKey,creationTime,lastModifiedTime,size,isRegularFile",
                        LinkOption.NOFOLLOW_LINKS);
        require(stamp.get("isRegularFile").equals(true) && stamp.get("size").equals(0L));

        if (unix) {
            int mode = (int) stamp.get("mode") & 07777;
            var owner = (UserPrincipal) stamp.get("owner");
            require(
                    stamp.get("nlink").equals(1)
                            && (mode == 0600 || mode == 0640 || mode == 0644)
                            && ProcessHandle.current()
                                    .info()
                                    .user()
                                    .orElseThrow()
                                    .equals(owner.getName()));
        } else {
            require(stamp.get("fileKey") != null);
        }

        return new DownloadLock(path, Map.copyOf(stamp));
    }

    private DownloadLock check(boolean opening) throws IOException {
        DownloadLock current = inspect(path.getParent());

        if (!stamp.isEmpty()) {
            var expected = new LinkedHashMap<>(stamp);

            // macOS may add com.apple.provenance on first writable open. Pin ctime
            // immediately after open, before waiting, preserving identity and mtime.
            if (opening && System.getProperty("os.name").startsWith("Mac")) {
                expected.replace("ctime", current.stamp.get("ctime"));
            }

            require(expected.equals(current.stamp));
        }

        return current;
    }

    void verify() throws IOException {
        check(false);
    }

    <T> T publish(Publication<T> action) throws Exception {
        if (stamp.isEmpty()) {
            try {
                if (path.getFileSystem().supportedFileAttributeViews().contains("posix")) {
                    Files.createFile(
                            path,
                            PosixFilePermissions.asFileAttribute(
                                    PosixFilePermissions.fromString("rw-------")));
                } else {
                    Files.createFile(path);
                }
            } catch (FileAlreadyExistsException race) {
                // Never modify a winner. Check it under the same policy as an old lock.
            }
        }

        var before = check(false);
        require(!before.stamp.isEmpty());

        try (var channel =
                FileChannel.open(path, StandardOpenOption.WRITE, LinkOption.NOFOLLOW_LINKS)) {
            var opened = before.check(true);

            try (var held = channel.lock()) {
                require(held.isValid() && channel.size() == 0);
                opened.verify();
                T result = action.run(opened);
                opened.verify();

                return result;
            }
        }
    }
}
