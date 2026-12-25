package org.scholay.rimes.android;

import android.content.Context;
import android.util.AtomicFile;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import org.scholay.rimes.core.CustomKeyboardLayout;
import org.scholay.rimes.core.Json;

/** Saved layout drafts and, apart from them, the checked copy the keyboard uses. App and keyboard share one process. */
final class KeyboardLayoutStore {
    private static final int MAX_LAYOUTS=64,MAX_BYTES=2<<20;
    static final class Library { final List<CustomKeyboardLayout> layouts=new ArrayList<>(); CustomKeyboardLayout active; }
    private final Context context; private final AtomicFile file; private boolean incomplete;
    KeyboardLayoutStore(Context context) { this.context=context.getApplicationContext(); file=new AtomicFile(new File(context.getFilesDir(),"keyboard-layouts-v1.json")); }
    /** A layout that can no longer be read is left out; the others stay usable. */
    synchronized Library load() {
        Library library=new Library(); incomplete=false;
        try {
            if(!file.getBaseFile().isFile()) return library; if(file.getBaseFile().length()>MAX_BYTES) { incomplete=true; return library; }
            Map<String,Object> stored=Json.map(Json.parse(new String(file.readFully(),StandardCharsets.UTF_8))); List<Object> layouts=Json.list(stored.get("layouts"));
            if(layouts==null) incomplete=true; else for(Object item:layouts) try { CustomKeyboardLayout layout=CustomKeyboardLayout.decode(item); if(layout.safeDraft() && library.layouts.size()<MAX_LAYOUTS) library.layouts.add(layout); else incomplete=true; } catch(IllegalArgumentException damaged) { incomplete=true; }
            if(stored.get("active")!=null) try { library.active=CustomKeyboardLayout.decode(stored.get("active")).validated(); } catch(IllegalArgumentException damaged) { incomplete=true; /* the standard layout is used */ }
        } catch(IOException | IllegalArgumentException unreadable) { incomplete=true; }
        return library;
    }
    /** Null when no own layout is in use or its copy is damaged; the standard keys then appear. */
    CustomKeyboardLayout active() { return new KeyboardSettings(context).customLayoutRevision()==null?null:load().active; }
    synchronized void save(CustomKeyboardLayout draft) throws IOException {
        if(!draft.safeDraft()) throw new IOException("布局超出允许的行数、键数或尺寸。"); Library library=load(); int at=-1;
        for(int i=0;i<library.layouts.size();i++) if(library.layouts.get(i).id.equals(draft.id)) at=i;
        if(at>=0) library.layouts.set(at,draft.copy()); else { if(library.layouts.size()>=MAX_LAYOUTS) throw new IOException("最多保存 64 套布局，请先删除不用的。"); library.layouts.add(draft.copy()); }
        write(library);
    }
    synchronized void apply(CustomKeyboardLayout layout) throws IOException {
        Library library=load(); library.active=layout.copy().validated(); write(library); new KeyboardSettings(context).useCustomLayout(java.util.UUID.randomUUID().toString());
    }
    /** Deleting the layout in use brings the standard keys back. */
    synchronized void remove(String id) throws IOException {
        Library library=load(); library.layouts.removeIf(layout -> layout.id.equals(id));
        if(library.active!=null && library.active.id.equals(id)) { library.active=null; if(new KeyboardSettings(context).customLayoutRevision()!=null) new KeyboardSettings(context).setLayout("qwerty"); }
        write(library);
    }
    /** What could not be read is set aside before a save replaces it; without that copy nothing is saved. */
    static void setAside(File file) throws IOException {
        try { if(file.isFile()) java.nio.file.Files.copy(file.toPath(),new File(file.getParentFile(),file.getName()+".unreadable-"+System.currentTimeMillis()).toPath()); }
        catch(IOException error) { throw new IOException("旧文件没有备份成功，这次没有保存。",error); }
    }
    private void write(Library library) throws IOException {
        Map<String,Object> value=new LinkedHashMap<>(); List<Object> layouts=new ArrayList<>(); for(CustomKeyboardLayout layout:library.layouts) layouts.add(layout.encode());
        value.put("layouts",layouts); if(library.active!=null) value.put("active",library.active.encode());
        byte[] data=Json.write(value).getBytes(StandardCharsets.UTF_8); if(data.length>MAX_BYTES) throw new IOException("布局太多，请先删除不用的。");
        if(incomplete) { setAside(file.getBaseFile()); incomplete=false; }
        FileOutputStream out=file.startWrite(); try { out.write(data); file.finishWrite(out); } catch(IOException error) { file.failWrite(out); throw error; }
    }
}
