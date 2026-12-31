package org.scholay.xsime.service;

import java.io.IOException;

/** What the library asks of HTTP. {@link UrlHttpClient} is one. Any thread may call. */
public interface HttpClient {
    /**
     * Prepares one request. {@code headers} holds names and values in turn. No redirect is
     * followed, no cookie sent, nothing kept on disk, and no header added that names the user or
     * the device.
     *
     * @param idleMillis the longest time without a byte
     * @param totalMillis the longest time in all, or 0
     */
    Exchange exchange(String method, String url, String[] headers, byte[] body, int idleMillis, int totalMillis);

    interface Exchange {
        /** Sends the request and hands over the answer on this thread. Throws when it breaks off. */
        void run(Answer answer) throws IOException;

        /** Ends {@link #run} soon, from another thread, also when it has not begun. */
        void cancel();
    }

    /** Where an answer goes: first the status, then each piece as it comes. */
    final class Answer {
        private final long handle;

        Answer(long handle) { this.handle = handle; }

        /** False when no more is wanted: {@link Exchange#run} returns then, and nothing has failed. */
        public boolean status(int status) { return status(handle, status); }
        public boolean data(byte[] data, int length) { return data(handle, data, length); }

        private static native boolean status(long handle, int status);
        private static native boolean data(long handle, byte[] data, int length);
    }
}
