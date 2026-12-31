package org.scholay.xsime.service;

import java.nio.charset.StandardCharsets;
import java.util.concurrent.atomic.AtomicLong;

/**
 * The account at the service and this phone as one of its devices: Shared/ServiceCore, called with
 * a name and JSON. The names, and what they give back, are in Shared/ServiceCore/README.md.
 *
 * <p>A process has one, and closes it only when it ends. Every call may block for as long as a
 * network takes, unless README.md says otherwise, so none belongs on the main thread. They may run
 * at once. Load the native library before.
 */
public final class ServiceCore implements AutoCloseable {
    /** What the app supplies. Any thread calls, also several at once. */
    public interface Host {
        /** Shows the sign-in page in the browser. False when that cannot be done. */
        boolean openPage(String url);

        /** Something in {@code state} is different. On a thread of its own: hand it on. */
        void changed();

        /**
         * A text from another device, as JSON. It has to be on disk before this gives back
         * {@link #ACCEPTED}, also when its {@code id} is there already. Never log it.
         */
        int receive(String text);

        /**
         * Every setting that syncs and that this app has, as JSON: {@code true}, {@code false}, a
         * text, or {@code null} for one the user never chose. One that is missing is taken for one
         * the app does not have: it is never applied.
         */
        String settings() throws Exception;

        /** Takes over the settings in the JSON, all of them or, when it throws, none. */
        void apply(String settings) throws Exception;

        int ACCEPTED = 0;
        int TOO_LARGE = 1;
        /** The user wants nothing from this device. */
        int BLOCKED = 2;
        /** No room, or it cannot be written now. The text stays at the service. */
        int LATER = 3;
    }

    /** Where the sign-in and the keys of this device are kept. */
    public interface Secrets {
        /** Null when there is no such item. Throws when the store cannot tell. */
        byte[] read(String key) throws Exception;

        void write(String key, byte[] data) throws Exception;

        void delete(String key) throws Exception;
    }

    /** Hears an answer of 犀术AI as it grows, on the thread that asked. */
    public interface Progress {
        void onProgress(String answer, String thinking);
    }

    /** For one call: calls it off, from any thread. It then ends soon with an error of the kind "cancelled". */
    public static final class Cancellation {
        private static final AtomicLong LAST = new AtomicLong();
        private final long id = LAST.incrementAndGet();
        private boolean isCancelled, isRunning;

        public synchronized void cancel() {
            isCancelled = true;
            if (isRunning) cancelCancellation(id);
        }

        private synchronized long begin() {
            if (isRunning) throw new IllegalStateException("for one call");
            createCancellation(id);
            isRunning = true;
            if (isCancelled) cancelCancellation(id);
            return id;
        }

        private synchronized void end() {
            isRunning = false;
            destroyCancellation(id);
        }
    }

    private long handle;
    private int calls;
    private boolean isClosing;

    /**
     * @param folder a folder of the app's for this alone, the same for every process, that is not
     *     backed up: {@code new File(context.getNoBackupFilesDir(), "service")}
     * @param deviceName what the others see until the user renames it
     * @param address null for the official service
     */
    public ServiceCore(String folder, String deviceName, String address, HttpClient http, Secrets secrets, Host host) {
        if (folder == null || deviceName == null || http == null || secrets == null || host == null) throw new NullPointerException();
        handle = open(bytes(folder), bytes(deviceName), address == null ? null : bytes(address), http, secrets, host);
    }

    public String call(String name, String arguments) { return call(name, arguments, null, null); }

    /** Gives back JSON with either {@code result} or {@code error}. Never throws for what went wrong at the service. */
    public String call(String name, String arguments, Progress progress, Cancellation cancellation) {
        synchronized (this) {
            if (handle == 0 || isClosing) throw new IllegalStateException("closed");
            calls++;
        }
        try {
            long id = cancellation == null ? 0 : cancellation.begin();
            try {
                return text(call(handle, bytes(name), bytes(arguments), progress, id));
            } finally {
                if (cancellation != null) cancellation.end();
            }
        } finally {
            synchronized (this) {
                calls--;
                notifyAll();
            }
        }
    }

    /** Gives up whatever is under way and waits for it. What is not finished goes on the next time. */
    @Override public void close() {
        long closed;
        synchronized (this) {
            if (handle == 0 || isClosing) return;
            isClosing = true;
            closed = handle;
        }
        shut(closed);
        boolean isInterrupted = false;
        synchronized (this) {
            while (calls > 0) {
                try { wait(); } catch (InterruptedException ignored) { isInterrupted = true; }
            }
            handle = 0;
        }
        destroy(closed);
        if (isInterrupted) Thread.currentThread().interrupt();
    }

    // Texts cross over as UTF-8: JNI's own strings are not, and break an emoji.
    static byte[] bytes(String text) { return text.getBytes(StandardCharsets.UTF_8); }
    static String text(byte[] bytes) { return new String(bytes, StandardCharsets.UTF_8); }

    private static native long open(byte[] folder, byte[] deviceName, byte[] address, HttpClient http, Secrets secrets, Host host);
    private static native byte[] call(long handle, byte[] name, byte[] arguments, Progress progress, long cancellation);
    private static native void shut(long handle);
    private static native void destroy(long handle);
    private static native void createCancellation(long id);
    private static native void cancelCancellation(long id);
    private static native void destroyCancellation(long id);

    // Called by the library. An exception becomes an error there.

    private static boolean openPage(Host host, byte[] url) { return host.openPage(text(url)); }
    private static void changed(Host host) { host.changed(); }
    private static int receive(Host host, byte[] received) { return host.receive(text(received)); }
    private static byte[] settings(Host host) throws Exception { return bytes(host.settings()); }
    private static void apply(Host host, byte[] settings) throws Exception { host.apply(text(settings)); }
    private static byte[] read(Secrets secrets, byte[] key) throws Exception { return secrets.read(text(key)); }
    private static void write(Secrets secrets, byte[] key, byte[] data) throws Exception { secrets.write(text(key), data); }
    private static void delete(Secrets secrets, byte[] key) throws Exception { secrets.delete(text(key)); }
    private static void progress(Progress progress, byte[] answer, byte[] thinking) { progress.onProgress(text(answer), text(thinking)); }
    private static HttpClient.Exchange exchange(HttpClient http, byte[] method, byte[] url, byte[][] headers, byte[] body, int idleMillis, int totalMillis) {
        String[] texts = new String[headers.length];
        for (int index = 0; index < texts.length; index++) texts[index] = text(headers[index]);
        return http.exchange(text(method), text(url), texts, body, idleMillis, totalMillis);
    }
    private static void run(HttpClient.Exchange exchange, long answer) throws Exception { exchange.run(new HttpClient.Answer(answer)); }
    private static void cancel(HttpClient.Exchange exchange) { exchange.cancel(); }
}
