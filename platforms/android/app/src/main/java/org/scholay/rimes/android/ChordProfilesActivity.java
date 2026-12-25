package org.scholay.rimes.android;

import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.text.InputType;
import android.widget.EditText;
import android.widget.LinearLayout;
import java.nio.file.Files;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.scholay.rimes.core.ChordDraft;
import org.scholay.rimes.core.Json;

/** Chord maps: choose, copy, edit, import and export. Files are the iPhone's. */
public final class ChordProfilesActivity extends SettingsActivity {
    private static final int IMPORT=1,EXPORT=2,SHOWN=60;
    private final ExecutorService files=Executors.newSingleThreadExecutor();
    private ChordProfileStore store; private KeyboardSettings settings; private ChordDraft draft; private String saved,exported,search=""; private boolean busy;
    @Override public void onCreate(Bundle state) {
        super.onCreate(state); store=new ChordProfileStore(this); settings=new KeyboardSettings(this); onBack(this::goBack);
        getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        // A large map exceeds what a saved state may hold; rotation keeps the object itself.
        Object kept=getLastNonConfigurationInstance(); if(kept instanceof Object[]) { draft=(ChordDraft)((Object[])kept)[0]; saved=(String)((Object[])kept)[1]; search=(String)((Object[])kept)[2]; exported=(String)((Object[])kept)[3]; }
        render(0);
    }
    @Override public Object onRetainNonConfigurationInstance() { return new Object[]{draft,saved,search,exported}; }
    @Override protected void onDestroy() { files.shutdown(); super.onDestroy(); }
    // API 33+ uses the native dispatcher registered by onBack; this hook serves API 26–32.
    @android.annotation.SuppressLint("GestureBackNavigation") @Override public void onBackPressed() { goBack(); }
    private void goBack() {
        if(draft==null) finish(); else if(!Json.write(draft.encode()).equals(saved)) confirm(t("不保存这次修改？","Discard these changes?"),t("还没有保存的修改会丢失。","Changes you have not saved are lost."),t("不保存","Discard"),this::close); else close();
    }
    private void close() { draft=null; search=""; render(0); }
    private void render() { render(currentScroll==null?0:currentScroll.getScrollY()); }
    private void render(int scroll) {
        beginPage(draft==null?"settings.page.chordProfiles":"settings.page.chordEditor"); backRow(draft==null?t("滑动并击","Slide chords"):t("并击方案","Chord maps"),this::goBack);
        if(draft==null) list(); else edit(); showPage(null,scroll);
    }
    private void open(ChordDraft value,boolean stored) { draft=value.copy(); saved=stored?Json.write(value.encode()):null; search=""; render(0); }
    private void list() {
        heading(t("并击方案","Chord maps"),false); String selected=settings.chordProfile(); java.util.List<ChordDraft> all=store.load(); boolean known=false; for(ChordDraft item:all) known|=item.id.equals(selected);
        LinearLayout use=group(t("正在使用","In use")); choice(use,t("默认并击","Default chords"),null,"chords.use.builtin",!known,() -> { settings.useChordProfile(null); render(); });
        for(ChordDraft item:all) choice(use,item.name,null,"chords.use."+item.id,item.id.equals(selected),() -> { settings.useChordProfile(item.id); render(); });
        if(!all.isEmpty()) { LinearLayout mine=group(t("编辑","Edit")); for(ChordDraft item:all) row(mine,null,item.name,null,String.valueOf(item.mappings.size()),"chords.edit."+item.id,() -> open(item,true)); }
        LinearLayout add=group(); row(add,KeyboardIcon.PLUS,t("复制默认并击再修改","Copy the default and change it"),null,null,"chords.copy",() -> open(ChordDraft.fromBuiltIn(t("我的并击","My chords")),false));
        row(add,KeyboardIcon.PLUS,busy?t("正在检查文件…","Checking the file…"):t("从文件导入","Import a file"),t("iPhone 导出的并击方案","A chord map exported on the iPhone"),null,"chords.import",busy?null:() -> chooseDocument(IMPORT));
    }
    private EditText code(LinearLayout group,String label,String value,String tag,java.util.function.Consumer<String> change) {
        EditText field=aiField(group,label,value,tag,false); field.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD|InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS); watch(field,change); return field;
    }
    private static String clean(String value) { return value.trim().toLowerCase(java.util.Locale.ROOT); }
    private void edit() {
        heading(t("编辑并击方案","Edit chord map"),false); LinearLayout basics=group(); EditText name=aiField(basics,t("名称","Name"),draft.name,"chord.name",false); watch(name,value -> draft.name=value);
        code(basics,t("左手的键","Keys of the left hand"),draft.left,"chord.left",value -> draft.left=clean(value)); code(basics,t("右手的键","Keys of the right hand"),draft.right,"chord.right",value -> draft.right=clean(value));
        LinearLayout output=group(t("输出","Output"));
        segments(output,new String[]{"fullPinyin","ziranma"},new String[]{t("全拼","Full Pinyin"),t("自然码","Natural Code")},draft.fullPinyin?"fullPinyin":"ziranma","chord.encoding.",id -> { draft.fullPinyin=id.equals("fullPinyin"); render(); });
        if(draft.fullPinyin) segments(output,new String[]{"kind","batch"},new String[]{t("音节后断开","Break after syllables"),t("每次并击后断开","Break after every chord")},draft.everyBatch?"batch":"kind","chord.boundary.",id -> { draft.everyBatch=id.equals("batch"); render(); });
        button(content,t("保存并使用","Save and use"),"chord.apply",true,() -> attempt(() -> { store.save(draft); settings.useChordProfile(draft.id); saved=Json.write(draft.encode()); close(); message(t("已在使用","Now in use")); }));
        button(content,t("只保存","Save only"),"chord.save",false,() -> attempt(() -> { store.save(draft); saved=Json.write(draft.encode()); if(draft.id.equals(settings.chordProfile())) settings.useChordProfile(draft.id); message(t("已保存","Saved")); }));
        button(content,t("另存为副本","Save a copy"),"chord.duplicate",false,() -> attempt(() -> { ChordDraft copy=draft.copy(); copy.id=UUID.randomUUID().toString(); copy.name=draft.name+t(" 副本"," copy"); store.save(copy); open(copy,true); }));
        button(content,t("导出文件","Export a file"),"chord.export",false,() -> attempt(() -> { exported=draft.export(); createDocument(EXPORT,draft.name); }));
        if(saved!=null) button(content,t("删除这套方案","Delete this map"),"chord.delete",false,() -> confirm(t("删除“","Delete “")+draft.name+t("”？","”?"),t("删除后无法恢复。正在使用时会换回默认并击。","This cannot be undone. If it is in use, the default chords come back."),t("删除","Delete"),() -> attempt(() -> {
            if(draft.id.equals(settings.chordProfile())) settings.useChordProfile(null); store.remove(draft.id); close();
        })));
        LinearLayout table=group(t("映射 · ","Mappings · ")+draft.mappings.size()); EditText find=code(table,t("查找键或拼音","Find keys or Pinyin"),search,"chord.search",value -> {});
        find.setOnEditorActionListener((view,action,event) -> { search=clean(find.getText().toString()); render(); return true; });
        LinearLayout line=new LinearLayout(this); table.addView(line); tool(line,t("查找","Find"),"chord.find",true,() -> { search=clean(find.getText().toString()); render(); }); tool(line,t("添加映射","Add a mapping"),"chord.add",true,() -> mapping(null));
        int shown=0,found=0; for(ChordDraft.Mapping mapping:draft.mappings) {
            if(!mapping.keys.contains(search) && !mapping.output.contains(search)) continue; found++; if(shown>=SHOWN) continue; shown++;
            row(table,null,mapping.keys.toUpperCase(java.util.Locale.ROOT)+"  →  "+mapping.output,null,mapping.fragment?t("片段","Fragment"):null,"chord.mapping."+mapping.keys,() -> mapping(mapping));
        }
        if(found>shown) paragraph(table,t("还有 "+(found-shown)+" 条，用上面的查找来找。",(found-shown)+" more. Use the search above."));
    }
    private void mapping(ChordDraft.Mapping existing) {
        LinearLayout form=column(); form.setPadding(dp(8),dp(8),dp(8),0); EditText keys=code(form,t("键，例如 dvi","Keys, for example dvi"),existing==null?"":existing.keys,"chord.keys",value -> {}),output=code(form,t("拼音，例如 ni","Pinyin, for example ni"),existing==null?"":existing.output,"chord.output",value -> {});
        boolean[] fragment={existing!=null && existing.fragment}; toggle(form,t("只是音节的一部分","Only a part of a syllable"),"chord.fragment",fragment[0],value -> fragment[0]=value);
        android.app.AlertDialog.Builder dialog=new android.app.AlertDialog.Builder(this).setTitle(existing==null?t("添加映射","Add a mapping"):t("修改映射","Change the mapping")).setView(form).setNegativeButton(t("取消","Cancel"),null)
            .setPositiveButton(t("好","OK"),(view,which) -> attempt(() -> {
                ChordDraft.Mapping next=new ChordDraft.Mapping(clean(keys.getText().toString()),clean(output.getText().toString()),fragment[0]); ChordDraft test=draft.copy();
                if(existing==null) test.mappings.add(0,next); else test.mappings.set(draft.mappings.indexOf(existing),next); test.validated(); draft=test; render();
            }));
        if(existing!=null) dialog.setNeutralButton(t("删除","Delete"),(view,which) -> { draft.mappings.remove(existing); render(); });
        dialog.show();
    }
    @Override protected void onActivityResult(int request,int result,Intent data) {
        super.onActivityResult(request,result,data); if(result!=RESULT_OK || data==null || data.getData()==null) return; Uri uri=data.getData();
        if(request==EXPORT) { String value=exported; exported=null; if(value!=null) files.execute(() -> writeDocument(uri,value)); return; }
        busy=true; render(); files.execute(() -> {
            ChordDraft found=null; Exception failure=null; java.io.File copy=null;
            try { copy=copyDocument(uri,ChordDraft.MAX_FILE); found=ChordDraft.imported(Files.readAllBytes(copy.toPath())); } catch(Exception error) { failure=error; } finally { if(copy!=null) copy.delete(); }
            ChordDraft ready=found; Exception error=failure; runOnUiThread(() -> { if(isDestroyed()) return; busy=false; if(error!=null) { render(); attempt(() -> { throw error; }); } else open(ready,false); });
        });
    }
}
