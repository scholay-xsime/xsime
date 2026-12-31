package org.scholay.rimes.android;

import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileDescriptor;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.security.NoSuchAlgorithmException;
import java.util.ArrayList;
import java.util.Collection;
import java.util.Collections;
import java.util.List;
import java.util.Locale;
import java.util.regex.Matcher;
import java.util.regex.Pattern;
import org.json.JSONException;
import org.json.JSONObject;
import org.scholay.xsime.service.ServiceCore;

/**
 * 信箱: texts from the user's own devices, waiting for the user. Nothing in here is ever typed, or
 * copied to the clipboard, unless the user asks for it, and nothing of it is logged.
 *
 * <p>Each text is a file, as on the iPhone. The name says when it came, which message it was, how
 * long it is and whether it has been seen, so counting the new ones reads no file; the first line
 * holds what a list shows. {@link #items()} is only a look at what was last read.
 */
final class DeviceInbox {
    /** One text, without what it says. */
    static final class Item {
        /** Names the message it came as. The same message always gets the same one. */
        final String id;
        final long receivedAt;
        final int bytes;
        /** No list that shows it has been opened yet. */
        final boolean fresh;
        private final String name;
        private Item(String name,Matcher parts) { this.name=name; receivedAt=Long.parseLong(parts.group(1)); id=parts.group(2); bytes=Integer.parseInt(parts.group(3)); fresh=parts.group(4).equals("new"); }
        @Override public boolean equals(Object other) { return other instanceof Item && ((Item)other).name.equals(name); }
        @Override public int hashCode() { return name.hashCode(); }
    }
    /** What a list shows of a text. */
    static final class Preview {
        final String title,deviceName,excerpt; final int characters;
        private Preview(JSONObject json) { title=json.optString("title"); deviceName=json.optString("deviceName"); excerpt=json.optString("excerpt"); characters=json.optInt("characters"); }
    }

    /** A text is at most this long: the envelope it comes in holds no more. */
    static final int MAX_TEXT_BYTES=65_536;
    static final int MAX_ITEMS=1_000;
    private static final long MAX_BYTES=32L*1024*1024;
    private static final int MAX_HEAD_BYTES=4_096,MAX_TITLE_BYTES=200,MAX_EXCERPT_BYTES=400;
    private static final String PART=".part";
    private static final Pattern NAME=Pattern.compile("(\\d{13})-([0-9a-f]{32})-(\\d{1,6})\\.(new|seen)");

    private final File folder;
    private final int maxItems;
    private final Runnable changed;
    private volatile List<Item> known=Collections.emptyList();
    private volatile boolean read;

    /** @param changed called on the thread that changed something, once it is in {@link #items()}. */
    DeviceInbox(File folder,Runnable changed) { this(folder,MAX_ITEMS,changed); }
    DeviceInbox(File folder,int maxItems,Runnable changed) { this.folder=folder; this.maxItems=maxItems; this.changed=changed; }

    // Looking

    /** Every text there is, the last received first, as far as {@link #reload} has read them. */
    List<Item> items() { return known; }
    /** Whether {@link #items()} is what there is, and not only what is known before the first look. */
    boolean isRead() { return read; }
    int unread() { int count=0; for(Item item:known) if(item.fresh) count++; return count; }
    /** No further text is taken in until some are deleted. What is sent meanwhile waits at the service. */
    boolean isFull() { return full(known); }
    private boolean full(List<Item> items) { long bytes=0; for(Item item:items) bytes+=item.bytes; return items.size()>=maxItems || bytes+MAX_TEXT_BYTES>MAX_BYTES; }
    Item find(String id) { for(Item item:known) if(item.id.equals(id)) return item; return null; }

    /** Reads the names of the files. Not for the main thread. */
    synchronized void reload() { refresh(); }
    private void refresh() {
        List<Item> next=list(); boolean same=next.equals(known);
        known=next; read=true; if(!same) changed.run();
    }
    private List<Item> list() {
        String[] names=own()?folder.list():null; if(names==null) return Collections.emptyList();
        List<Item> items=new ArrayList<>();
        for(String name:names) { Matcher parts=NAME.matcher(name); if(parts.matches()) items.add(new Item(name,parts)); }
        items.sort((a,b) -> b.name.compareTo(a.name)); return Collections.unmodifiableList(items);
    }

    /** Null when it cannot be read. Only its beginning is. */
    Preview preview(Item item) {
        try { byte[] start=read(item,MAX_HEAD_BYTES); int end=line(start); return end<0?null:new Preview(new JSONObject(new String(start,0,end,StandardCharsets.UTF_8))); }
        catch(IOException | JSONException damaged) { return null; }
    }
    /** Null when it cannot be read. */
    String text(Item item) {
        try {
            byte[] all=read(item,MAX_HEAD_BYTES+MAX_TEXT_BYTES); int end=line(all); if(end<0 || all.length-end-1!=item.bytes) return null;
            return StandardCharsets.UTF_8.newDecoder().decode(ByteBuffer.wrap(all,end+1,all.length-end-1)).toString();
        } catch(IOException damaged) { return null; }
    }
    private static int line(byte[] bytes) { for(int i=0;i<bytes.length;i++) if(bytes[i]=='\n') return i; return -1; }
    private byte[] read(Item item,int limit) throws IOException {
        if(!own()) throw new IOException();
        File file=new File(folder,item.name);
        // It may have been marked as seen since this list was made.
        if(!file.exists()) file=new File(folder,named(item,true));
        FileDescriptor open;
        try { open=Os.open(file.getPath(),OsConstants.O_RDONLY|OsConstants.O_NOFOLLOW,0); } catch(ErrnoException gone) { throw new IOException(gone); }
        try(InputStream input=new FileInputStream(open)) {
            ByteArrayOutputStream output=new ByteArrayOutputStream(); byte[] block=new byte[8192]; int count;
            while(output.size()<limit && (count=input.read(block,0,Math.min(block.length,limit-output.size())))!=-1) output.write(block,0,count);
            return output.toByteArray();
        } finally { try { Os.close(open); } catch(ErrnoException closed) { /* it was read only */ } }
    }

