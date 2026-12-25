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
import org.scholay.rimes.core.ChordDraft;
import org.scholay.rimes.core.ChordProfile;
import org.scholay.rimes.core.Json;

/** Own chord maps in one private file. Which one is in use is a keyboard preference, see KeyboardSettings.chordProfile(). */
final class ChordProfileStore {
    private static final int MAX_PROFILES=128,MAX_BYTES=16<<20;
    private final AtomicFile file; private boolean incomplete;
    ChordProfileStore(Context context) { file=new AtomicFile(new File(context.getFilesDir(),"chord-profiles-v1.json")); }
    private List<Object> stored() {
        incomplete=false;
        try {
            if(!file.getBaseFile().isFile()) return new ArrayList<>(); if(file.getBaseFile().length()>MAX_BYTES) { incomplete=true; return new ArrayList<>(); }
            List<Object> stored=Json.list(Json.map(Json.parse(new String(file.readFully(),StandardCharsets.UTF_8))).get("profiles")); if(stored!=null) return stored; incomplete=true; return new ArrayList<>();
        } catch(IOException | IllegalArgumentException unreadable) { incomplete=true; return new ArrayList<>(); }
    }
    synchronized List<ChordDraft> load() {
        List<ChordDraft> all=new ArrayList<>();
        for(Object item:stored()) try { ChordDraft draft=ChordDraft.decode(item); draft.validated(); all.add(draft); } catch(IllegalArgumentException damaged) { incomplete=true; /* the others stay usable */ }
        return all;
    }
    /** The built-in map when the chosen one no longer exists. Only the chosen one is checked: the keyboard waits for it. */
    synchronized ChordProfile profile(String id) {
        if(id!=null) for(Object item:stored()) try { if(id.equals(Json.map(item).get("id"))) return ChordDraft.decode(item).validated(); } catch(IllegalArgumentException damaged) { /* the built-in map is used */ }
        return ChordProfile.builtIn();
    }
    synchronized void save(ChordDraft draft) throws IOException {
        draft.validated(); List<ChordDraft> all=load(); int at=-1; for(int i=0;i<all.size();i++) if(all.get(i).id.equals(draft.id)) at=i;
        if(at>=0) all.set(at,draft.copy()); else { if(all.size()>=MAX_PROFILES) throw new IOException("最多保存 128 套并击方案，请先删除不用的。"); all.add(draft.copy()); } write(all);
    }
    synchronized void remove(String id) throws IOException { List<ChordDraft> all=load(); all.removeIf(draft -> draft.id.equals(id)); write(all); }
    private void write(List<ChordDraft> all) throws IOException {
        List<Object> profiles=new ArrayList<>(); for(ChordDraft draft:all) profiles.add(draft.encode()); Map<String,Object> value=new LinkedHashMap<>(); value.put("profiles",profiles);
        byte[] data=Json.write(value).getBytes(StandardCharsets.UTF_8); if(data.length>MAX_BYTES) throw new IOException("并击方案太多，请先删除不用的。");
        if(incomplete) { KeyboardLayoutStore.setAside(file.getBaseFile()); incomplete=false; }
        FileOutputStream out=file.startWrite(); try { out.write(data); file.finishWrite(out); } catch(IOException error) { file.failWrite(out); throw error; }
    }
}
