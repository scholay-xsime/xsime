package org.scholay.xsime.service;

import java.io.File;

/** Runs the suites over the HTTP and the secrets of Java: {@code ServiceCoreTests <library> [suite...]}. */
public final class ServiceCoreTests {
    private ServiceCoreTests() {}

    public static void main(String[] arguments) {
        System.load(new File(arguments[0]).getAbsolutePath());
        System.exit(run(java.util.Arrays.copyOfRange(arguments, 1, arguments.length), null));
    }

    static native int run(String[] wanted, String output);

    // Called by the tests.

    static HttpClient http(String unused) { return new UrlHttpClient(); }
    static ServiceCore.Secrets secrets(String folder) throws Exception {
        if (!System.getProperty("java.vendor", "").contains("Android")) return new FileSecrets(new File(folder));
        return (ServiceCore.Secrets) Class.forName("org.scholay.xsime.service.KeystoreSecrets")
                .getDeclaredConstructor(File.class, String.class).newInstance(new File(folder), "org.scholay.xsime.service.tests");
    }
}
