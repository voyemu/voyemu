package android.net;

public record LocalSocketAddress(String name, Namespace namespace) {
    public enum Namespace {
        ABSTRACT
    }
}
