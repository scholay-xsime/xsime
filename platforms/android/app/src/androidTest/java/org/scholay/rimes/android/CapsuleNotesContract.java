package org.scholay.rimes.android;

import android.app.Instrumentation;
import android.content.ContextWrapper;
import android.system.Os;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.util.List;

/** The store of 胶囊 › 笔记 on a directory of its own; the user's notes are not touched. */
final class CapsuleNotesContract {
    private int checks;
    static int run(Instrumentation test) throws Exception {
        File base=new File(test.getTargetContext().getNoBackupFilesDir(),"notes-test-"+java.util.UUID.randomUUID());
        ContextWrapper context=new ContextWrapper(test.getTargetContext()) { @Override public File getNoBackupFilesDir() { return base; } };
        CapsuleNotesContract contract=new CapsuleNotesContract();
        try { contract.store(context,base); return contract.checks; } finally { remove(base); }
    }
    private void store(ContextWrapper context,File base) throws Exception {
        CapsuleNotes store=new CapsuleNotes(context); File file=new File(base,"capsule-notes/notes-v1.json");
        check(store.load().isEmpty() && !file.exists(),"no file is no notes, and reading makes none");
        String verbatim=" 第一行\n中😀\t\"引号\"\\\n ";
        check(store.add(null,verbatim,1000)==CapsuleNotes.Result.SAVED && store.add("  地址\n两行 ","上海市某路 1 号",2000)==CapsuleNotes.Result.SAVED,"two notes are kept");
        List<CapsuleNotes.Note> notes=new CapsuleNotes(context).load();
        check(notes.size()==2 && notes.get(0).title.equals("地址 两行") && notes.get(0).text.equals("上海市某路 1 号") && notes.get(0).created==2000 && notes.get(0).updated==2000,"the newest is first, with a title on one line");
        check(notes.get(1).text.equals(verbatim) && notes.get(1).title.isEmpty() && notes.get(1).created==1000,"a text comes back as it was written");
        check(notes.get(1).heading().equals("第一行") && notes.get(1).preview().startsWith("中😀") && notes.get(0).heading().equals("地址 两行") && notes.get(0).preview().equals("上海市某路 1 号"),"a list shows the title or the first line, and one line of the rest");
        check((Os.stat(file.getAbsolutePath()).st_mode&0777)==0600 && (Os.stat(file.getParent()).st_mode&0777)==0700,"the file and its directory are private");
        check(file.getCanonicalPath().startsWith(context.getNoBackupFilesDir().getCanonicalPath()),"the notes lie in the directory that backups leave out");
        // The same text is not kept twice; it moves to the front.
        String first=notes.get(1).id;
        check(store.add(null,verbatim,3000)==CapsuleNotes.Result.SAVED && store.load().size()==2 && store.load().get(0).id.equals(first) && store.load().get(0).created==1000 && store.load().get(0).updated==3000,"a text kept again moves to the front");
        // Changing: the text, the title or both; the day it was made stays.
        check(store.update(first,null,"改过的字",4000)==CapsuleNotes.Result.SAVED && store.load().get(0).text.equals("改过的字") && store.load().get(0).title.isEmpty() && store.load().get(0).created==1000 && store.load().get(0).updated==4000,"a note is changed and keeps its title and its first day");
        check(store.update(first,"新标题","改过的字",5000)==CapsuleNotes.Result.SAVED && store.load().get(0).title.equals("新标题"),"a title is given");
        check(store.update("00000000-0000-4000-8000-000000000000",null,"x",1)==CapsuleNotes.Result.INVALID && store.load().size()==2,"a note that is gone is not changed");
        // What cannot be a note.
        StringBuilder longText=new StringBuilder(); while(longText.length()<=CapsuleNotes.MAX_TEXT) longText.append("字");
        StringBuilder longTitle=new StringBuilder(); while(longTitle.length()<=CapsuleNotes.MAX_TITLE) longTitle.append("题");
        check(store.add(null,"",1)==CapsuleNotes.Result.INVALID && store.add(null," \n ",1)==CapsuleNotes.Result.INVALID && store.add(null,null,1)==CapsuleNotes.Result.INVALID && store.add(null,"a\0b",1)==CapsuleNotes.Result.INVALID,"an empty text is no note");
        check(store.add(null,longText.toString(),1)==CapsuleNotes.Result.INVALID && store.add(longTitle.toString(),"x",1)==CapsuleNotes.Result.INVALID && store.update(first,null,longText.toString(),1)==CapsuleNotes.Result.INVALID,"a text over the Buffer's limit or a title over 80 characters is refused");
        check(store.add(null,longText.substring(0,CapsuleNotes.MAX_TEXT),6000)==CapsuleNotes.Result.SAVED && store.load().get(0).text.length()==CapsuleNotes.MAX_TEXT && CapsuleNotes.MAX_TEXT==org.scholay.rimes.core.BufferSession.MAX_CHARACTERS,"a text of exactly the Buffer's limit is kept");
        check(store.load().size()==3,"and nothing refused was written");
        // Deleting.
        check(store.remove(store.load().get(0).id)==CapsuleNotes.Result.SAVED && store.load().size()==2 && store.remove("nothing")==CapsuleNotes.Result.SAVED && store.load().size()==2,"a note is deleted; deleting one that is gone changes nothing");
        // An interrupted write: the backup comes back.
        File backup=new File(file.getPath()+".bak"); java.nio.file.Files.copy(file.toPath(),backup.toPath());
        java.nio.file.Files.write(file.toPath(),"{\"version\":1,\"notes\":[{\"id\"".getBytes(StandardCharsets.UTF_8));
        check(store.load().size()==2 && !backup.exists(),"an interrupted write is replaced by the copy from before it");
        // Damage: no notes, no crash, and the next note is kept.
        for(String damage:new String[]{"not json","{\"version\":2,\"notes\":[]}","{\"version\":1}","{\"version\":1,\"notes\":[{\"id\":\"x\",\"text\":\"a\",\"created\":1,\"updated\":1}]}","{\"version\":1,\"notes\":[{\"id\":\"00000000-0000-4000-8000-000000000000\",\"text\":\"\",\"created\":1,\"updated\":1}]}",""}) {
            java.nio.file.Files.write(file.toPath(),damage.getBytes(StandardCharsets.UTF_8)); check(store.load().isEmpty(),"a damaged file is no notes: "+damage);
        }
        check(store.add(null,"又一条",7000)==CapsuleNotes.Result.SAVED && store.load().size()==1,"after damage the next note is kept");
        check(file.delete() && store.load().isEmpty() && store.add(null,"从头",8000)==CapsuleNotes.Result.SAVED && store.load().size()==1,"after the file is lost too");
        // The cap.
        for(int i=1;i<CapsuleNotes.MAX_NOTES;i++) check(store.add(null,"第 "+i+" 条",9000+i)==CapsuleNotes.Result.SAVED,"note "+i+" of the 200");
        check(store.load().size()==CapsuleNotes.MAX_NOTES && store.add(null,"多出来的一条",99999)==CapsuleNotes.Result.FULL && store.load().size()==CapsuleNotes.MAX_NOTES,"the 201st note is refused, and none is dropped for it");
        check(store.add(null,"第 5 条",100000)==CapsuleNotes.Result.SAVED && store.load().get(0).text.equals("第 5 条") && store.load().size()==CapsuleNotes.MAX_NOTES,"a full store still moves a kept text to the front");
        check(store.update(store.load().get(3).id,null,"满了也能改",100001)==CapsuleNotes.Result.SAVED && store.remove(store.load().get(0).id)==CapsuleNotes.Result.SAVED && store.add(null,"腾出来的位置",100002)==CapsuleNotes.Result.SAVED,"a full store can be changed, and has room again after a delete");
        // A link in the place of the file is neither read nor written through.
        File outside=new File(base,"outside"); java.nio.file.Files.write(outside.toPath(),"untouched".getBytes(StandardCharsets.UTF_8));
        check(file.delete(),"remove the file"); Os.symlink(outside.getAbsolutePath(),file.getAbsolutePath());
        check(store.load().isEmpty() && store.add(null,"x",1)==CapsuleNotes.Result.UNAVAILABLE && new String(java.nio.file.Files.readAllBytes(outside.toPath()),StandardCharsets.UTF_8).equals("untouched"),"a link is not followed");
    }
    private void check(boolean value,String message) { checks++; if(!value) throw new AssertionError("Capsule notes: "+message); }
    private static void remove(File file) { File[] children=file.listFiles(); if(children!=null && !java.nio.file.Files.isSymbolicLink(file.toPath())) for(File child:children) remove(child); file.delete(); }
}
