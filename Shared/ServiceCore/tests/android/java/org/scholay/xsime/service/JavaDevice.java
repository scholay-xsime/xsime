package org.scholay.xsime.service;

import java.io.BufferedReader;
import java.io.File;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.PrintStream;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.StandardOpenOption;
import java.util.List;
import java.util.TreeMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * One device over {@link ServiceCore}, for {@code tools/java_device.py}: a line {@code <number> <name>
 * <arguments>} is a call, and its answer comes as {@code <number> <JSON>}. Practice services on this
 * machine alone: its secrets are in plain files.
 */
public final class JavaDevice implements ServiceCore.Host {
    private static final String[] SETTINGS = {"habit/wubi86/full_shape", "habit/wubi86/ascii_punct"};
    private static final Pattern SETTING = Pattern.compile("\"([^\"]+)\":(true|false|null)");
    private final PrintStream output = new PrintStream(System.out, true, StandardCharsets.UTF_8);
    private final File texts, settings;

    private JavaDevice(File folder) {
        texts = new File(folder, "inbox.txt");
        settings = new File(folder, "settings.json");
    }

    public static void main(String[] arguments) throws Exception {
        if (!arguments[1].startsWith("http://127.0.0.1:")) throw new IllegalArgumentException("a practice service on this machine only");
        System.load(new File(arguments[0]).getAbsolutePath());
        File folder = new File(arguments[2]);
        Files.createDirectories(folder.toPath());
        JavaDevice device = new JavaDevice(folder);
        ExecutorService calls = Executors.newCachedThreadPool();
        ServiceCore core = new ServiceCore(new File(folder, "service").getPath(), arguments[3], arguments[1], new UrlHttpClient(),
                new FileSecrets(new File(folder, "secrets")), device);
        BufferedReader input = new BufferedReader(new InputStreamReader(System.in, StandardCharsets.UTF_8));
        for (String line; (line = input.readLine()) != null && !line.equals("quit"); ) {
            String[] parts = line.split(" ", 3);
            calls.execute(() -> device.print(parts[0], core.call(parts[1], parts[2],
                    (answer, thinking) -> device.print("progress", answer.length() + " " + thinking.length()), new ServiceCore.Cancellation())));
        }
        core.close();
        System.exit(0);
    }

    private synchronized void print(String word, String value) { output.println(word + " " + value); }

    @Override public boolean openPage(String url) {
        print("page", url);
        return true;
    }
    @Override public void changed() { print("changed", ""); }

    @Override public synchronized int receive(String text) {
        try {
            List<String> all = texts.exists() ? Files.readAllLines(texts.toPath()) : List.of();
            if (!all.contains(text)) Files.write(texts.toPath(), List.of(text), StandardOpenOption.CREATE, StandardOpenOption.APPEND, StandardOpenOption.SYNC);
        } catch (IOException failure) {
            return LATER;
        }
        print("text", text);
        return ACCEPTED;
    }

    /** All this device has, chosen or not. What `settingsChanged` tells of is in the file by then. */
    @Override public synchronized String settings() throws IOException {
        TreeMap<String, String> all = new TreeMap<>();
        for (String name : SETTINGS) all.put(name, "null");
        return merged(all, settings.exists() ? Files.readString(settings.toPath()) : "{}");
    }

    @Override public synchronized void apply(String changed) throws IOException {
        String all = merged(new TreeMap<>(), settings(), changed);
        Files.writeString(settings.toPath(), all);
        print("settings", all);
    }

    private static String merged(TreeMap<String, String> all, String... each) {
        for (String json : each)
            for (Matcher found = SETTING.matcher(json); found.find(); ) all.put(found.group(1), found.group(2));
        StringBuilder json = new StringBuilder("{");
        all.forEach((name, value) -> json.append(json.length() > 1 ? "," : "").append('"').append(name).append("\":").append(value));
        return json.append("}").toString();
    }
}
