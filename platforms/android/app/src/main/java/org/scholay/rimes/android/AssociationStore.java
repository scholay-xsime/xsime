package org.scholay.rimes.android;

import android.content.Context;
import android.util.AtomicFile;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import org.scholay.rimes.core.Associations;

/** Learned next words: one private file outside backup, read and written only on EngineWorker.QUEUE. */
final class AssociationStore {
    private AssociationStore() {}
    private static File file(Context context) { return new File(context.getNoBackupFilesDir(),"associations-v1.tsv"); }
    static Associations.Index index(File resources) {
        try { return new Associations.Index(Files.readAllBytes(new File(resources,"associations.tsv").toPath())); }
        catch(IOException missing) { return Associations.Index.EMPTY; }
    }
    static Associations.History load(Context context) {
        try {
            File file=file(context); if(!file.isFile() || file.length()>1024*1024) return new Associations.History();
            return Associations.History.load(new String(new AtomicFile(file).readFully(),StandardCharsets.UTF_8));
        } catch(IOException unreadable) { return new Associations.History(); }
    }
    static void save(Context context,String value) {
        AtomicFile file=new AtomicFile(file(context)); FileOutputStream out=null;
        try { out=file.startWrite(); out.write(value.getBytes(StandardCharsets.UTF_8)); file.finishWrite(out); }
        catch(IOException error) { if(out!=null) file.failWrite(out); /* The next normal save tries again. */ }
    }
    /** The keyboard drops its own copy when the revision changes, so an older save cannot bring it back. */
    static void clear(Context context,Runnable done) {
        Context app=context.getApplicationContext(); new KeyboardSettings(app).resetAssociations();
        EngineWorker.QUEUE.execute(() -> { new AtomicFile(file(app)).delete(); if(done!=null) new android.os.Handler(android.os.Looper.getMainLooper()).post(done); });
    }
}
