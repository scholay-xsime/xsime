package org.scholay.xsime.service;

import android.security.keystore.KeyGenParameterSpec;
import android.security.keystore.KeyProperties;

import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.security.GeneralSecurityException;
import java.security.KeyStore;
import java.security.KeyStoreException;
import java.util.Arrays;

import javax.crypto.AEADBadTagException;
import javax.crypto.Cipher;
import javax.crypto.KeyGenerator;
import javax.crypto.SecretKey;
import javax.crypto.spec.GCMParameterSpec;

/**
 * Each item in a file of the app's own, encrypted with a key that never leaves the phone's
 * keystore. Files that reach another phone open nowhere, so nothing there takes itself for this one.
 */
public final class KeystoreSecrets implements ServiceCore.Secrets {
    private static final String STORE = "AndroidKeyStore";
    private static final int IV_LENGTH = 12, TAG_BITS = 128;
    /** Of all of them in this process: one makes the key, and the others take it. */
    private static final Object LOCK = new Object();

    private final File folder;
    private final String alias;
    /** There was no key, for sure, when it was last looked for. */
    private boolean isGone;

    /** @param folder is not backed up: {@code new File(context.getNoBackupFilesDir(), "service/secrets")} */
    public KeystoreSecrets(File folder) { this(folder, "org.scholay.xsime.service"); }

    /** With a key of its own, for a test. */
    KeystoreSecrets(File folder, String alias) {
        this.folder = folder;
        this.alias = alias;
    }

    /**
     * Null also for a file that nobody can ever open again: its key is gone, or it is damaged. The
     * user signs in anew, which replaces it. It is not deleted for that: only {@link #delete} does.
     */
    @Override public byte[] read(String key) throws Exception {
        synchronized (LOCK) {
            File file = file(key);
            if (!file.exists()) return null;
            byte[] stored = all(file);
            SecretKey secret = existing();
            if (secret == null || stored.length <= IV_LENGTH) return null;
            Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
            cipher.init(Cipher.DECRYPT_MODE, secret, new GCMParameterSpec(TAG_BITS, stored, 0, IV_LENGTH));
            cipher.updateAAD(key.getBytes(StandardCharsets.UTF_8));
            try {
                return cipher.doFinal(stored, IV_LENGTH, stored.length - IV_LENGTH);
            } catch (AEADBadTagException damaged) {
                return null;
            }
        }
    }

    @Override public void write(String key, byte[] data) throws Exception {
        synchronized (LOCK) {
            // A new key would close all that is there: another process may have made one by now.
            isGone = false;
            SecretKey secret = existing();
            if (secret == null) secret = create(alias);
            Cipher cipher = Cipher.getInstance("AES/GCM/NoPadding");
            cipher.init(Cipher.ENCRYPT_MODE, secret);
            byte[] iv = cipher.getIV();
            if (iv.length != IV_LENGTH) throw new GeneralSecurityException("iv");
            cipher.updateAAD(key.getBytes(StandardCharsets.UTF_8));
            byte[] sealed = cipher.doFinal(data), stored = Arrays.copyOf(iv, IV_LENGTH + sealed.length);
            System.arraycopy(sealed, 0, stored, IV_LENGTH, sealed.length);
            if (!folder.isDirectory() && !folder.mkdirs() && !folder.isDirectory()) throw new IOException("folder");
            File next = File.createTempFile("next", null, folder);
            try {
                try (FileOutputStream output = new FileOutputStream(next)) {
                    output.write(stored);
                    output.getFD().sync();
                }
                // In one step, so that a crash leaves the old one or the new one.
                if (!next.renameTo(file(key))) throw new IOException("rename");
            } finally {
                next.delete();
            }
        }
    }

    @Override public void delete(String key) throws Exception {
        synchronized (LOCK) {
            File file = file(key);
            if (!file.delete() && file.exists()) throw new IOException("delete");
        }
    }

    private File file(String key) throws IOException {
        if (!key.matches("[a-z0-9-]{1,64}")) throw new IOException("name");
        return new File(folder, key + ".bin");
    }

    /**
     * Null when there is no key, for sure. Until Android 11 the keystore also says so when it only
     * could not be asked. The answer counts once it knows a key made just before, and gives it again.
     */
    private SecretKey existing() throws Exception {
        SecretKey secret = find(alias);
        if (secret != null || isGone) {
            isGone = secret == null;
            return secret;
        }
        String probe = alias + ".probe";
        create(probe);
        boolean isAnswering = find(probe) != null;
        store().deleteEntry(probe);
        if (!isAnswering) throw new KeyStoreException("the keystore does not answer");
        secret = find(alias);
        isGone = secret == null;
        return secret;
    }

    private static SecretKey find(String alias) throws Exception { return (SecretKey) store().getKey(alias, null); }

    private static KeyStore store() throws Exception {
        KeyStore store = KeyStore.getInstance(STORE);
        store.load(null);
        return store;
    }

    private static SecretKey create(String alias) throws Exception {
        KeyGenerator generator = KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, STORE);
        generator.init(new KeyGenParameterSpec.Builder(alias, KeyProperties.PURPOSE_ENCRYPT | KeyProperties.PURPOSE_DECRYPT)
                .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                .setKeySize(256)
                .build());
        return generator.generateKey();
    }

    private static byte[] all(File file) throws IOException {
        byte[] data = new byte[(int) file.length()];
        try (FileInputStream input = new FileInputStream(file)) {
            for (int got = 0; got < data.length; ) {
                int count = input.read(data, got, data.length - got);
                if (count < 0) throw new IOException("short");
                got += count;
            }
        }
        return data;
    }
}
