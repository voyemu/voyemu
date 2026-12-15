package android.os;

import java.io.FileDescriptor;

public interface IBinder {
    void dump(FileDescriptor fd, String[] args) throws Exception;
}