    // Changing. None of it is for the main thread.

    /** Takes a text in, as the service core hands it over. It is on disk once this answers ACCEPTED. */
    synchronized int receive(String json) {
        try {
            JSONObject text=new JSONObject(json); String id=id(text.getString("id")),value=text.getString("text"); byte[] bytes=value.getBytes(StandardCharsets.UTF_8);
            if(bytes.length>MAX_TEXT_BYTES) return ServiceCore.Host.TOO_LARGE;
            List<Item> items=list();
            // The same message again: this process ended before it could tell the service that it has it.
            for(Item item:items) if(item.id.equals(id)) return ServiceCore.Host.ACCEPTED;
            if(full(items)) return ServiceCore.Host.LATER;
            byte[] head=new JSONObject().put("title",line(text.optString("title"),MAX_TITLE_BYTES)).put("deviceName",line(text.optString("deviceName"),MAX_TITLE_BYTES)).put("platform",text.optString("platform"))
                    .put("sentAt",text.optDouble("sentAt",0)).put("characters",value.codePointCount(0,value.length())).put("excerpt",line(value,MAX_EXCERPT_BYTES)).toString().getBytes(StandardCharsets.UTF_8);
            if(head.length>=MAX_HEAD_BYTES) return ServiceCore.Host.TOO_LARGE;
            write(String.format(Locale.ROOT,"%013d-%s-%d.new",Math.max(0,System.currentTimeMillis()),id,bytes.length),head,bytes);
        } catch(JSONException | IOException | ErrnoException | RuntimeException unwritten) { return ServiceCore.Host.LATER; }
        refresh(); return ServiceCore.Host.ACCEPTED;
    }
    private void write(String name,byte[] head,byte[] text) throws IOException, ErrnoException {
        if(!folder.isDirectory() && !folder.mkdirs() || !own()) throw new IOException();
        Os.chmod(folder.getPath(),0700);
        // What was being written when the process ended.
        File[] left=folder.listFiles((parent,file) -> file.endsWith(PART)); if(left!=null) for(File file:left) file.delete();
        File part=new File(folder,name+PART); boolean written=false;
        try(FileOutputStream output=new FileOutputStream(part)) { Os.fchmod(output.getFD(),0600); output.write(head); output.write('\n'); output.write(text); output.getFD().sync(); written=true; }
        finally { if(!written) part.delete(); }
        try { Os.rename(part.getPath(),new File(folder,name).getPath()); } catch(ErrnoException failed) { part.delete(); throw failed; }
        // The service deletes its copy next, so the name has to be on disk as well.
        FileDescriptor parent=Os.open(folder.getPath(),OsConstants.O_RDONLY,0);
        try { Os.fsync(parent); } finally { Os.close(parent); }
    }
    /** The user has opened a list that shows these. */
    synchronized void markSeen(Collection<Item> items) { for(Item item:items) if(item.fresh) new File(folder,item.name).renameTo(new File(folder,named(item,true))); refresh(); }
    /** False when one of them is still there. */
    synchronized boolean remove(Collection<Item> items) {
        if(own()) for(Item item:items) { new File(folder,item.name).delete(); new File(folder,named(item,true)).delete(); }
        refresh(); for(Item item:items) if(find(item.id)!=null) return false; return true;
    }
    private static String named(Item item,boolean seen) { return item.name.substring(0,item.name.lastIndexOf('.'))+(seen?".seen":".new"); }
    /** Never follows a link out of the app's own files. */
    private boolean own() { try { return folder.isDirectory() && folder.getCanonicalFile().equals(new File(folder.getParentFile().getCanonicalFile(),folder.getName())); } catch(IOException unknown) { return false; } }

    static String id(String message) {
        try {
            byte[] hash=MessageDigest.getInstance("SHA-256").digest(message.getBytes(StandardCharsets.UTF_8)); StringBuilder text=new StringBuilder();
            for(int i=0;i<16;i++) text.append(String.format(Locale.ROOT,"%02x",hash[i])); return text.toString();
        } catch(NoSuchAlgorithmException impossible) { throw new IllegalStateException(impossible); }
    }
    /** One line for a list: no line breaks, nothing invisible that would turn the text around, and not too long. */
    static String line(String text,int maxBytes) {
        StringBuilder line=new StringBuilder(); int bytes=0; boolean gap=false;
        for(int at=0;at<text.length();) {
            int code=text.codePointAt(at); at+=Character.charCount(code);
            if(Character.isWhitespace(code) || Character.isSpaceChar(code)) { gap=line.length()>0; continue; }
            if(Character.isISOControl(code) || code>=0xD800 && code<=0xDFFF || code==0x061C || code==0x200E || code==0x200F || code>=0x202A && code<=0x202E || code>=0x2066 && code<=0x2069) continue;
            int size=(code<0x80?1:code<0x800?2:code<0x10000?3:4)+(gap?1:0);
            if(bytes+size>maxBytes-3) return line.append('…').toString();
            if(gap) line.append(' '); gap=false; line.appendCodePoint(code); bytes+=size;
        }
        return line.toString();
    }
}
