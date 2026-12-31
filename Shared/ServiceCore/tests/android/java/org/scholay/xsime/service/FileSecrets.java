package org.scholay.xsime.service;

import java.io.File;
import java.io.IOException;
import java.nio.file.Files;
import java.nio.file.NoSuchFileException;
import java.nio.file.StandardCopyOption;

/** For practice alone: plain files, where there is no keystore. */
final class FileSecrets implements ServiceCore.Secrets {
    private final File folder;

    FileSecrets(File folder) { this.folder = folder; }

    @Override public byte[] read(String key) throws IOException {
        try {
            return Files.readAllBytes(new File(folder, key).toPath());
        } catch (NoSuchFileException none) {
            return null;
        }
    }
    @Override public synchronized void write(String key, byte[] data) throws IOException {
        Files.createDirectories(folder.toPath());
        File next = new File(folder, key + ".next");
        Files.write(next.toPath(), data);
        Files.move(next.toPath(), new File(folder, key).toPath(), StandardCopyOption.ATOMIC_MOVE, StandardCopyOption.REPLACE_EXISTING);
    }
    @Override public void delete(String key) throws IOException { Files.deleteIfExists(new File(folder, key).toPath()); }
}
