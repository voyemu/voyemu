package android.view;

/** JVM fixture for the hidden Android interface used by ViewServer.close(). */
public interface IWindowManager {
    boolean stopViewServer() throws Exception;
}
