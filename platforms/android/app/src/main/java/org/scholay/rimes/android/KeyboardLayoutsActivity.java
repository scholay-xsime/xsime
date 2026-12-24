package org.scholay.rimes.android;

import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.text.Editable;
import android.text.TextWatcher;
import android.view.Gravity;
import android.view.View;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.SeekBar;
import android.widget.TextView;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.nio.charset.StandardCharsets;
import java.util.List;
import java.util.UUID;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.scholay.rimes.core.CustomKeyboardLayout;
import org.scholay.rimes.core.Json;
import org.scholay.rimes.core.LayoutEditor;
import org.scholay.rimes.core.LayoutImport;

/** Own arrangements of the 26-key keyboard: templates, drafts, import and export. Files are the iPhone's. */
public final class KeyboardLayoutsActivity extends SettingsActivity {
    private static final int IMPORT=1,EXPORT=2;
    private static final CustomKeyboardLayout.Action[] FUNCTIONS={CustomKeyboardLayout.Action.SPACE,CustomKeyboardLayout.Action.BACKSPACE,CustomKeyboardLayout.Action.ENTER,CustomKeyboardLayout.Action.SHIFT,
            CustomKeyboardLayout.Action.NUMBERS,CustomKeyboardLayout.Action.LANGUAGE,CustomKeyboardLayout.Action.EMOJI,CustomKeyboardLayout.Action.BUFFER};
    private final ExecutorService files=Executors.newSingleThreadExecutor();
    private KeyboardLayoutStore store; private LayoutEditor editor; private LayoutImport review; private boolean functions,busy; private String saved,exported;
    @Override public void onCreate(Bundle state) {
        super.onCreate(state); getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        if(android.os.Build.VERSION.SDK_INT>=33) getOnBackInvokedDispatcher().registerOnBackInvokedCallback(android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT,this::goBack);
        store=new KeyboardLayoutStore(this);
        if(state!=null && state.getString("draft")!=null) {
            editor=new LayoutEditor(CustomKeyboardLayout.decode(Json.parse(state.getString("original")))); editor.draft=CustomKeyboardLayout.decode(Json.parse(state.getString("draft")));
            editor.selected=state.getString("selected"); saved=state.getString("saved"); functions=state.getBoolean("functions");
        }
        exported=state==null?null:state.getString("exported"); render(0);
    }
    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state); state.putString("exported",exported); if(editor==null) return;
        state.putString("original",Json.write(editor.original.encode())); state.putString("draft",Json.write(editor.draft.encode())); state.putString("selected",editor.selected); state.putString("saved",saved); state.putBoolean("functions",functions);
    }
    @Override protected void onDestroy() { files.shutdown(); super.onDestroy(); }
    // API 33+ uses the native dispatcher registered in onCreate; this hook serves API 26–32.
    @android.annotation.SuppressLint("GestureBackNavigation") @Override public void onBackPressed() { goBack(); }
    private void goBack() {
        if(review!=null) { review=null; render(0); }
        else if(editor!=null && !Json.write(editor.save()).equals(saved)) confirm(t("不保存这次修改？","Discard these changes?"),t("还没有保存的修改会丢失。","Changes you have not saved are lost."),t("不保存","Discard"),this::closeEditor);
        else if(editor!=null) closeEditor(); else finish();
    }
    private void closeEditor() { editor=null; render(0); }
    private void render() { render(currentScroll==null?0:currentScroll.getScrollY()); }
    private void render(int scroll) {
        beginPage("settings.page."+(review!=null?"layoutImport":editor!=null?"layoutEditor":"layouts"));
        backRow(editor==null && review==null?t("键盘布局与换肤","Keyboard & appearance"):t("自由排列","Own layouts"),this::goBack);
        if(review!=null) review(); else if(editor!=null) edit(); else list();
        showPage(null,scroll);
    }
    private interface Work { void run() throws Exception; }
    private void attempt(Work work) { try { work.run(); } catch(Exception error) { new android.app.AlertDialog.Builder(this).setMessage(error.getMessage()==null?t("操作未完成","The action did not finish"):error.getMessage()).setPositiveButton(t("好","OK"),null).show(); } }

    private void list() {
        heading(t("自由排列","Own layouts"),false); KeyboardLayoutStore.Library library=store.load(); CustomKeyboardLayout active=store.active();
        LinearLayout current=group(t("正在使用","In use"));
        row(current,KeyboardIcon.KEYBOARD,active==null?t("标准键盘","Standard keyboard"):active.name,null,null,"layouts.current",null);
        if(active!=null) row(current,KeyboardIcon.CLEAR,t("恢复标准 26 键","Use the standard 26 keys"),null,null,"layouts.restore",() -> { new KeyboardSettings(this).setLayout("qwerty"); render(); });
        if(!library.layouts.isEmpty()) {
            LinearLayout mine=group(t("我的布局","My layouts"));
            for(CustomKeyboardLayout layout:library.layouts) {
                boolean used=active!=null && active.id.equals(layout.id),same=used && Json.write(active.encode()).equals(Json.write(layout.encode()));
                View row=row(mine,null,layout.name,null,!used?null:same?t("使用中","In use"):t("有未应用的修改","Changes not applied"),"layouts.mine."+layout.id,() -> open(layout,true));
                row.setOnLongClickListener(v -> { delete(layout,used); return true; });
            }
        }
        LinearLayout templates=group(t("从模板开始","Start from a template")); String[] details={t("熟悉的错行排列","The familiar staggered rows"),t("上下对齐","Aligned columns"),t("左右分开","Two halves")};
        List<CustomKeyboardLayout> all=CustomKeyboardLayout.templates();
        for(int i=0;i<all.size();i++) { CustomKeyboardLayout template=all.get(i); row(templates,null,template.name,details[i],null,"layouts.template."+i,() -> { CustomKeyboardLayout copy=template.copy(); copy.id=UUID.randomUUID().toString(); copy.name=template.name+" · 我的布局"; open(copy,false); }); }
        LinearLayout imported=group(); row(imported,KeyboardIcon.PLUS,busy?t("正在检查文件…","Checking the file…"):t("从文件导入","Import a file"),t("iPhone 导出的布局，或仓鼠的键盘配置","A layout from the iPhone, or a Hamster keyboard"),null,"layouts.import",busy?null:() ->
            startActivityForResult(new Intent(Intent.ACTION_OPEN_DOCUMENT).setType("*/*").addCategory(Intent.CATEGORY_OPENABLE),IMPORT));
    }
    private void delete(CustomKeyboardLayout layout,boolean used) {
        confirm(t("删除“","Delete “")+layout.name+t("”？","”?"),used?t("它正在使用，删除后恢复标准 26 键。","It is in use. The standard 26 keys come back."):t("删除后无法恢复。","This cannot be undone."),t("删除","Delete"),() -> attempt(() -> { store.remove(layout.id); editor=null; render(0); }));
    }
    private void open(CustomKeyboardLayout layout,boolean stored) { editor=new LayoutEditor(layout); saved=stored?Json.write(layout.encode()):null; functions=false; render(0); }

    private void edit() {
        heading(t("编辑布局","Edit layout"),false); CustomKeyboardLayout draft=editor.draft;
        LinearLayout name=group(); EditText field=aiField(name,t("名称","Name"),draft.name,"layout.name",false);
        field.addTextChangedListener(new TextWatcher() {
            @Override public void beforeTextChanged(CharSequence s,int start,int count,int after) {} @Override public void onTextChanged(CharSequence s,int start,int before,int count) {}
            @Override public void afterTextChanged(Editable value) { editor.draft.name=value.toString(); }
        });
        content.addView(space(12)); addPreview();
        LinearLayout tools=new LinearLayout(this); content.addView(tools);
        tool(tools,t("撤销","Undo"),"layout.undo",editor.canUndo(),() -> { editor.undo(); render(); }); tool(tools,t("重做","Redo"),"layout.redo",editor.canRedo(),() -> { editor.redo(); render(); });
        tool(tools,t("重置","Reset"),"layout.reset",true,() -> { editor.reset(); render(); });
        String problem=editor.problem(); if(problem!=null) { TextView warning=text(problem,14,dark()?0xFFFFB454:0xFFB45309,false); warning.setTag("layout.problem"); warning.setPadding(dp(16),dp(4),dp(16),0); content.addView(warning); }
        selectedKey(); keys(); rows(); sizes();
        button(content,t("应用到键盘","Use on the keyboard"),"layout.apply",true,() -> attempt(() -> { draft.validated(); keep(); store.apply(draft); message(t("已应用，下次弹出键盘就能用","In use the next time the keyboard opens")); render(); }));
        button(content,t("只保存草稿","Save the draft only"),"layout.save",false,() -> attempt(() -> { keep(); message(t("草稿已保存，正在用的键盘没有变","Draft saved. The keyboard in use has not changed")); }));
        button(content,t("导出文件","Export a file"),"layout.export",false,() -> attempt(() -> {
            exported=draft.export(); startActivityForResult(new Intent(Intent.ACTION_CREATE_DOCUMENT).setType("application/json").addCategory(Intent.CATEGORY_OPENABLE).putExtra(Intent.EXTRA_TITLE,draft.name.replaceAll("[\\\\/:*?\"<>|]","-")+".json"),EXPORT);
        }));
        for(CustomKeyboardLayout layout:store.load().layouts) if(layout.id.equals(draft.id)) { CustomKeyboardLayout active=store.active(); button(content,t("删除这套布局","Delete this layout"),"layout.delete",false,() -> delete(layout,active!=null && active.id.equals(layout.id))); break; }
    }
    private void keep() throws IOException { store.save(editor.draft); saved=Json.write(editor.save()); }
    private void addPreview() {
        LayoutPreview preview=new LayoutPreview(this,editor.draft,KeyboardTheme.named(new KeyboardSettings(this).getTheme()),editor.selected,new LayoutPreview.Listener() {
            @Override public void select(String id) { editor.selected=id.equals(editor.selected)?null:id; render(); }
            @Override public void swap(String from,String to) { editor.swap(from,to); render(); }
        });
        preview.setTag("layout.preview"); content.addView(preview,new LinearLayout.LayoutParams(-1,-2));
    }
    private View space(int height) { View view=new View(this); view.setLayoutParams(new LinearLayout.LayoutParams(1,dp(height))); return view; }
    private TextView tool(LinearLayout line,String label,String tag,boolean enabled,Runnable action) {
        TextView view=text(label,15,enabled?accent:secondary,false); view.setTag(tag); view.setGravity(Gravity.CENTER); view.setMinHeight(dp(48)); clickable(view,action); view.setEnabled(enabled); view.setAlpha(enabled?1:0.5f);
        line.addView(view,new LinearLayout.LayoutParams(0,-2,1)); return view;
    }
    private void selectedKey() {
        CustomKeyboardLayout.Key key=editor.key(editor.selected); LinearLayout group=group(t("选中的键","Selected key"));
        if(key==null) { paragraph(group,t("点一个键来调整；按住再拖到另一个键上，可以交换。","Tap a key to change it. Hold it and drag it onto another key to swap them.")); return; }
        int[] at=editor.position(key.id); row(group,null,key.empty()?t("空槽位","Empty slot"):key.action==CustomKeyboardLayout.Action.CHARACTER?key.label():title(key.action),t("第 "+(at[0]+1)+" 行，第 "+(at[1]+1)+" 个","Row "+(at[0]+1)+", key "+(at[1]+1)),null,"layout.selected",null);
        slider(group,t("宽度","Width"),"layout.width",2,16,(int)Math.round(key.width*4),value -> new java.text.DecimalFormat("0.##").format(value/4.0)+"×",value -> { CustomKeyboardLayout.Key now=editor.key(editor.selected); if(now!=null) now.width=value/4.0; });
        divider(group); LinearLayout moves=new LinearLayout(this); group.addView(moves);
        tool(moves,"←","layout.left",true,() -> { editor.move(0,-1); render(); }).setContentDescription(t("向左交换","Swap left")); tool(moves,"↑","layout.up",true,() -> { editor.move(-1,0); render(); }).setContentDescription(t("向上交换","Swap up"));
        tool(moves,"↓","layout.down",true,() -> { editor.move(1,0); render(); }).setContentDescription(t("向下交换","Swap down")); tool(moves,"→","layout.right",true,() -> { editor.move(0,1); render(); }).setContentDescription(t("向右交换","Swap right"));
        tool(moves,t("清空","Clear"),"layout.clear",!key.empty(),() -> { editor.assign(CustomKeyboardLayout.Action.CHARACTER,""); render(); });
    }
    private String title(CustomKeyboardLayout.Action action) {
        switch(action) { case SPACE:return t("空格","Space"); case BACKSPACE:return t("删除","Delete"); case ENTER:return t("回车","Return"); case SHIFT:return t("大写","Shift"); case NUMBERS:return t("数字","Numbers"); case LANGUAGE:return t("中英切换","Chinese / English"); case EMOJI:return t("表情","Emoji"); case BUFFER:return t("缓冲区","Buffer"); default:return t("字母","Letter"); }
    }
    private void keys() {
        LinearLayout group=group(t("放入选中的位置","Put into the selected slot"));
        segments(group,new String[]{"letters","functions"},new String[]{t("字母","Letters"),t("功能键","Functions")},functions?"functions":"letters","layout.keys.",id -> { functions=id.equals("functions"); render(); });
        List<String> letters=editor.characters(); int columns=functions?4:7,count=functions?FUNCTIONS.length:letters.size(); LinearLayout line=null;
        for(int i=0;i<count;i++) {
            if(i%columns==0) { line=new LinearLayout(this); line.setPadding(dp(12),0,dp(12),0); group.addView(line); }
            CustomKeyboardLayout.Action action=functions?FUNCTIONS[i]:CustomKeyboardLayout.Action.CHARACTER; String value=functions?"":letters.get(i); boolean placed=editor.placed(action,value);
            TextView view=text(functions?title(action):value.toUpperCase(java.util.Locale.ROOT),functions?13:17,placed?secondary:accent,!placed); view.setGravity(Gravity.CENTER); view.setMinHeight(dp(44)); view.setTag("layout.put."+(functions?action.id:value));
            view.setBackground(shape(placed?background:(accent&0x00FFFFFF)|0x24000000,8)); clickable(view,() -> { if(editor.assign(action,value)) render(); else message(t("先在上面点一个键","Tap a key above first")); });
            LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(0,-2,1); frame.setMargins(dp(3),dp(3),dp(3),dp(3)); line.addView(view,frame);
        }
        while(line!=null && line.getChildCount()<columns) { LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(0,1,1); frame.setMargins(dp(3),0,dp(3),0); line.addView(new View(this),frame); }
        group.addView(space(10));
    }
    private void rows() {
        LinearLayout group=group(t("每行几个键","Keys in each row")); EditText field=aiField(group,t("从上到下，例如 10,9,7,7","From top to bottom, for example 10,9,7,7"),editor.pattern(),"layout.rows",false);
        LinearLayout line=new LinearLayout(this); group.addView(line);
        tool(line,t("调整","Change"),"layout.rows.change",true,() -> repartition(field.getText().toString())); tool(line,t("四行","Four rows"),"layout.rows.four",true,() -> repartition("10,9,7,7")); tool(line,t("五行","Five rows"),"layout.rows.five",true,() -> repartition("7,7,6,6,7"));
    }
    private void repartition(String pattern) { attempt(() -> { editor.repartition(pattern); render(); }); }
    private void sizes() {
        LinearLayout group=group(t("尺寸与间距","Size and spacing")); CustomKeyboardLayout draft=editor.draft; java.util.function.IntFunction<String> plain=String::valueOf;
        slider(group,t("键高","Key height"),"layout.keyHeight",30,72,(int)Math.round(draft.keyHeight),plain,value -> editor.draft.keyHeight=value);
        slider(group,t("键间距","Gap"),"layout.gap",0,12,(int)Math.round(draft.gap),plain,value -> editor.draft.gap=value);
        slider(group,t("左右边距","Side margin"),"layout.padding",0,28,(int)Math.round(draft.padding),plain,value -> editor.draft.padding=value);
        toggle(group,t("左右分区","Split into halves"),"layout.split",draft.split,value -> { editor.record(); editor.draft.split=value; render(); });
        if(draft.split) slider(group,t("中间空开","Middle gap"),"layout.splitGap",0,60,(int)Math.round(draft.splitGap),plain,value -> editor.draft.splitGap=value);
        toggle(group,t("错行排列","Staggered rows"),"layout.stagger",draft.stagger,value -> { editor.record(); editor.draft.stagger=value; render(); });
        row(group,null,t("使用紧凑尺寸","Compact size"),null,null,"layout.compact",() -> { editor.record(); editor.draft.keyHeight=38; editor.draft.gap=4; editor.draft.padding=4; editor.draft.splitGap=10; render(); });
    }
    /** One undo step per drag; the preview follows the finger. */
    private void slider(LinearLayout group,String label,String tag,int low,int high,int value,java.util.function.IntFunction<String> shown,java.util.function.IntConsumer change) {
        divider(group); LinearLayout head=new LinearLayout(this); head.setPadding(dp(16),dp(12),dp(16),0); head.addView(text(label,17,ink,false),new LinearLayout.LayoutParams(0,-2,1)); TextView number=text(shown.apply(value),15,accent,false); head.addView(number); group.addView(head);
        SeekBar bar=new SeekBar(this); bar.setMax(high-low); bar.setProgress(Math.max(0,Math.min(high-low,value-low))); bar.setTag(tag); bar.setContentDescription(label); bar.setProgressTintList(android.content.res.ColorStateList.valueOf(accent)); bar.setThumbTintList(android.content.res.ColorStateList.valueOf(accent));
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            private boolean dragging;
            @Override public void onStartTrackingTouch(SeekBar view) { dragging=true; editor.record(); }
            @Override public void onStopTrackingTouch(SeekBar view) { dragging=false; render(); }
            @Override public void onProgressChanged(SeekBar view,int progress,boolean user) {
                number.setText(shown.apply(low+progress)); if(!user) return; if(!dragging) editor.record(); change.accept(low+progress);
                View old=content.findViewWithTag("layout.preview"); if(old!=null) { int at=content.indexOfChild(old); content.removeViewAt(at); addPreview(); View fresh=content.getChildAt(content.getChildCount()-1); content.removeView(fresh); content.addView(fresh,at); }
            }
        });
        group.addView(bar,new LinearLayout.LayoutParams(-1,dp(48)));
    }

    @Override protected void onActivityResult(int request,int result,Intent data) {
        super.onActivityResult(request,result,data); if(result!=RESULT_OK || data==null || data.getData()==null) return; Uri uri=data.getData();
        if(request==EXPORT) { String value=exported; exported=null; if(value!=null) files.execute(() -> {
            try(OutputStream out=getContentResolver().openOutputStream(uri,"wt")) { if(out==null) throw new IOException(); out.write(value.getBytes(StandardCharsets.UTF_8)); runOnUiThread(() -> message(t("已导出","Exported"))); }
            catch(Exception error) { runOnUiThread(() -> message(t("没有写成，请换个位置再试","Could not write the file. Try another place"))); }
        }); return; }
        if(request!=IMPORT) return; busy=true; render();
        files.execute(() -> {
            File copy=null; LayoutImport found=null; Exception failure=null;
            try {
                String name=null; try(android.database.Cursor cursor=getContentResolver().query(uri,new String[]{OpenableColumns.DISPLAY_NAME},null,null,null)) { if(cursor!=null && cursor.moveToFirst()) name=cursor.getString(0); }
                copy=File.createTempFile("layout-",".import",getCacheDir());
                try(InputStream in=getContentResolver().openInputStream(uri);OutputStream out=new FileOutputStream(copy)) {
                    if(in==null) throw new IOException(t("打不开这个文件","This file cannot be opened")); byte[] block=new byte[32768]; long size=0; int n;
                    while((n=in.read(block))!=-1) { if((size+=n)>LayoutImport.MAX_ARCHIVE) throw new IOException("ZIP 超过 64 MB。"); out.write(block,0,n); }
                }
                found=LayoutImport.inspect(copy,name==null?"":name);
            } catch(Exception error) { failure=error; } finally { if(copy!=null) copy.delete(); }
            LayoutImport ready=found; Exception error=failure;
            runOnUiThread(() -> { if(isDestroyed()) return; busy=false; review=ready; render(0); if(error!=null) attempt(() -> { throw error; }); });
        });
    }
    private void review() {
        heading(t("导入布局","Import layouts"),false);
        for(CustomKeyboardLayout layout:review.layouts) {
            LinearLayout group=group(layout.name); LayoutPreview preview=new LayoutPreview(this,layout,KeyboardTheme.named(new KeyboardSettings(this).getTheme()),null,null); group.addView(preview,new LinearLayout.LayoutParams(-1,-2));
            row(group,KeyboardIcon.PLUS,t("加入我的布局","Add to my layouts"),null,null,"layouts.add."+layout.id,() -> attempt(() -> { store.save(layout); review=null; open(layout,true); }));
        }
        if(!review.notes.isEmpty()) paragraph(group(t("说明","Notes")),String.join("\n",review.notes));
    }
}
