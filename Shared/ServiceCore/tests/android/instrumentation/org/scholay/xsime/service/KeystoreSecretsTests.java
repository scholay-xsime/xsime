package org.scholay.xsime.service;

import java.io.File;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.file.Files;
import java.security.Key;
import java.security.KeyStore;
import java.security.KeyStoreSpi;
import java.security.Provider;
import java.security.Security;
import java.security.UnrecoverableKeyException;
import java.security.cert.Certificate;
import java.util.Arrays;
import java.util.Collections;
import java.util.Date;
import java.util.Enumeration;

/** What the phone's keystore does wrong now and then: nothing stored may be lost by it. */
final class KeystoreSecretsTests {
    private static final String ALIAS = "org.scholay.xsime.service.keystore-tests";
    private static final byte[] DATA = {1, 2, 3}, OTHER = {4, 5};

    private KeystoreSecretsTests() {}

    static void run(File folder) throws Exception {
        KeystoreSecrets secrets = new KeystoreSecrets(folder, ALIAS);
        File file = new File(folder, "one.bin");
        secrets.delete("one");
        forgetKey();
        check(secrets.read("one") == null, "nothing yet");
        secrets.write("one", DATA);
        check(Arrays.equals(secrets.read("one"), DATA), "what was written");

        // The keystore cannot be asked. Until Android 11 it says that there is no key.
        byte[] stored = Files.readAllBytes(file.toPath());
        for (boolean isSilent : new boolean[] {true, false}) {
            Security.insertProviderAt(new Faulty(isSilent), 1);
            try {
                check(fails(() -> new KeystoreSecrets(folder, ALIAS).read("one")), "not the same as no key");
                check(fails(() -> new KeystoreSecrets(folder, ALIAS).write("one", OTHER)), "no new key either");
            } finally {
                Security.removeProvider(Faulty.NAME);
            }
            check(Arrays.equals(Files.readAllBytes(file.toPath()), stored), "the file is as it was");
            check(Arrays.equals(secrets.read("one"), DATA), "it opens again");
        }

        // Damaged: nobody opens it again. It is as if there were none, and a new one takes its place.
        for (int length : new int[] {0, 5, stored.length - 1, stored.length}) {
            byte[] damaged = Arrays.copyOf(stored, length);
            if (length > 0) damaged[length - 1] ^= 1;
            Files.write(file.toPath(), damaged);
            check(secrets.read("one") == null, "damaged");
            check(Arrays.equals(Files.readAllBytes(file.toPath()), damaged), "reading deletes nothing");
        }
        secrets.write("one", DATA);
        check(Arrays.equals(secrets.read("one"), DATA), "in place of the damaged one");

        // The key is gone for good.
        forgetKey();
        check(secrets.read("one") == null && secrets.read("one") == null && file.exists(), "without its key");
        Security.insertProviderAt(new Faulty(true), 1);
        try {
            check(fails(() -> secrets.write("one", OTHER)), "it is looked for again before there is a new one");
        } finally {
            Security.removeProvider(Faulty.NAME);
        }
        // One that was made while the keystore did not answer stays until it does.
        secrets.write("one", OTHER);
        KeyStore store = KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        check(!store.containsAlias(ALIAS + ".probe"), "the probe is not left behind");
        check(Arrays.equals(new KeystoreSecrets(folder, ALIAS).read("one"), OTHER), "with a new key");
        secrets.delete("one");
        check(!file.exists(), "deleted");
        forgetKey();
    }

    private static void forgetKey() throws Exception {
        KeyStore store = KeyStore.getInstance("AndroidKeyStore");
        store.load(null);
        store.deleteEntry(ALIAS);
    }

    private static void check(boolean isTrue, String what) {
        if (!isTrue) throw new AssertionError(what);
    }

    private interface Work { void run() throws Exception; }

    private static boolean fails(Work work) {
        try {
            work.run();
            return false;
        } catch (Exception expected) {
            return true;
        }
    }

    /** Stands in front of the phone's keystore. */
    private static final class Faulty extends Provider {
        static final String NAME = "XsimeFaultyKeyStore";
        private static final long serialVersionUID = 1;

        Faulty(boolean isSilent) {
            super(NAME, 1, "");
            putService(new Service(this, "KeyStore", "AndroidKeyStore", Store.class.getName(), null, null) {
                @Override public Object newInstance(Object unused) { return new Store(isSilent); }
            });
        }
    }

    private static final class Store extends KeyStoreSpi {
        private final boolean isSilent;

        Store(boolean isSilent) { this.isSilent = isSilent; }

        @Override public Key engineGetKey(String alias, char[] password) throws UnrecoverableKeyException {
            if (isSilent) return null;
            throw new UnrecoverableKeyException("busy");
        }
        @Override public Certificate[] engineGetCertificateChain(String alias) { return null; }
        @Override public Certificate engineGetCertificate(String alias) { return null; }
        @Override public Date engineGetCreationDate(String alias) { return null; }
        @Override public void engineSetKeyEntry(String alias, Key key, char[] password, Certificate[] chain) {}
        @Override public void engineSetKeyEntry(String alias, byte[] key, Certificate[] chain) {}
        @Override public void engineSetCertificateEntry(String alias, Certificate certificate) {}
        @Override public void engineDeleteEntry(String alias) {}
        @Override public Enumeration<String> engineAliases() { return Collections.emptyEnumeration(); }
        @Override public boolean engineContainsAlias(String alias) { return false; }
        @Override public int engineSize() { return 0; }
        @Override public boolean engineIsKeyEntry(String alias) { return false; }
        @Override public boolean engineIsCertificateEntry(String alias) { return false; }
        @Override public String engineGetCertificateAlias(Certificate certificate) { return null; }
        @Override public void engineStore(OutputStream stream, char[] password) {}
        @Override public void engineLoad(InputStream stream, char[] password) {}
    }
}
