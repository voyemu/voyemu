package android.view;

/**
 * Only the navigation-bar query the patched stock window calls; the platform interface is not part
 * of the public SDK.
 */
public interface IWindowManager {
    boolean hasNavigationBar(int displayId);
}
