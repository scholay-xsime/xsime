package org.scholay.xsime.service;

import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.SocketTimeoutException;
import java.net.URL;
import java.util.concurrent.ScheduledFuture;
import java.util.concurrent.ScheduledThreadPoolExecutor;
import java.util.concurrent.TimeUnit;

/** The system's own HTTP. Connections are kept for the next request, as the system does. */
public final class UrlHttpClient implements HttpClient {
    private static final int CONNECT_MILLIS = 10_000;
    /** Closes connections: that is network work, which Android forbids on the main thread. */
    private static final ScheduledThreadPoolExecutor CONTROL = new ScheduledThreadPoolExecutor(1, task -> {
        Thread thread = new Thread(task, "XSIME-http-control");
        thread.setDaemon(true);
        return thread;
    });

    static { CONTROL.setRemoveOnCancelPolicy(true); }

    @Override public Exchange exchange(String method, String url, String[] headers, byte[] body, int idleMillis, int totalMillis) {
        return new Request(method, url, headers, body, idleMillis, totalMillis);
    }

    /**
     * Whether plain HTTP may go to this host: this device and the user's own network, as
     * docs/protocols/service-address.md has it. Android can only allow plain HTTP for the whole
     * app, so the app does, and this is what keeps it to those. The same as
     * {@code service_address::IsOnOwnNetwork}; the core never asks for anything else.
     */
    public static boolean isOnOwnNetwork(String host) {
        if (host == null || host.isEmpty()) return false;
        String name = host.toLowerCase(java.util.Locale.ROOT);
        if (name.startsWith("[")) {
            if (!name.endsWith("]")) return false;
            String inside = name.substring(1, name.length() - 1);
            if (inside.equals("::1")) return true;
            int colon = inside.indexOf(':');
            String first = colon < 0 ? inside : inside.substring(0, colon);
            if (!first.matches("[0-9a-f]{1,4}")) return false;
            int value = Integer.parseInt(first, 16);
            return (value & 0xfe00) == 0xfc00 || (value & 0xffc0) == 0xfe80;
        }
        if (name.equals("localhost") || name.length() > 6 && name.endsWith(".local")) return true;
        String[] parts = name.split("\\.", -1);
        if (parts.length != 4) return false;
        int[] numbers = new int[4];
        for (int index = 0; index < 4; index++) {
            if (!parts[index].matches("0|[1-9][0-9]{0,2}")) return false;
            numbers[index] = Integer.parseInt(parts[index]);
            if (numbers[index] > 255) return false;
        }
        int a = numbers[0], b = numbers[1];
        return a == 127 || a == 10 || a == 192 && b == 168 || a == 169 && b == 254 || a == 172 && b >= 16 && b <= 31 || a == 100 && b >= 64 && b <= 127;
    }

    private static final class Request implements Exchange {
        private final String method, url;
        private final String[] headers;
        private final byte[] body;
        private final int idleMillis, totalMillis;
        private HttpURLConnection connection;
        private ScheduledFuture<?> ending;
        private boolean isCancelled, isOver;

        Request(String method, String url, String[] headers, byte[] body, int idleMillis, int totalMillis) {
            this.method = method;
            this.url = url;
            this.headers = headers;
            this.body = body;
            this.idleMillis = idleMillis;
            this.totalMillis = totalMillis;
        }

        @Override public synchronized void cancel() {
            isCancelled = true;
            // Again and again: a connection that is only being made may not hear it the first time.
            if (connection != null && !isOver && ending == null)
                ending = CONTROL.scheduleWithFixedDelay(connection::disconnect, 0, 50, TimeUnit.MILLISECONDS);
        }

        @Override public void run(Answer answer) throws IOException {
            URL asked = new URL(url);
            if (!"https".equals(asked.getProtocol()) && !("http".equals(asked.getProtocol()) && isOnOwnNetwork(asked.getHost())))
                throw new IOException("HTTPS alone, but for this device and the user's own network");
            java.net.URLConnection opened = asked.openConnection();
            if (!(opened instanceof HttpURLConnection)) throw new IOException("HTTP alone");
            HttpURLConnection made = (HttpURLConnection) opened;
            ScheduledFuture<?> limit = null;
            boolean isWhole = false;
            synchronized (this) {
                if (isCancelled) throw new IOException("cancelled");
                connection = made;
            }
            try {
                if (totalMillis > 0) limit = CONTROL.schedule(this::cancel, totalMillis, TimeUnit.MILLISECONDS);
                made.setConnectTimeout(Math.min(CONNECT_MILLIS, Math.max(1, idleMillis)));
                made.setReadTimeout(Math.max(1, idleMillis));
                made.setInstanceFollowRedirects(false);
                made.setUseCaches(false);
                made.setRequestMethod(method);
                // The system's own would name the model of the phone.
                made.setRequestProperty("User-Agent", "XSIME");
                // Compressed, the pieces of a stream would wait for each other.
                made.setRequestProperty("Accept-Encoding", "identity");
                for (int index = 0; index + 1 < headers.length; index += 2) made.setRequestProperty(headers[index], headers[index + 1]);
                if (!method.equals("GET")) {
                    made.setDoOutput(true);
                    try (OutputStream output = made.getOutputStream()) { output.write(body); }
                }
                int status = made.getResponseCode();
                if (status < 100) throw new IOException("not HTTP");
                check();
                if (!answer.status(status)) return;
                InputStream input = status >= 400 ? made.getErrorStream() : made.getInputStream();
                long expected = made.getContentLengthLong(), got = 0;
                if (input != null) {
                    // Closed only once it is at its end: closing first reads what is left of a short answer.
                    byte[] part = new byte[8_192];
                    for (int length; (length = input.read(part)) != -1; ) {
                        check();
                        got += length;
                        if (length > 0 && !answer.data(part, length)) return;
                    }
                }
                check();
                if (expected >= 0 && got < expected) throw new IOException("the answer is not whole");
                if (input != null) input.close();
                isWhole = true;
            } catch (SocketTimeoutException silence) {
                throw silence;
            } catch (RuntimeException broken) {
                // What a connection that is closed from outside may end in.
                throw new IOException(broken);
            } finally {
                if (limit != null) limit.cancel(false);
                synchronized (this) {
                    isOver = true;
                    if (ending != null) ending.cancel(false);
                }
                if (!isWhole) made.disconnect();
            }
        }

        private synchronized void check() throws IOException {
            if (isCancelled) throw new IOException("cancelled");
        }
    }
}
