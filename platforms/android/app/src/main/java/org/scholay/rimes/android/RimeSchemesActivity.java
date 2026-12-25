package org.scholay.rimes.android;

import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.widget.LinearLayout;
import android.widget.TextView;
import java.io.*;
import java.util.*;
import java.util.concurrent.*;
import org.json.*;
import org.scholay.rimes.core.RimeSchemeArchive;

/** Runs in :scheme_import so compiling a large dictionary cannot retire live IME sessions. */
public final class RimeSchemesActivity extends SettingsActivity {
    private final ExecutorService worker=Executors.newSingleThreadExecutor();
    private RimeSchemeStore store; private boolean busy,destroyed; private String message="",title=""; private RimeSchemeArchive.Review review;
    private final Set<String> chosen=new LinkedHashSet<>();
    @Override public void onCreate(Bundle state) { super.onCreate(state); store=new RimeSchemeStore(this); onBack(this::goBack); render(); }
    @Override protected void onDestroy() { destroyed=true; worker.shutdown(); if(review!=null && !busy) review.archive.delete(); super.onDestroy(); }
    // API 33+ uses the native dispatcher registered by onBack; this hook serves API 26–32.
    @android.annotation.SuppressLint("GestureBackNavigation") @Override public void onBackPressed() { goBack(); }
    private void goBack() {
        if(busy) { message(t("正在处理，请稍等","Still working, please wait")); return; }
        if(review==null) { finish(); return; } review.archive.delete(); review=null; message=""; render();
    }
    private void render() {
        if(destroyed) return; int scroll=currentScroll==null?0:currentScroll.getScrollY();
        beginPage(review==null?"settings.page.schemes":"settings.page.schemeReview"); backRow(review==null?t("设置","Settings"):t("Rime 方案包","Rime schemes"),this::goBack);
        if(review==null) list(); else review(); showPage(null,scroll);
    }
    private void status() { if(!message.isEmpty()) { LinearLayout card=group(); paragraph(card,message); card.setTag("schemes.status"); card.setAccessibilityLiveRegion(android.view.View.ACCESSIBILITY_LIVE_REGION_POLITE); } }
    private void list() {
        heading(t("Rime 方案包","Rime schemes"),false); status(); RimeSchemeStore.Selection active=store.active();
        LinearLayout use=group(t("正在使用","In use")); row(use,KeyboardIcon.KEYBOARD,active==null?t("内置方案","Built-in scheme"):active.name,null,null,"schemes.active",null);
        if(active!=null) row(use,KeyboardIcon.CLEAR,t("换回内置方案","Back to the built-in scheme"),null,null,"schemes.builtin",busy?null:() -> action(() -> store.activate(null,null),t("已换回内置方案，下次打开键盘时生效。","The built-in scheme is back. It takes effect the next time the keyboard opens.")));
        row(group(),KeyboardIcon.PLUS,busy?t("正在处理…","Working…"):t("添加方案或文本词库","Add a scheme or a word list"),t("Rime ZIP，或每行“词条⇥编码⇥权重”的 TXT / TSV","A Rime ZIP, or TXT / TSV with word⇥code⇥weight lines"),null,"schemes.import",busy?null:() -> chooseDocument(1));
        for(JSONObject item:store.packages()) {
            String id=item.optString("id"),name=item.optString("name"); LinearLayout group=group(name); JSONArray schemas=item.optJSONArray("schemas");
            if(schemas!=null) for(int i=0;i<schemas.length();i++) {
                JSONObject schema=schemas.optJSONObject(i); if(schema==null) continue; String schemaID=schema.optString("id"),label=schema.optString("name");
                choice(group,label,schemaID,"schemes.use."+schemaID,active!=null && active.packageID.equals(id) && active.schemaID.equals(schemaID),() -> { if(!busy) action(() -> store.activate(id,schemaID),t("已启用“"+label+"”，下次打开键盘时生效。","“"+label+"” is on. It takes effect the next time the keyboard opens.")); });
            }
            JSONArray warnings=item.optJSONArray("warnings");
            if(warnings!=null && warnings.length()>0) row(group,KeyboardIcon.BOOK,t("兼容说明","Compatibility"),null,String.valueOf(warnings.length()),"schemes.notes."+id,() -> {
                StringBuilder text=new StringBuilder(); for(int i=0;i<warnings.length();i++) text.append(i==0?"":"\n\n").append(warnings.optString(i)); new android.app.AlertDialog.Builder(this).setTitle(t("兼容说明","Compatibility")).setMessage(text).setPositiveButton(t("好","OK"),null).show();
            });
            row(group,KeyboardIcon.TRASH,t("删除方案包","Delete this package"),null,null,"schemes.delete."+id,busy?null:() -> confirm(t("删除“","Delete “")+name+t("”？","”?"),t("包里的方案会移除，已学会的词会保留。正在使用时会换回内置方案。","Its schemes are removed, learned words are kept. If it is in use, the built-in scheme comes back."),t("删除","Delete"),() -> action(() -> store.remove(id),t("已删除方案包。","The package is deleted."))));
        }
    }
    private void review() {
        heading(t("选择要安装的方案","Choose schemes to install"),false); status(); LinearLayout facts=group();
        row(facts,KeyboardIcon.STACK_LAYERS,title,null,android.text.format.Formatter.formatShortFileSize(this,review.expandedBytes),"schemes.review.file",null);
        LinearLayout schemes=group(t("方案","Schemes"));
        for(RimeSchemeArchive.Scheme scheme:review.schemes) {
            toggle(schemes,scheme.name+(scheme.recommended?t(" · 推荐"," · Recommended"):""),"schemes.review."+scheme.id,chosen.contains(scheme.id),on -> { if(on) chosen.add(scheme.id); else chosen.remove(scheme.id); });
            if(!scheme.dependencies.isEmpty()) paragraph(schemes,t("会一起准备：","Prepared with it: ")+String.join("、",scheme.dependencies));
        }
        TextView install=button(content,busy?t("正在安装…","Installing…"):t("安装所选方案","Install the chosen schemes"),"schemes.install",true,this::install); install.setEnabled(!busy); install.setAlpha(busy?0.5f:1);
        if(!review.warnings.isEmpty()) { LinearLayout notes=group(t("兼容说明","Compatibility")); for(String warning:review.warnings) paragraph(notes,warning); }
    }
    private interface Operation { void run() throws Exception; }
    private void action(Operation operation,String success) { try { operation.run(); message=success; render(); } catch(Exception error) { error(error); } }
    private void error(Throwable failure) { message=failure.getMessage()==null?t("操作未完成","The action did not finish"):failure.getMessage(); render(); }
    @Override protected void onActivityResult(int request,int result,Intent data) {
        super.onActivityResult(request,result,data); if(request!=1 || result!=RESULT_OK || data==null || data.getData()==null) return;
        Uri uri=data.getData(); busy=true; message=t("正在检查方案与依赖…","Checking the schemes…"); render();
        worker.execute(() -> {
            File archive=null;
            try {
                String name=documentName(uri); if(name.isEmpty()) name=t("导入方案","Imported scheme"); name=name.substring(0,Math.min(120,name.length()));
                archive=File.createTempFile("scheme-",".zip",getCacheDir());
                try(InputStream in=getContentResolver().openInputStream(uri);OutputStream out=new FileOutputStream(archive)) {
                    if(in==null) throw new IOException("无法打开所选文件"); long size=0; byte[] block=new byte[32768]; int n;
                    RimeSchemeArchive.requireSpace(getCacheDir(),RimeSchemeArchive.DISK_RESERVE+block.length);
                    while((n=in.read(block))!=-1) {
                        if(destroyed) throw new IOException("导入已取消");
                        size+=n; if(size>RimeSchemeArchive.MAX_ARCHIVE) throw new IOException("ZIP 超过 2 GiB");
                        if(size%(16L<<20)<block.length) RimeSchemeArchive.requireSpace(getCacheDir(),RimeSchemeArchive.DISK_RESERVE+(16L<<20));
                        out.write(block,0,n);
                    }
                }
                RimeSchemeArchive.Review found; String lower=name.toLowerCase(Locale.ROOT);
                if(lower.endsWith(".txt") || lower.endsWith(".tsv")) {
                    File generated=File.createTempFile("text-scheme-",".zip",getCacheDir());
                    try { found=RimeSchemeArchive.inspectTextDictionary(archive,name,generated); } catch(Exception error) { generated.delete(); throw error; }
                    archive.delete(); archive=generated;
                } else found=RimeSchemeArchive.inspect(archive);
                String shown=name; RimeSchemeArchive.Review ready=found;
                runOnUiThread(() -> {
                    busy=false; if(destroyed) { ready.archive.delete(); return; } review=ready; title=shown; message=""; chosen.clear();
                    for(RimeSchemeArchive.Scheme scheme:ready.schemes) if(scheme.recommended) chosen.add(scheme.id);
                    if(chosen.isEmpty() && !ready.schemes.isEmpty()) chosen.add(ready.schemes.get(0).id); currentScroll=null; render();
                });
            } catch(Exception | LinkageError error) { if(archive!=null) archive.delete(); runOnUiThread(() -> { busy=false; error(error); }); }
        });
    }
    private void install() {
        if(busy) return; List<String> selected=new ArrayList<>(); for(RimeSchemeArchive.Scheme scheme:review.schemes) if(chosen.contains(scheme.id)) selected.add(scheme.id);
        try { review.deploymentOrder(selected); } catch(Exception error) { error(error); return; }
        RimeSchemeArchive.Review source=review; String name=title; busy=true; message=t("正在安装。大词库第一次可能需要几分钟，请不要离开这一页。","Installing. A large dictionary may take some minutes the first time; please stay on this page."); currentScroll=null; render();
        getWindow().addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        worker.execute(() -> {
            Throwable failure=null; try { store.install(source,name,selected); } catch(Exception | LinkageError error) { failure=error; } finally { source.archive.delete(); }
            Throwable error=failure; runOnUiThread(() -> { busy=false; review=null; getWindow().clearFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON); if(error!=null) error(error); else { message=t("安装好了。点一下方案就能启用。","Installed. Tap a scheme to use it."); render(); } });
        });
    }
}
