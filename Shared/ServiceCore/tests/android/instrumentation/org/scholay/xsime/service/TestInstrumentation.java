package org.scholay.xsime.service;

import android.app.Activity;
import android.app.Instrumentation;
import android.os.Bundle;
import android.system.Os;

import java.io.File;
import java.io.InputStream;
import java.nio.file.Files;

/** Runs the suites on a device; {@code -e suites "platform sync"} names some of them. */
public final class TestInstrumentation extends Instrumentation {
    private String suites;

    @Override public void onCreate(Bundle arguments) {
        super.onCreate(arguments);
        suites = arguments.getString("suites", "").trim();
        start();
    }

    @Override public void onStart() {
        Bundle result = new Bundle();
        int code = 1;
        try {
            File folder = getTargetContext().getCacheDir(), vectors = new File(folder, "vectors"), output = new File(folder, "tests.log");
            vectors.mkdirs();
            for (String name : getContext().getAssets().list("vectors")) {
                File file = new File(vectors, name);
                file.delete();
                try (InputStream input = getContext().getAssets().open("vectors/" + name)) { Files.copy(input, file.toPath()); }
            }
            Os.setenv("XSIME_VECTORS", vectors.getPath(), true);
            Os.setenv("TMPDIR", folder.getPath(), true);
            Os.setenv("XSIME_TEST_PATIENCE", "3", true);
            if (suites.isEmpty() || (" " + suites + " ").contains(" platform ")) KeystoreSecretsTests.run(new File(folder, "keystore-tests"));
            System.loadLibrary("xsime_service_tests");
            code = ServiceCoreTests.run(suites.isEmpty() ? new String[0] : suites.split(" +"), output.getPath());
            result.putString("stream", "\n" + new String(Files.readAllBytes(output.toPath()), java.nio.charset.StandardCharsets.UTF_8));
        } catch (Throwable failure) {
            result.putString("stream", "\n" + android.util.Log.getStackTraceString(failure));
        }
        finish(code == 0 ? Activity.RESULT_OK : Activity.RESULT_CANCELED, result);
    }
}
