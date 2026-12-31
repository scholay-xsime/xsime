package org.scholay.rimes.android;

import android.content.Context;
import android.system.Os;
import android.util.AtomicFile;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Collections;
import java.util.HashSet;
import java.util.List;
import java.util.UUID;
import org.json.JSONArray;
import org.json.JSONObject;
import org.scholay.rimes.core.BufferSession;

/**
 * 胶囊 › 笔记: texts the user keeps to use again. They stay on this phone, in the app's private directory that
 * Android leaves out of backups and transfers, beside the clipboard records. Nothing here is synced or sent anywhere.
 * The keyboard and the app run in one process and share this file.
 */
final class CapsuleNotes {
    static final int MAX_NOTES=200,MAX_TEXT=BufferSession.MAX_CHARACTERS,MAX_TITLE=80;
    /** The largest file that the caps allow, with room for JSON's escapes. */
    private static final int MAX_FILE=24*1024*1024;
    private static final Object LOCK=new Object();

    static final class Note {
        final String id,title,text; final long created,updated;
        Note(String id,String title,String text,long created,long updated) { this.id=id; this.title=title==null?"":title; this.text=text; this.created=created; this.updated=updated; }
        /** What a list shows first: the title, or without one the first line that says something. */
        String heading() {
            if(!title.isEmpty()) return title;
            for(String line:text.split("\n",-1)) { String said=line.trim(); if(!said.isEmpty()) return said.length()>MAX_TITLE?said.substring(0,MAX_TITLE):said; }
            return "";
        }
        /** One line of what follows the heading, or nothing. */
        String preview() {
            String whole=text.trim(),first=heading();
            String rest=title.isEmpty() && whole.startsWith(first)?whole.substring(first.length()):whole;
            rest=rest.trim().replace('\n',' '); return rest.length()>120?rest.substring(0,120)+"…":rest;
        }
    }
    enum Result { SAVED,FULL,INVALID,UNAVAILABLE }

    private final File directory,file;
    CapsuleNotes(Context context) {
        File base=context.getNoBackupFilesDir();
        try { base=base.getCanonicalFile(); } catch(IOException unavailable) { /* saving fails closed below */ }
        directory=new File(base,"capsule-notes"); file=new File(directory,"notes-v1.json");
    }

    /** The notes, the one changed last first. A missing or damaged file is no notes. */
    List<Note> load() { synchronized(LOCK) { return Collections.unmodifiableList(read()); } }
    /** Keeps a text. A text that is kept already, with the same title, moves to the front and is not kept twice. */
    Result add(String title,String text,long now) {
        String name=title(title); if(!valid(text) || name==null) return Result.INVALID;
        synchronized(LOCK) {
            List<Note> notes=read(); Note same=null;
            for(Note note:notes) if(note.text.equals(text) && note.title.equals(name)) same=note;
            if(same!=null) notes.remove(same); else if(notes.size()>=MAX_NOTES) return Result.FULL;
            notes.add(0,same!=null?new Note(same.id,name,text,same.created,now):new Note(UUID.randomUUID().toString(),name,text,now,now));
            return write(notes);
        }
    }
    /** Changes a note that is still there. A null title leaves the title as it is. */
    Result update(String id,String title,String text,long now) {
        if(!valid(text) || title!=null && title(title)==null) return Result.INVALID;
        synchronized(LOCK) {
            List<Note> notes=read();
            for(int i=0;i<notes.size();i++) if(notes.get(i).id.equals(id)) {
                Note old=notes.remove(i); notes.add(0,new Note(old.id,title==null?old.title:title(title),text,old.created,now)); return write(notes);
            }
            return Result.INVALID;
        }
    }
    Result remove(String id) { synchronized(LOCK) { List<Note> notes=read(); return notes.removeIf(note -> note.id.equals(id))?write(notes):Result.SAVED; } }

    static boolean valid(String text) { return text!=null && !text.trim().isEmpty() && text.length()<=MAX_TEXT && text.indexOf('\0')<0; }
    /** A title on one line, or null when it is too long. */
    private static String title(String title) { String name=title==null?"":title.replace('\n',' ').trim(); return name.length()>MAX_TITLE || name.indexOf('\0')>=0?null:name; }

    private List<Note> read() {
        List<Note> notes=new ArrayList<>();
        try {
            // openRead restores AtomicFile's backup before the payload is looked at.
            if(!safe() || !new AtomicFile(file).getBaseFile().exists() && !new File(file.getPath()+".bak").exists()) return notes;
            JSONObject archive=new JSONObject(new String(readLimited(),StandardCharsets.UTF_8));
            if(archive.getInt("version")!=1) return notes;
            JSONArray values=archive.getJSONArray("notes"); if(values.length()>MAX_NOTES) return notes;
            HashSet<String> ids=new HashSet<>();
            for(int i=0;i<values.length();i++) {
                JSONObject value=values.getJSONObject(i); String id=value.getString("id"),text=value.getString("text"),name=title(value.optString("title",""));
                if(!uuid(id) || !ids.add(id) || !valid(text) || name==null) return new ArrayList<>();
                notes.add(new Note(id,name,text,value.getLong("created"),value.getLong("updated")));
            }
            return notes;
        } catch(Exception damaged) { return new ArrayList<>(); }
    }
    private Result write(List<Note> notes) {
        AtomicFile atomic=new AtomicFile(file); FileOutputStream output=null;
        try {
            if(!safe() || !directory.isDirectory() && !directory.mkdirs()) return Result.UNAVAILABLE;
            Os.chmod(directory.getAbsolutePath(),0700);
            JSONArray values=new JSONArray();
            for(Note note:notes) values.put(new JSONObject().put("id",note.id).put("title",note.title).put("text",note.text).put("created",note.created).put("updated",note.updated));
            byte[] data=new JSONObject().put("version",1).put("notes",values).toString().getBytes(StandardCharsets.UTF_8);
            output=atomic.startWrite(); Os.fchmod(output.getFD(),0600); output.write(data); atomic.finishWrite(output); return Result.SAVED;
        } catch(Exception failure) { if(output!=null) atomic.failWrite(output); return Result.UNAVAILABLE; }
    }
    private boolean safe() throws IOException {
        if(!directory.getCanonicalFile().equals(directory.getAbsoluteFile())) return false;
        for(String suffix:new String[]{"",".bak",".new"}) { File path=new File(file.getPath()+suffix); if(!path.getCanonicalFile().equals(path.getAbsoluteFile())) return false; }
        return true;
    }
    private byte[] readLimited() throws IOException {
        try(java.io.FileInputStream input=new AtomicFile(file).openRead(); java.io.ByteArrayOutputStream output=new java.io.ByteArrayOutputStream()) {
            byte[] chunk=new byte[16384]; int count;
            while((count=input.read(chunk))!=-1) { if(output.size()+count>MAX_FILE) throw new IOException("The notes are too large"); output.write(chunk,0,count); }
            return output.toByteArray();
        }
    }
    private static boolean uuid(String id) { try { return UUID.fromString(id).toString().equals(id); } catch(RuntimeException invalid) { return false; } }
}
