package com.voyemu.api;

import android.net.LocalServerSocket;
import android.net.LocalSocket;
import android.net.LocalSocketAddress;
import android.view.IWindowManager;

import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.InputStreamReader;
import java.lang.reflect.Field;
import java.nio.charset.StandardCharsets;
import java.nio.file.Path;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

public final class ObserverCloseTest {
    private static final String ID = "10000000000000000000000000000001";
    private static final String AUTH = "10000000000000000000000000000002";

    private static void check(boolean value, String failure) {
        if (!value) {
            throw new AssertionError(failure);
        }
    }

    private static Field field(Class<?> type, String name) throws ReflectiveOperationException {
        Field field = type.getDeclaredField(name);

        field.setAccessible(true);

        return field;
    }

    private static void closeObserver(boolean disconnect, boolean owned) throws Exception {
        ViewServer viewServer = (ViewServer) field(ObserverMain.class, "VIEW_SERVER").get(null);
        CountDownLatch released = new CountDownLatch(1);

        // Seed the already owned server so the test never opens a ViewServer socket.
        field(ViewServer.class, "manager")
                .set(
                        viewServer,
                        (IWindowManager)
                                () -> {
                                    released.countDown();

                                    return true;
                                });
        field(ViewServer.class, "port").setInt(viewServer, owned ? 4939 : 0);
        CompletableFuture<Void> finished = new CompletableFuture<>();
        Thread observer =
                new Thread(
                        () -> {
                            try {
                                ObserverMain.main(new String[] {ID, AUTH});
                                finished.complete(null);
                            } catch (Exception | LinkageError error) {
                                finished.completeExceptionally(error);
                            }
                        },
                        "observer");
        observer.start();

        try (LocalSocket client = new LocalSocket()) {
            LocalServerSocket listener;

            try {
                listener = LocalServerSocket.bound();
            } catch (java.util.concurrent.TimeoutException timeout) {
                if (finished.isDone()) {
                    finished.get();
                }

                throw timeout;
            }

            LocalSocketAddress address =
                    new LocalSocketAddress(
                            "voyemu-ui-" + ID, LocalSocketAddress.Namespace.ABSTRACT);

            try (LocalSocket unauthorized = new LocalSocket()) {
                unauthorized.connect(address);
                unauthorized.resumeResponse();
                unauthorized
                        .getOutputStream()
                        .write(
                                "{\"schema\":1,\"op\":\"close\",\"auth\":\"wrong\"}\n"
                                        .getBytes(StandardCharsets.UTF_8));
                unauthorized.getOutputStream().flush();
                String reply =
                        new String(
                                unauthorized.getInputStream().readAllBytes(),
                                StandardCharsets.UTF_8);
                check(
                        "request_owner".equals(new JSONObject(reply).optString("reason")),
                        "wrong auth accepted");
            }

            client.connect(address);
            check(listener.awaitNextAccept(), "observer did not return to blocking accept");
            String request =
                    new JSONObject()
                                    .put("schema", 1)
                                    .put("op", "close")
                                    .put("auth", AUTH)
                                    .toString()
                            + "\n";
            client.getOutputStream().write(request.getBytes(StandardCharsets.UTF_8));
            client.getOutputStream().flush();
            check(client.awaitResponseWrite(), "observer did not attempt the close ACK");
            check(!listener.closed, "listener closed before response");

            if (disconnect) {
                client.close();
                client.resumeResponse();
                check(client.awaitResponseReset(), "observer response did not see the disconnect");
            } else {
                client.resumeResponse();

                try (BufferedReader response =
                        new BufferedReader(
                                new InputStreamReader(
                                        client.getInputStream(), StandardCharsets.UTF_8))) {
                    String ack = response.readLine();
                    check(ack != null, "missing close ACK");
                    JSONObject body = new JSONObject(ack);
                    check(
                            body.optInt("schema") == 1
                                    && body.optBoolean("ok")
                                    && body.optBoolean("closed"),
                            "invalid close ACK");
                }
            }

            finished.get(3, TimeUnit.SECONDS);
            check(listener.closed, "listener still open");
            check((released.getCount() == 0) == owned, "wrong ViewServer ownership on close");
        } finally {
            observer.interrupt();
            observer.join(3000);
        }
    }

    public static void main(String[] args) throws Exception {
        if (args.length == 2 && "--child".equals(args[0])) {
            closeObserver(!"ack".equals(args[1]), !"foreign".equals(args[1]));

            return;
        }

        String executable =
                System.getProperty("os.name").startsWith("Windows") ? "java.exe" : "java";
        String java = Path.of(System.getProperty("java.home"), "bin", executable).toString();

        for (String mode : new String[] {"ack", "disconnect", "foreign"}) {
            Process child =
                    new ProcessBuilder(
                                    java,
                                    "-cp",
                                    System.getProperty("java.class.path"),
                                    ObserverCloseTest.class.getName(),
                                    "--child",
                                    mode)
                            .inheritIO()
                            .start();

            try {
                check(child.waitFor(15, TimeUnit.SECONDS), mode + " fixture timeout");
                check(child.exitValue() == 0, mode + " fixture failed");
            } finally {
                if (child.isAlive()) {
                    child.destroyForcibly().waitFor(3, TimeUnit.SECONDS);
                }
            }
        }
    }
}
