package org.scholay.rimes.android;

import android.app.Activity;
import android.content.Intent;
import android.content.res.Configuration;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.RippleDrawable;
import android.content.res.ColorStateList;
import android.os.Build;
import android.os.Bundle;
import android.provider.Settings;
import android.text.InputType;
import android.view.Gravity;
import android.view.View;
import android.view.WindowInsets;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.ImageView;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.Switch;
import android.widget.TextView;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import org.scholay.rimes.core.ChordProfile;

/**
 * The launcher and Android's IME settings entry share the same native app: four pages at the bottom
 * (首页 / 插件 / 设置 / 我的), each with its own way back.
 */
public final class SetupActivity extends SettingsActivity {
    private static final String[] TABS={"home","hub","settings","me"};
    private static final KeyboardIcon[] TAB_ICONS={KeyboardIcon.HOME,KeyboardIcon.PUZZLE,KeyboardIcon.SETTINGS,KeyboardIcon.PERSON};
    private KeyboardSettings settings;
    private OfficialPluginStore officialPlugins;
    private String installingPlugin;
    static final String CONTACT="pm@scholay.com";
    private AccountPages account;
    private DevicePages devices;
    private String tab="home",page="home",segment="buffer",license,habitScheme;
    private String renderedPage;
    /** Pages opened inside each tab, without the tab's own first page. */
    private final java.util.HashMap<String,java.util.ArrayList<String>> stacks=new java.util.HashMap<>();
    private final java.util.HashMap<String,Integer> scrollPositions=new java.util.HashMap<>();
    private final ExecutorService documents=Executors.newSingleThreadExecutor();
    private long documentGeneration;
    private boolean destroyed,resumed;

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        officialPlugins=new OfficialPluginStore(this);
        settings=new KeyboardSettings(this); account=new AccountPages(this); devices=new DevicePages(this);
        for(String name:TABS) stacks.put(name,new java.util.ArrayList<>());
        if(state!=null) {
            String saved=state.getString("settings.tab","home"); tab=stacks.containsKey(saved)?saved:"home";
            for(String name:TABS) { java.util.ArrayList<String> stack=state.getStringArrayList("settings.stack."+name); if(stack!=null) stacks.get(name).addAll(stack); }
            segment=state.getString("settings.segment","buffer"); license=state.getString("settings.license"); habitScheme=state.getString("settings.habitScheme"); devices.device=state.getString("settings.device"); devices.text=state.getString("settings.text");
        }
        page=top();
        getWindow().setSoftInputMode(android.view.WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE);
        if(Build.VERSION.SDK_INT>=33) getOnBackInvokedDispatcher().registerOnBackInvokedCallback(
                android.window.OnBackInvokedDispatcher.PRIORITY_DEFAULT,this::goBack);
        render();
    }
    @Override protected void onResume() {
        super.onResume();
        // Returning from the system IME picker must not discard a playground draft.
        if(resumed && content!=null && !page.equals("playground")) render();
        resumed=true;
    }
    @Override protected void onStart() { super.onStart(); account.start(); devices.start(); }
    @Override protected void onStop() { devices.stop(); account.stop(); super.onStop(); }
    /** For the account, which changes while a page is open. */
    String shownPage() { return page; }
    void redraw() { if(!destroyed && content!=null && content.getRootView()==getWindow().getDecorView()) render(); }
    boolean showsInbox() { return page.equals("hub") && segment.equals("inbox"); }
    /** Only the number on the tab, so that whatever is typed on the page stays. */
    void countUnread() {
        TextView mark=content==null?null:content.getRootView().findViewWithTag("settings.tab.unread"); if(mark==null) return; int count=devices.unread();
        mark.setText(count>99?"99+":String.valueOf(count)); mark.setVisibility(count==0?View.GONE:View.VISIBLE); View item=content.getRootView().findViewWithTag("settings.tab.hub"); if(item!=null) item.setContentDescription(tabDescription("hub"));
    }
    @Override public void onRequestPermissionsResult(int request,String[] names,int[] results) { if(!devices.permission(request)) super.onRequestPermissionsResult(request,names,results); }
    /** Goes back from this page if it is still the one shown. */
    void leave(String from) { if(page.equals(from)) getWindow().getDecorView().post(() -> { if(!destroyed && page.equals(from)) goBack(); }); }
    @Override protected void onSaveInstanceState(Bundle state) {
        super.onSaveInstanceState(state);
        state.putString("settings.tab",tab); state.putString("settings.segment",segment);
        state.putString("settings.license",license); state.putString("settings.habitScheme",habitScheme);
        state.putString("settings.device",devices.device); state.putString("settings.text",devices.text);
        for(String name:TABS) state.putStringArrayList("settings.stack."+name,new java.util.ArrayList<>(stacks.get(name)));
        // Typing fields deliberately have no saved state or preference entry.
    }
    // API 33+ uses the native dispatcher registered above; retain this hook for API 26–32.
    @android.annotation.SuppressLint("GestureBackNavigation")
    @Override public void onBackPressed() { goBack(); }
    @Override protected void onDestroy() {
        destroyed=true; documentGeneration++; documents.shutdownNow(); super.onDestroy();
    }
    private String top() { java.util.ArrayList<String> stack=stacks.get(tab); return stack.isEmpty()?tab:stack.get(stack.size()-1); }
    /** One page back; from a tab's first page to 首页, and from there out of the app. */
    private void goBack() {
        java.util.ArrayList<String> stack=stacks.get(tab);
        if(!stack.isEmpty()) stack.remove(stack.size()-1);
        else if(!tab.equals("home")) tab="home";
        else { finish(); return; }
        show(top());
    }
    void navigate(String destination) { stacks.get(tab).add(destination); show(destination); }
    /** Tapping the tab one is on returns to its first page, as people know it from other apps. */
    private void openTab(String destination) {
        if(tab.equals(destination)) stacks.get(tab).clear();
        tab=destination; show(top());
    }
    private void show(String destination) {
        getSystemService(InputMethodManager.class).hideSoftInputFromWindow(getWindow().getDecorView().getWindowToken(),0);
        if(currentScroll!=null) scrollPositions.put(page,currentScroll.getScrollY());
        if(page.equals(AccountPages.DELETE) && !destination.equals(page)) account.leftDelete();
        devices.left(page,destination);
        page=destination; render(); if(destination.equals(AccountPages.ACCOUNT)) UserAccount.of(this).show(); devices.opened(destination);
    }
    private boolean root() { return stacks.containsKey(page); }
    private void render() {
        documentGeneration++;
        int previousScroll=page.equals(renderedPage) && currentScroll!=null?currentScroll.getScrollY():scrollPositions.getOrDefault(page,0);
        if(!showsInbox()) devices.leftInbox();
        renderedPage=page; beginPage("settings.page."+page);
        if(!root()) {
            java.util.ArrayList<String> stack=stacks.get(tab);
            backRow(titleFor(stack.size()<2?tab:stack.get(stack.size()-2)),this::goBack);
        }
        heading(page.equals("home")?t("欢迎","Welcome"):titleFor(page),root());
        switch(page) {
            case "home":home();break;case "hub":hub();break;case "settings":settingsPage();break;case "me":me();break;
            case "setup":setup();break;case "stats":stats();break;case "playground":playground();break;
            case "schema":schemas();break;case "habits":inputHabits();break;case "appearance":appearance();break;
            case "chords":chords();break;case "mappings":mappings();break;
            case "translation":translation();break;case "ai":ai();break;case "assistant":assistant();break;case "poem":poem();break;case "pets":pets();break;
            case "plugins.buffer":plugins("buffer");break;case "plugins.extension":plugins("extension");break;
            case AccountPages.ACCOUNT:account.account();break;case AccountPages.DELETE:account.delete();break;
            case DevicePages.DEVICES:devices.devices();break;case DevicePages.DEVICE:devices.device();break;case DevicePages.PAIR:devices.pair();break;case DevicePages.PROTECTION:devices.protection();break;
            case DevicePages.TEXT:devices.text();break;case DevicePages.SYNC:devices.sync();break;case DevicePages.EXPLANATION:devices.explanation();break;
            case "data":data();break;case "privacy":privacy();break;case "licenses":licenses();break;case "license":document();break;
            // A page saved by an older version of the app may no longer exist.
            default:stacks.get(tab).clear();page=tab;render();return;
        }
        showPage(tabBar(),previousScroll);
    }
    private LinearLayout tabBar() {
        LinearLayout shell=column(); View line=new View(this); line.setBackgroundColor(separator); shell.addView(line,new LinearLayout.LayoutParams(-1,Math.max(1,dp(0.5f))));
        LinearLayout bar=new LinearLayout(this); bar.setOrientation(LinearLayout.HORIZONTAL); bar.setBackgroundColor(background); bar.setTag("settings.tabs");
        for(int i=0;i<TABS.length;i++) {
            String name=TABS[i]; boolean selected=name.equals(tab); int color=selected?accent:secondary;
            LinearLayout item=column(); item.setGravity(Gravity.CENTER); item.setMinimumHeight(dp(56)); item.setPadding(0,dp(6),0,dp(6));
            FrameLayout symbol=new FrameLayout(this); symbol.addView(icon(TAB_ICONS[i],color,24),new FrameLayout.LayoutParams(dp(24),dp(24),Gravity.CENTER)); item.addView(symbol,new LinearLayout.LayoutParams(dp(72),dp(24)));
            if(name.equals("hub")) {
                int unread=devices.unread(); TextView mark=text(unread>99?"99+":String.valueOf(unread),11,dark()?0xFF06201F:0xFFFFFFFF,true); mark.setTag("settings.tab.unread"); mark.setGravity(Gravity.CENTER); mark.setIncludeFontPadding(false); mark.setMinWidth(dp(18)); mark.setPadding(dp(5),0,dp(5),0); mark.setBackground(shape(accent,9)); mark.setVisibility(unread==0?View.GONE:View.VISIBLE);
                FrameLayout.LayoutParams corner=new FrameLayout.LayoutParams(-2,dp(18),Gravity.TOP|Gravity.START); corner.setMarginStart(dp(44)); symbol.addView(mark,corner);
            }
            TextView label=text(titleFor(name),12,color,selected); label.setGravity(Gravity.CENTER); label.setPadding(0,dp(2),0,0); label.setSingleLine(true); item.addView(label);
            item.setTag("settings.tab."+name); item.setSelected(selected); item.setContentDescription(tabDescription(name));
            clickable(item,() -> openTab(name)); bar.addView(item,new LinearLayout.LayoutParams(0,-2,1));
        }
        shell.addView(bar,new LinearLayout.LayoutParams(-1,-2)); return shell;
    }
    private String tabDescription(String name) { int unread=name.equals("hub")?devices.unread():0; return titleFor(name)+(name.equals(tab)?t("，已选择",", selected"):"")+(unread==0?"":t("，"+unread+" 条新的",", "+unread+" new")); }
    private String titleFor(String destination) {
        switch(destination) {
            case "home":return t("首页","Home");case "hub":return t("插件","Plugins");case "settings":return t("设置","Settings");case "me":return t("我的","Me");
            case "setup":return t("启用键盘","Enable keyboard");case "playground":return t("输入体验","Try typing");case "stats":return t("打字统计","Typing stats");
            case "schema":return t("默认方案","Default scheme");case "habits":return t("输入习惯","Input preferences");
            case "chords":return t("滑动并击与键位","Slide chords & mappings");case "mappings":return t("并击映射","Chord mappings");
            case "plugins.buffer":case "plugins.extension":return t("官方插件","Official plugins");
            case "appearance":return t("键盘布局与换肤","Keyboard layout & skins");
            case "poem":return t("AI 作诗：句式与词卡","AI poems: forms & word cards");case "pets":return t("宠物轮换","Pet rotation");
            case "assistant":return t("AI 助手与快捷入口","AI assistants & shortcuts");
            case "translation":return t("本机翻译词典","On-device dictionary");case "ai":return t("AI 服务","AI services");
            case AccountPages.ACCOUNT:return t("服务与账号","Service & account");case AccountPages.DELETE:return t("注销账号","Delete account");
            case DevicePages.DEVICES:return t("我的设备","My devices");case DevicePages.DEVICE:return devices.deviceName();case DevicePages.PAIR:return t("配对电脑","Pair a computer");case DevicePages.PROTECTION:return t("文字怎样保护","How text is protected");
            case DevicePages.TEXT:return t("收到的文字","Received text");case DevicePages.SYNC:return t("设置同步","Settings sync");case DevicePages.EXPLANATION:return t("同步怎样进行","How sync works");
            case "data":return t("数据管理","Data management");case "privacy":return t("隐私与第三方许可","Privacy & licenses");
            case "licenses":return t("第三方许可","Third-party licenses");case "license":return license==null?t("许可","License"):license;
            default:return "";
        }
    }
    /** A row that opens a page of this tab. */
    private LinearLayout link(LinearLayout group,KeyboardIcon image,String destination,String value) {
        return row(group,image,titleFor(destination),null,value,"settings.open."+destination,() -> navigate(destination));
    }
    private String schemeName(String id) {
        if(id.equals("isaac2026")) return "isaac2026";
        if(id.equals("rimes_ziranma")) return t("自然码双拼","Natural Code");
        if(id.equals("lingxi_wubi")) return t("犀术五笔","XSIME Wubi");
        if(id.equals("rimes_wubi")) return t("五笔 86","Wubi 86"); return t("全拼 · Pinyin","Pinyin");
    }
    private String layoutName(String id) {
        switch(id) { case "nineKey":return t("九键全拼","9-key Pinyin");case "orthogonal":return t("正交矩阵","Orthogonal grid");case "splitOrthogonal":return t("分离并击","Split chords");default:return "QWERTY"; }
    }
    private String directionName(String id) { return id.equals("zh-en")?t("中 → 英","Chinese → English"):id.equals("en-zh")?t("英 → 中","English → Chinese"):t("自动中英","Automatic"); }
    private void home() {
        LinearLayout hero=new LinearLayout(this); hero.setOrientation(LinearLayout.HORIZONTAL); hero.setGravity(Gravity.CENTER_VERTICAL);
        hero.setTag("settings.home.hero"); hero.setPadding(dp(16),dp(16),dp(16),dp(16)); hero.setBackground(shape((accent&0x00FFFFFF)|0x14000000,24));
        ImageView logo=new ImageView(this); logo.setImageResource(R.drawable.rimes_brand_logo); logo.setScaleType(ImageView.ScaleType.FIT_CENTER);
        logo.setBackground(shape(0xFFFFFFFF,16)); logo.setClipToOutline(true); logo.setImportantForAccessibility(View.IMPORTANT_FOR_ACCESSIBILITY_NO);
        LinearLayout.LayoutParams logoParams=new LinearLayout.LayoutParams(dp(72),dp(72)); logoParams.setMarginEnd(dp(16)); hero.addView(logo,logoParams);
        LinearLayout identity=column();
        TextView brand=text(getString(R.string.app_name),30,ink,true); brand.setTypeface(Typeface.create("sans-serif-rounded",Typeface.BOLD)); identity.addView(brand);
        String[] lines={t("世界对智者太过挑剔","The world is too hard on the wise."),t("好奇的人需要朋友","Curious minds need friends.")};
        for(int i=0;i<lines.length;i++) {
            TextView line=text(lines[i],13,secondary,false); line.setSingleLine(true);
            line.setAutoSizeTextTypeUniformWithConfiguration(10,13,1,android.util.TypedValue.COMPLEX_UNIT_SP);
            line.setPadding(0,dp(i==0?6:4),0,0); identity.addView(line,new LinearLayout.LayoutParams(-1,-2));
        }
        hero.addView(identity,new LinearLayout.LayoutParams(0,-2,1));
        // One card: what the app is, and who is signed in.
        LinearLayout brandCard=column(); brandCard.setBackground(hero.getBackground()); hero.setBackground(null); brandCard.setClipToOutline(true); brandCard.addView(hero); account.homeRow(brandCard); content.addView(brandCard);
        // A card already kept is what people come back for; before that, getting started comes first.
        org.scholay.rimes.core.TypingStats.Figures figures=TypingCard.figures(this);
        if(figures!=null) typingStats(figures);
        LinearLayout start=group(t("开始使用","Get started"));
        row(start,KeyboardIcon.KEYBOARD,t("启用 犀术IME 键盘","Enable XSIME keyboard"),null,null,"settings.open.setup",() -> navigate("setup"));
        link(start,KeyboardIcon.WRITE,"playground",null);
        if(figures==null) typingStats(null);
    }
    /** 打字统计 sits on the page itself: five tiles, two over three. */
    private void typingStats(org.scholay.rimes.core.TypingStats.Figures figures) {
        TextView label=text(t("打字统计","Typing stats"),13,secondary,false); label.setPadding(dp(16),dp(24),dp(16),dp(8));
        if(Build.VERSION.SDK_INT>=28) label.setAccessibilityHeading(true); content.addView(label);
        TypingMosaic mosaic=new TypingMosaic(this,figures,chinese(),dark(),card,ink); mosaic.setTag("settings.open.stats"); clickable(mosaic,() -> navigate("stats"));
        mosaic.setContentDescription(t("打字统计卡片","Typing stats card")+(figures==null?t("，暂无",", none yet"):"，"+mosaic.spoken())); content.addView(mosaic,new LinearLayout.LayoutParams(-1,-2));
    }
    private void stats() {
        byte[] png=null; try { png=TypingCard.load(this); } catch(java.io.IOException error) { message(error); }
        final byte[] picture=png;
        if(picture==null) {
            LinearLayout empty=group(); paragraph(empty,t("还没有统计卡片。在缓冲区打几个字，点中间的统计数字，就能看到这次的成绩，并保存到这里。","No stats card yet. Type a little in Buffer, then tap the figures in the middle to see this session and keep it here.")); return;
        }
        ImageView image=new ImageView(this); image.setImageBitmap(android.graphics.BitmapFactory.decodeByteArray(picture,0,picture.length)); image.setAdjustViewBounds(true); image.setTag("settings.stats.card");
        image.setContentDescription(t("最新打字统计卡片","Latest typing stats card")); image.setMaxHeight(dp(360)); LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,-2); frame.topMargin=dp(12); content.addView(image,frame);
        LinearLayout actions=group();
        if(TypingCard.gallery()) row(actions,KeyboardIcon.SAVE,t("保存到相册","Save to gallery"),null,null,"settings.stats.gallery",() -> {
            try { TypingCard.saveToGallery(this,picture); message(t("已保存到相册","Saved to the gallery")); } catch(java.io.IOException | RuntimeException error) { message(error); } });
        row(actions,KeyboardIcon.SHARE,t("分享图片","Share image"),null,null,"settings.stats.share",() -> {
            Intent send=new Intent(Intent.ACTION_SEND).setType("image/png").putExtra(Intent.EXTRA_STREAM,TypingCard.uri(this)).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION);
            send.setClipData(android.content.ClipData.newRawUri(null,TypingCard.uri(this))); startActivity(Intent.createChooser(send,t("分享图片","Share image")).addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)); });
        row(actions,KeyboardIcon.STACK_LAYERS,t("复制图片","Copy image"),null,null,"settings.stats.copy",() -> { TypingCard.copyPicture(this); message(t("图片已复制","Image copied")); });
        LinearLayout remove=group(); row(remove,KeyboardIcon.TRASH,t("删除这张卡片","Delete this card"),null,null,"settings.stats.delete",() -> confirm(t("删除这张卡片？","Delete this card?"),t("首页上的数字也会一起清除，无法恢复。","The figures on Home are removed too. This cannot be undone."),t("删除","Delete"),() -> { TypingCard.remove(this); render(); }));
        note(t("这里只有你保存的最新一张图片和上面的数字，不含你打的字。","Only the latest picture you kept and its figures are here, never the text you typed."));
    }
    /** 插件: one page for every host, and only the hosts that hold something on Android. */
    private void hub() {
        boolean inbox=devices.offersInbox(); if(!inbox && segment.equals("inbox")) segment="buffer";
        String[] ids=inbox?new String[]{"buffer","capsule","inbox","extensions"}:new String[]{"buffer","capsule","extensions"},labels=inbox?new String[]{t("缓冲区","Buffer"),t("胶囊","Capsule"),t("信箱","Inbox"),t("内置扩展","Extensions")}:new String[]{t("缓冲区","Buffer"),t("胶囊","Capsule"),t("内置扩展","Extensions")};
        java.util.function.Consumer<String> choose=id -> { segment=id; render(); };
        LinearLayout bar=column(); content.addView(bar); segments(bar,ids,labels,segment,"settings.segment.",choose);
        ((LinearLayout.LayoutParams)bar.getChildAt(0).getLayoutParams()).setMargins(0,0,0,0);
        sideSwipe=direction -> { int at=java.util.Arrays.asList(ids).indexOf(segment)+direction; if(at>=0 && at<ids.length) choose.accept(ids[at]); };
        if(segment.equals("inbox")) devices.inbox();
        else if(segment.equals("capsule")) capsule();
        else if(segment.equals("extensions")) {
            link(group(),KeyboardIcon.PUZZLE,"plugins.extension",null);
            link(group(t("并击","Slide chords")),KeyboardIcon.SLIDERS,"chords",null);
        } else {
            account.aiEntry();
            LinearLayout ai=group(t("AI 助手","AI assistants")); link(ai,KeyboardIcon.MAGIC_WAND,"assistant",null); link(ai,KeyboardIcon.BOOK,"poem",null);
            LinearLayout buffer=group(t("缓冲插件","Buffer plugins")); link(buffer,KeyboardIcon.PUZZLE,"plugins.buffer",null);
            link(buffer,KeyboardIcon.TRANSLATE,"translation",directionName(settings.getTranslationDirection()));
        }
    }
    /** 胶囊: the notes that the keyboard keeps, with adding, changing and deleting. They are on this phone only. */
    private void capsule() {
        CapsuleNotes store=new CapsuleNotes(this); java.util.List<CapsuleNotes.Note> notes=store.load();
        LinearLayout list=group(t("笔记","Notes")); if(notes.isEmpty()) paragraph(list,t("还没有笔记","No notes yet"));
        for(CapsuleNotes.Note note:notes) { String rest=note.preview(); row(list,KeyboardIcon.NOTE,note.heading(),rest.isEmpty()?null:rest,null,"settings.capsule.note",() -> editNote(store,note)); }
        LinearLayout foot=column(); foot.setPadding(dp(16),0,dp(16),0); content.addView(foot); button(foot,t("新建笔记","New note"),"settings.capsule.add",false,() -> editNote(store,null));
    }
    private void editNote(CapsuleNotes store,CapsuleNotes.Note note) {
        LinearLayout fields=column();
        EditText name=aiField(fields,t("标题（可选）","Title (optional)"),note==null?"":note.title,"settings.capsule.title",false); name.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(CapsuleNotes.MAX_TITLE)});
        EditText body=aiField(fields,t("文字","Text"),note==null?"":note.text,"settings.capsule.text",false); body.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(CapsuleNotes.MAX_TEXT)});
        body.setSingleLine(false); body.setMinLines(4); body.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_FLAG_MULTI_LINE); body.getLayoutParams().height=dp(160); body.setGravity(android.view.Gravity.TOP);
        ScrollView scroll=new ScrollView(this); scroll.addView(fields);
        android.app.AlertDialog.Builder builder=new android.app.AlertDialog.Builder(this).setTitle(t("笔记","Note")).setView(scroll).setNegativeButton(t("取消","Cancel"),null).setPositiveButton(t("保存","Save"),null);
        if(note!=null) builder.setNeutralButton(t("删除","Delete"),(d,which) -> confirm(t("删除这条笔记？","Delete this note?"),t("删除后无法恢复。","This cannot be undone."),t("删除","Delete"),() -> { if(store.remove(note.id)!=CapsuleNotes.Result.SAVED) message(t("笔记暂时存不了","Notes cannot be saved now")); render(); }));
        android.app.AlertDialog dialog=builder.create();
        dialog.setOnShowListener(d -> dialog.getButton(android.app.AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            String title=name.getText().toString(),text=body.getText().toString(); long now=System.currentTimeMillis();
            CapsuleNotes.Result result=note==null?store.add(title,text,now):store.update(note.id,title,text,now);
            // A note that the keyboard deleted meanwhile is kept as a new one, so that what was written is not lost.
            if(result==CapsuleNotes.Result.INVALID && note!=null && CapsuleNotes.valid(text)) result=store.add(title,text,now);
            if(result==CapsuleNotes.Result.SAVED) { dialog.dismiss(); render(); }
            else message(result==CapsuleNotes.Result.FULL?t("笔记已满 200 条","Notes are full: 200"):result==CapsuleNotes.Result.INVALID?t("先写点文字","Write some text first"):t("笔记暂时存不了","Notes cannot be saved now"));
        }));
        dialog.show();
    }
    private void settingsPage() {
        LinearLayout schemes=group(t("输入方案","Input schemes"));
        RimeSchemeStore.Selection imported=new RimeSchemeStore(this).active();
        link(schemes,KeyboardIcon.BOOK,"schema",imported==null?schemeName(settings.getSchema()):imported.name);
        row(schemes,KeyboardIcon.STACK_LAYERS,t("Rime 方案包与导入","Rime schemes & import"),null,null,"settings.open.schemes",() -> startActivity(new Intent(this,RimeSchemesActivity.class)));
        LinearLayout keyboard=group(t("键盘与外观","Keyboard & appearance"));
        link(keyboard,KeyboardIcon.SLIDERS,"habits",null); link(keyboard,KeyboardIcon.KEYBOARD,"appearance",null);
        LinearLayout more=group();
        link(more,KeyboardIcon.MAGIC_WAND,"ai",null); devices.syncRow(more); link(more,KeyboardIcon.STACK_LAYERS,"data",null);
    }
    private void me() {
        account.card();
        devices.meRow();
        LinearLayout app=group();
        row(app,KeyboardIcon.SAVE,t("检查更新","Software update"),null,null,"settings.open.update",() -> startActivity(new Intent(this,AppUpdateActivity.class)));
        link(app,KeyboardIcon.BOOK,"privacy",null);
        String version;
        try { version=getPackageManager().getPackageInfo(getPackageName(),0).versionName; }
        catch(android.content.pm.PackageManager.NameNotFoundException error) { version=t("开发版","Development"); }
        TextView line=text(getString(R.string.app_name)+"  "+version,13,secondary,false); line.setGravity(Gravity.CENTER); line.setPadding(0,dp(24),0,0); content.addView(line,new LinearLayout.LayoutParams(-1,-2));
        contactLink("xsime.com","https://xsime.com",false);
        contactLink(CONTACT,"mailto:"+CONTACT,true);
    }
    private void contactLink(String label,String destination,boolean email) {
        TextView link=text(label,13,accent,false); link.setGravity(Gravity.CENTER); link.setMinHeight(dp(44));
        link.setTag(email?"settings.me.email":"settings.me.website");
        link.setContentDescription((email?t("联系邮箱，","Email, "):t("官网，","Website, "))+label);
        clickable(link,() -> {
            try { startActivity(new Intent(email?Intent.ACTION_SENDTO:Intent.ACTION_VIEW,android.net.Uri.parse(destination))); }
            catch(android.content.ActivityNotFoundException error) {
                String message=email?t("没有可用的邮件应用","No email app is available."):t("没有可用的浏览器","No browser is available.");
                android.widget.Toast.makeText(this,message,android.widget.Toast.LENGTH_SHORT).show();
            }
        });
        content.addView(link,new LinearLayout.LayoutParams(-1,-2));
    }
    private void setup() {
        LinearLayout status=group(t("键盘状态","Keyboard status")); InputMethodManager manager=getSystemService(InputMethodManager.class);
        boolean enabled=manager.getEnabledInputMethodList().stream().anyMatch(method -> method.getPackageName().equals(getPackageName()));
        String chosen=Settings.Secure.getString(getContentResolver(),Settings.Secure.DEFAULT_INPUT_METHOD);
        row(status,KeyboardIcon.KEYBOARD,t("犀术IME 键盘","XSIME keyboard"),null,enabled?t("已启用","Enabled"):t("待启用","Not enabled"),"settings.setup.status",null);
        row(status,KeyboardIcon.CHECK,t("当前输入法","Current input method"),null,chosen!=null && chosen.startsWith(getPackageName()+"/")?getString(R.string.app_name):t("其他键盘","Another keyboard"),"settings.setup.selected",null);
        LinearLayout steps=group(t("开始使用","Get started"));
        row(steps,KeyboardIcon.SETTINGS,t("1. 启用键盘","1. Enable keyboard"),t("打开系统输入法设置，启用 犀术IME。","Open system input settings and enable XSIME."),null,"settings.setup.enable",() -> startActivity(new Intent(Settings.ACTION_INPUT_METHOD_SETTINGS)));
        row(steps,KeyboardIcon.GLOBE,t("2. 选择键盘","2. Choose keyboard"),t("在输入法列表中选择 犀术IME。","Choose XSIME in the keyboard picker."),null,"settings.setup.choose",manager::showInputMethodPicker);
        row(steps,KeyboardIcon.KEYBOARD,t("3. 试打","3. Try typing"),null,null,"settings.setup.try",() -> navigate("playground"));
    }
    private void playground() {
        int[] hints={R.string.try_typing,R.string.second_field,R.string.password_field,R.string.private_field}; String[] ids={"primary","secondary","password","private"};
        String[] headings={t("试打","Typing"),t("第二个输入框","Another field"),t("密码输入","Password"),t("私密输入","Private input")};
        for(int i=0;i<hints.length;i++) {
            LinearLayout group=group(headings[i]); EditText input=new EditText(this); input.setTag("settings.playground."+ids[i]); input.setHint(hints[i]);
            input.setInputType(InputType.TYPE_CLASS_TEXT|(i==2?InputType.TYPE_TEXT_VARIATION_PASSWORD:InputType.TYPE_TEXT_FLAG_MULTI_LINE));
            if(i==3) input.setImeOptions(EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING);
            input.setSaveEnabled(false); input.setImportantForAutofill(View.IMPORTANT_FOR_AUTOFILL_NO);
            input.setTextColor(ink); input.setHintTextColor(secondary); input.setTextSize(17); input.setGravity(Gravity.TOP|Gravity.START);
            input.setPadding(dp(16),dp(16),dp(16),dp(16)); input.setMinHeight(dp(i==0?170:64)); input.setBackgroundColor(android.graphics.Color.TRANSPARENT);
            group.addView(input,new LinearLayout.LayoutParams(-1,-2));
        }
    }
    private void schemas() {
        String[] ids={"rimes_pinyin","rimes_ziranma","rimes_wubi","lingxi_wubi","isaac2026"}; String[] samples={"nihao → 你好","nihk → 你好","wq → 你 · zni → 你 (wq)","wq / ni → 你",t("正交布局中的自然码并击","Natural Code chords on the orthogonal grid")};
        RimeSchemeStore store=new RimeSchemeStore(this); RimeSchemeStore.Selection imported=store.active();
        LinearLayout choices=column(); LinearLayout.LayoutParams top=new LinearLayout.LayoutParams(-1,-2); top.topMargin=dp(12); content.addView(choices,top);
        LinearLayout line=null;
        for(int i=0;i<ids.length;i++) {
            if(i%2==0) { line=new LinearLayout(this); line.setOrientation(LinearLayout.HORIZONTAL); LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,-2);frame.topMargin=i==0?0:dp(10);choices.addView(line,frame); }
            String id=ids[i]; galleryCard(line,KeyboardIcon.BOOK,schemeName(id),samples[i],"settings.schema."+id,imported==null && settings.getSchema().equals(id),() -> {
                try { store.activate(null,null); settings.setSchema(id); render(); } catch(Exception e) { message(e); }
            });
        }
        if(ids.length%2==1) { View empty=new android.widget.Space(this); LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(0,-1,1); frame.setMarginStart(dp(10)); line.addView(empty,frame); }
        // Imported schemes are chosen in the same place as the built-in ones.
        LinearLayout packages=null;
        for(org.json.JSONObject item:store.packages()) {
            org.json.JSONArray schemas=item.optJSONArray("schemas"); if(schemas==null) continue;
            for(int i=0;i<schemas.length();i++) {
                org.json.JSONObject schema=schemas.optJSONObject(i); if(schema==null) continue;
                if(packages==null) packages=group(t("导入的方案","Imported schemes"));
                String packageID=item.optString("id"),schemaID=schema.optString("id");
                choice(packages,schema.optString("name"),item.optString("name"),"settings.schema.imported."+schemaID,
                    imported!=null && imported.packageID.equals(packageID) && imported.schemaID.equals(schemaID),() -> {
                    try { store.activate(packageID,schemaID); render(); } catch(Exception e) { message(e); }
                });
            }
        }
    }
    private static final class HabitScheme {
        final String scope,schema,title; final java.io.File file;
        HabitScheme(String scope,String schema,String title,java.io.File file) { this.scope=scope; this.schema=schema; this.title=title; this.file=file; }
        String id() { return scope+":"+schema; }
    }
    /** Every scheme whose switches can be set: the built-in ones, nine-key, and each imported one. */
    private java.util.List<HabitScheme> habitSchemes() {
        java.util.ArrayList<HabitScheme> result=new java.util.ArrayList<>();
        for(String id:new String[]{"rimes_pinyin","rimes_pinyin9","rimes_ziranma","rimes_wubi","lingxi_wubi"})
            result.add(new HabitScheme("builtin",id,id.equals("rimes_pinyin9")?t("九键全拼","9-key Pinyin"):schemeName(id),null));
        RimeSchemeStore store=new RimeSchemeStore(this);
        for(org.json.JSONObject item:store.packages()) {
            org.json.JSONArray schemas=item.optJSONArray("schemas"); String packageID=item.optString("id"); if(schemas==null) continue;
            java.io.File resources=store.resources(packageID); if(resources==null) continue;
            for(int i=0;i<schemas.length();i++) {
                String id=schemas.optJSONObject(i)==null?"":schemas.optJSONObject(i).optString("id"); if(!id.matches("[A-Za-z0-9_.-]{1,128}")) continue;
                result.add(new HabitScheme(packageID,id,item.optString("name")+" · "+schemas.optJSONObject(i).optString("name"),new java.io.File(resources,"build/"+id+".schema.yaml")));
            }
        }
        return result;
    }
    private void inputHabits() {
        java.util.List<HabitScheme> schemes=habitSchemes(); RimeSchemeStore.Selection imported=new RimeSchemeStore(this).active();
        String current=imported==null?"builtin:"+("isaac2026".equals(settings.getSchema()) && officialPlugins.enabled("chord") && new ChordProfileStore(this).profile(settings.chordProfile()).fullPinyin?"rimes_pinyin":settings.builtInRuntimeSchema(officialPlugins.enabled("chord")))
                :imported.packageID+":"+(imported.layouts==null?imported.schemaID:imported.layouts.schema(settings.getLayout()));
        HabitScheme found=null;
        for(String wanted:new String[]{habitScheme,current}) if(found==null) for(HabitScheme item:schemes) if(item.id().equals(wanted)) found=item;
        HabitScheme selected=found==null?schemes.get(0):found; habitScheme=selected.id();
        row(group(),null,t("输入方案","Input scheme"),null,selected.title,"settings.habits.scheme",() -> {
            String[] titles=new String[schemes.size()]; for(int i=0;i<titles.length;i++) titles[i]=schemes.get(i).title;
            new android.app.AlertDialog.Builder(this).setTitle(t("输入方案","Input scheme")).setSingleChoiceItems(titles,schemes.indexOf(selected),(dialog,index) -> {
                habitScheme=schemes.get(index).id(); dialog.dismiss(); render();
            }).setNegativeButton(t("取消","Cancel"),null).show();
        });
        LinearLayout group=group(t("方案开关","Scheme switches")); long generation=documentGeneration;
        // Reading a schema uses the native parser, which belongs to the engine's own thread.
        EngineWorker.QUEUE.execute(() -> {
            org.json.JSONArray options;
            try(InputStream stream=selected.file==null?getAssets().open("rime/build/"+selected.schema+".schema.yaml"):new java.io.FileInputStream(selected.file)) {
                java.io.ByteArrayOutputStream out=new java.io.ByteArrayOutputStream(); byte[] block=new byte[8192]; int count;
                while((count=stream.read(block))!=-1) { out.write(block,0,count); if(out.size()>1024*1024) throw new java.io.IOException("Schema too large"); }
                options=new org.json.JSONArray(NativeRimeEngine.inputOptionsNative(new String(out.toByteArray(),StandardCharsets.UTF_8)));
            } catch(Exception | LinkageError e) { options=new org.json.JSONArray(); }
            final org.json.JSONArray values=options;
            runOnUiThread(() -> {
                if(destroyed || generation!=documentGeneration) return;
                if(values.length()==0) paragraph(group,t("此方案没有可以设置的开关。","This scheme has no switches to set."));
                for(int i=0;i<values.length();i++) {
                    org.json.JSONObject option=values.optJSONObject(i); if(option==null) continue;
                    String name=option.optString("name"),off=option.optString("off"),on=option.optString("on");
                    org.json.JSONObject saved=settings.inputOptions(selected.id());
                    int choice=saved.has(name)?(saved.optBoolean(name)?2:1):0;
                    String[] labels={t("跟随方案","Use scheme default"),off,on};
                    row(group,null,off+" / "+on,null,labels[choice],"settings.inputHabit."+name,() ->
                        new android.app.AlertDialog.Builder(this).setTitle(off+" / "+on).setSingleChoiceItems(labels,choice,(dialog,index) -> {
                            try { settings.setInputOption(selected.id(),name,index==0?null:index==2); dialog.dismiss(); render(); }
                            catch(Exception e) { message(t("未能保存，原设置保持不变。","Could not save. Your previous settings are preserved.")); }
                        }).setNegativeButton(t("取消","Cancel"),null).show());
                }
            });
        });
    }
    private void preview(LinearLayout group) {
        SettingsKeyboardPreview preview=new SettingsKeyboardPreview(this,settings.getLayout(),KeyboardTheme.named(settings.getTheme()),new KeyboardLayoutStore(this).active()); preview.setTag("settings.preview");
        LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,-2); frame.setMargins(dp(12),dp(4),dp(12),dp(12)); group.addView(preview,frame);
    }
    private void appearance() {
        LinearLayout standard=group(t("标准键盘","Standard keyboard"));
        segments(standard,new String[]{"qwerty","nineKey","orthogonal"},new String[]{t("26 键","26 keys"),t("9 键","9 keys"),t("正交","Orthogonal")},settings.getLayout(),"settings.layout.",id -> { settings.setLayout(id); render(); }); preview(standard);
        row(standard,KeyboardIcon.KEYBOARD,t("自由排列与导入布局","Own layouts and import"),null,null,"settings.open.layouts",() -> startActivity(new Intent(this,KeyboardLayoutsActivity.class)));
        LinearLayout behavior=group(t("普通键盘输入","Standard keyboard input"));
        String[] gestures={"off","hold","swipe"}, labels={t("关闭","Off"),t("长按后上滑","Hold then swipe"),t("直接上滑","Swipe directly")};
        segments(behavior,gestures,labels,settings.symbolGesture(),"settings.gesture.",id -> { settings.setSymbolGesture(id); render(); });
        toggle(behavior,t("数字九宫格","Numeric keypad"),"settings.numericGrid",settings.numericGrid(),settings::setNumericGrid);
        toggle(behavior,t("加宽空格（将逗号和句号收进符号页）","Wide space (comma and period on symbol page)"),"settings.wideSpace",settings.wideSpace(),settings::setWideSpace);
        toggle(behavior,t("联想：选字后显示常接的词","Suggest the next word after a choice"),"settings.associations",settings.associations(),settings::setAssociations);
        for(boolean landscape:new boolean[]{false,true}) {
            String title=landscape?t("横屏高度","Landscape height"):t("竖屏高度","Portrait height");
            int percent=settings.heightPercent(landscape); String[] heights={"100%","105%","110%","115%","120%","125%","130%"};
            row(behavior,null,title,null,percent+"%",landscape?"settings.landscapeHeight":"settings.portraitHeight",() ->
                new android.app.AlertDialog.Builder(this).setTitle(title).setSingleChoiceItems(heights,(percent-100)/5,(dialog,index) -> {
                    settings.setHeightPercent(landscape,100+index*5); dialog.dismiss(); render();
                }).setNegativeButton(t("取消","Cancel"),null).show());
        }
        LinearLayout keyStyle=group(t("按键样式","Key style"));
        segments(keyStyle,new String[]{"auto","flat","legacy"},new String[]{t("自动","Auto"),t("扁平","Flat"),t("经典","Classic")},settings.keyStyle(),"settings.keyStyle.",value -> { settings.setKeyStyle(value); render(); });
        LinearLayout themes=group(t("宠物与键盘配色","Pets & keyboard colors")); link(themes,KeyboardIcon.PAW,"pets",settings.petRotation().size()+" / "+KeyboardTheme.ALL.length);
        themes.addView(new View(this),new LinearLayout.LayoutParams(-1,dp(12)));
        for(int start=0;start<KeyboardTheme.ALL.length;start+=3) {
            LinearLayout line=new LinearLayout(this); line.setOrientation(LinearLayout.HORIZONTAL);
            for(int i=start;i<Math.min(start+3,KeyboardTheme.ALL.length);i++) {
                KeyboardTheme theme=KeyboardTheme.ALL[i]; KeyboardTheme.Palette palette=theme.palette(this); boolean selected=theme.id.equals(settings.getTheme());
                LinearLayout tile=column(); tile.setTag("settings.theme."+theme.id); tile.setPadding(dp(9),dp(9),dp(9),dp(9)); tile.setGravity(Gravity.CENTER);
                GradientDrawable tileShape=shape(palette.background,11); if(selected) tileShape.setStroke(dp(2),palette.accent); tile.setBackground(tileShape);
                TextView glyph=text(theme.id.equals("apple")?"●":theme.glyph,28,palette.ink,false); glyph.setGravity(Gravity.CENTER); tile.addView(glyph);
                TextView name=text(theme.id.equals("apple")?t("原生","Native"):theme.title,12,palette.ink,true); name.setGravity(Gravity.CENTER); tile.addView(name);
                LinearLayout swatches=new LinearLayout(this); int[] colors={palette.key,palette.functional,palette.accent};
                for(int c:colors) { View swatch=new View(this); swatch.setBackground(shape(c,3)); LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(0,dp(10),1); frame.setMargins(dp(2),0,dp(2),0); swatches.addView(swatch,frame); }
                LinearLayout.LayoutParams strip=new LinearLayout.LayoutParams(-1,dp(10)); strip.topMargin=dp(7); tile.addView(swatches,strip);
                tile.setSelected(selected); tile.setContentDescription(t("配色：","Color: ")+name.getText()+(selected?t("，已选择",", selected"):"")); clickable(tile,() -> { settings.setTheme(theme.id); render(); });
                LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(0,-2,1); frame.setMargins(i==start?0:dp(8),0,0,0); line.addView(tile,frame);
            }
            LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,-2); frame.setMargins(dp(12),0,dp(12),dp(10)); themes.addView(line,frame);
        }
    }
    private String[] pluginInfo(OfficialPluginStore.Entry entry) {
        switch(entry.id) {
            case "builtin.apple-translation":return new String[]{t("实时翻译","Live translation"),t("边打边译，在手机上完成","Translate as you type, on the phone")};
            case "builtin.ask":return new String[]{t("快问快答","Quick answers"),t("写下问题，得到简短的回答","Write a question, get a short answer")};
            case "builtin.polisher":return new String[]{t("润色","Polish"),t("润色文字，保持原意","Polish writing, keep the meaning")};
            case "builtin.poem":return new String[]{t("作诗","Poetry"),t("藏头、律绝与现代诗","Acrostics, classical and modern verse")};
            case "builtin.art":return new String[]{t("字符画","Text art"),t("用方块或字符画出图案","Draw pictures with blocks or characters")};
            case "builtin.fly-chord-learning":return new String[]{t("并击","Chords"),t("双手同时滑动，一次打出一个音节","Slide both thumbs to type a syllable")};
            default:return new String[]{entry.name,t("XSIME官方","Official")};
        }
    }
    private KeyboardIcon pluginIcon(OfficialPluginStore.Entry entry) {
        switch(entry.legacyID) { case "translate":return KeyboardIcon.TRANSLATE;case "ask":return KeyboardIcon.CHAT_QUESTION;case "polish":return KeyboardIcon.MAGIC_WAND;
            case "poem":return KeyboardIcon.BOOK;case "art":return KeyboardIcon.GRID_9;case "chord":return KeyboardIcon.SLIDERS;default:return KeyboardIcon.PUZZLE; }
    }
    /** What is on comes first; every card says where it stands and offers the one next step. */
    private void plugins(String kind) {
        java.util.ArrayList<OfficialPluginStore.Entry> on=new java.util.ArrayList<>(),rest=new java.util.ArrayList<>();
        for(OfficialPluginStore.Entry entry:officialPlugins.entries()) if(kind.equals(entry.catalog.optString("kind"))) (officialPlugins.state(entry).enabled?on:rest).add(entry);
        if(on.isEmpty() && rest.isEmpty()) { note(t("插件目录不可用，请重新安装应用。","Plugin catalog unavailable. Please reinstall the app.")); return; }
        pluginCards(t("已启用","On"),on); pluginCards(on.isEmpty()?t("全部插件","All plugins"):t("更多插件","More plugins"),rest);
    }
    private void pluginCards(String title,java.util.List<OfficialPluginStore.Entry> entries) {
        if(entries.isEmpty()) return;
        TextView label=text(title,13,secondary,false); label.setPadding(dp(16),dp(20),dp(16),dp(8)); content.addView(label);
        int columns=getResources().getConfiguration().fontScale>1.3f?1:2; LinearLayout line=null;
        for(int i=0;i<entries.size();i++) {
            if(i%columns==0) { line=new LinearLayout(this); LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,-2); frame.topMargin=i==0?0:dp(12); content.addView(line,frame); }
            LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(0,-1,1); frame.setMarginStart(i%columns==0?0:dp(12)); line.addView(pluginCard(entries.get(i)),frame);
        }
        if(entries.size()%columns!=0) { LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(0,-1,1); frame.setMarginStart(dp(12)); line.addView(new android.widget.Space(this),frame); }
    }
    private View pluginCard(OfficialPluginStore.Entry entry) {
        OfficialPluginStore.State state=officialPlugins.state(entry); String[] info=pluginInfo(entry); boolean busy=entry.id.equals(installingPlugin); String tag="settings.plugin."+entry.legacyID;
        LinearLayout tile=column(); tile.setTag(tag); tile.setPadding(dp(14),dp(14),dp(14),dp(14)); tile.setBackground(shape(card,18));
        LinearLayout top=new LinearLayout(this); top.setGravity(Gravity.CENTER_VERTICAL); FrameLayout symbol=new FrameLayout(this); symbol.setBackground(shape((accent&0x00FFFFFF)|0x21000000,11));
        symbol.addView(icon(pluginIcon(entry),accent,22),new FrameLayout.LayoutParams(dp(22),dp(22),Gravity.CENTER)); top.addView(symbol,new LinearLayout.LayoutParams(dp(40),dp(40)));
        top.addView(new View(this),new LinearLayout.LayoutParams(0,1,1));
        if(state.installed) {
            TextView menu=text("⋯",22,secondary,true); menu.setGravity(Gravity.CENTER); menu.setMinWidth(dp(48)); menu.setMinHeight(dp(48)); menu.setTag(tag+".menu"); menu.setContentDescription(info[0]+t("：更多",": more"));
            clickable(menu,() -> confirm(t("卸载“","Remove “")+info[0]+"”？",t("你的配置、词库和文档都会保留，可以随时恢复。","Your settings, dictionaries and documents are kept. You can restore it at any time."),t("卸载","Remove"),() -> {
                try { officialPlugins.uninstall(entry); } catch(Exception error) { message(error); } render(); }));
            top.addView(menu);
        }
        tile.addView(top); TextView name=text(info[0],17,ink,true); name.setPadding(0,dp(10),0,dp(3)); tile.addView(name);
        TextView tagline=text(info[1],12,secondary,false); tagline.setMinLines(2); tile.addView(tagline);
        LinearLayout where=new LinearLayout(this); where.setGravity(Gravity.CENTER_VERTICAL); where.setPadding(0,dp(8),0,0); View dot=new View(this); dot.setBackground(shape(state.enabled?0xFF34C759:state.installed?0xFFFF9F0A:secondary,4)); where.addView(dot,new LinearLayout.LayoutParams(dp(7),dp(7)));
        TextView status=text(state.enabled?t("已启用","On"):state.installed?t("未启用","Off"):entry.bundled?t("已卸载","Removed"):t("未下载","Not downloaded"),12,secondary,false); status.setPadding(dp(6),0,0,0); where.addView(status); tile.addView(where);
        String action=busy?t("正在安装…","Installing…"):!state.installed?(entry.bundled?t("恢复","Restore"):t("下载","Download")):state.enabled?t("停用","Turn off"):t("启用","Turn on");
        button(tile,action,tag+(state.installed?".enabled":".install"),false,() -> {
            if(state.installed) { try { officialPlugins.setEnabled(entry,!state.enabled); } catch(Exception error) { message(error); } render(); return; }
            if(installingPlugin!=null) return;
            installingPlugin=entry.id; render();
            documents.execute(() -> {
                Exception failure=null;
                try { officialPlugins.install(entry); } catch(Exception error) { failure=error; }
                final Exception result=failure;
                runOnUiThread(() -> { if(destroyed) return; installingPlugin=null; if(result!=null) message(result); render(); });
            });
        }).setSelected(state.enabled);
        return tile;
    }
    private void chords() {
        LinearLayout instructions=group(t("双手滑动并击","Two-thumb slide chords"));
        paragraph(instructions,t("每手：起点＋终点。途中经过键不计入；双手全部松开时提交。划回起点恢复单键。","Each hand uses its start and end key. Keys crossed along the way do not count. Release both hands to commit; slide back to the start to restore a single key."));
        LinearLayout layouts=group(t("键位布局","Keyboard layout"));
        segments(layouts,new String[]{"orthogonal","splitOrthogonal"},new String[]{t("并击矩阵","Chord grid"),t("分离并击","Split chords")},settings.getLayout(),"settings.layout.",id -> { settings.setLayout(id); render(); }); preview(layouts);
        row(layouts,KeyboardIcon.KEYBOARD,t("返回标准键盘","Use standard keyboard"),null,null,"settings.chords.standard",() -> { settings.setLayout("qwerty"); render(); });
        ChordProfile current=new ChordProfileStore(this).profile(settings.chordProfile());
        LinearLayout profile=group(t("并击方案","Chord map"));
        row(profile,KeyboardIcon.SLIDERS,current.id.equals(ChordProfile.BUILT_IN)?t("默认并击","Default chords"):current.name,t("更换、修改或导入","Change, edit or import"),null,"settings.open.chordProfiles",() -> startActivity(new android.content.Intent(this,ChordProfilesActivity.class)));
        row(profile,KeyboardIcon.BOOK,t("查看全部 "+current.entries.size()+" 条映射","View all "+current.entries.size()+" mappings"),null,null,"settings.chords.mappings",() -> navigate("mappings"));
        for(ChordProfile.Entry entry:current.entries.subList(0,Math.min(3,current.entries.size())))
            row(profile,null,entry.keys.toUpperCase(java.util.Locale.ROOT)+"  →  "+entry.output,null,null,"settings.chords.example."+entry.keys,null);
    }
    private void mappings() {
        ChordProfile current=new ChordProfileStore(this).profile(settings.chordProfile());
        LinearLayout group=group(t(current.entries.size()+" 条映射",current.entries.size()+" mappings")); StringBuilder table=new StringBuilder();
        for(ChordProfile.Entry entry:current.entries) table.append(entry.keys).append("  →  ").append(entry.output).append("  ·  ").append(entry.input).append('\n');
        TextView view=text(table.toString(),16,ink,false); view.setTypeface(Typeface.MONOSPACE); view.setTextIsSelectable(true); view.setPadding(dp(16),dp(16),dp(16),dp(16)); group.addView(view);
    }
    private void translation() {
        LinearLayout directions=group(t("翻译方向","Translation direction"));
        for(String id:new String[]{"auto","zh-en","en-zh"}) choice(directions,directionName(id),null,"settings.translation."+id,settings.getTranslationDirection().equals(id),() -> { settings.setTranslationDirection(id); render(); });
        LinearLayout dictionary=group(t("本机词典","On-device dictionary")); row(dictionary,KeyboardIcon.BOOK,"CC-CEDICT",t("随应用安装 · 125,166 条原始词条","Bundled · 125,166 source entries"),t("已准备好","Ready"),"settings.translation.dictionary",null);
        LinearLayout legal=group(t("词典许可","Dictionary license")); row(legal,KeyboardIcon.BOOK,"CC BY-SA 4.0",null,null,"settings.translation.license",() -> openLicense("CC-CEDICT-CC-BY-SA-4.0.txt"));
    }
    private void ai() {
        LinearLayout assistants=group(t("个性化助手","Personal assistants"));
        row(assistants,KeyboardIcon.CHAT_QUESTION,t("助手与快捷入口","Assistants & shortcut bar"),t("自定义提示词、显示入口和排序","Custom prompts, visible entries and order"),null,"settings.ai.assistants",() -> navigate("assistant"));
        account.aiServices();
        OpenAiSettings comet=new OpenAiSettings(this); OpenAiSettings.Snapshot profile=comet.own();
        LinearLayout remote=group(t("自己的服务","Your own service"));
        row(remote,KeyboardIcon.MAGIC_WAND,t("联网 AI","Online AI"),profile.baseURL,profile.enabled?t("已启用","Enabled"):t("未启用","Off"),"settings.ai.comet",null);
        note(t("点执行时，这一次缓冲区里的文字会发给你填写的 AI 服务。平时打字不联网，密码框里不能用 AI。","Run sends the text now in the Buffer to the AI service you enter here. Ordinary typing stays offline, and AI is off in password fields."));
        LinearLayout configuration=group(t("连接设置","Connection settings"));
        EditText address=aiField(configuration,t("API 地址","API URL"),profile.baseURL,"settings.ai.base_url",false); address.setHint("https://api.deepseek.com");
        EditText model=aiField(configuration,t("模型","Model"),profile.model,"settings.ai.comet.model",false);
        EditText key=aiField(configuration,"API Key","","settings.ai.comet.key",true);
        key.setHint(profile.hasKey()?t("已安全保存；留空保留现有密钥","Saved securely; leave blank to keep"):t("输入 API Key","Enter API key"));
        boolean[] enabled={profile.enabled},translation={profile.translation};
        toggle(configuration,t("启用联网 AI","Enable online AI"),"settings.ai.comet.enabled",enabled[0],value -> enabled[0]=value);
        toggle(configuration,t("实时翻译也使用 AI","Use AI for live translation"),"settings.ai.comet.translation",translation[0],value -> translation[0]=value);
        TextView status=text("",14,secondary,false); status.setPadding(dp(16),dp(8),dp(16),dp(8)); status.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE); configuration.addView(status);
        row(configuration,KeyboardIcon.CHECK,t("保存设置","Save settings"),null,null,"settings.ai.comet.save",() -> {
            try {
                comet.save(address.getText().toString(),model.getText().toString(),key.getText().toString(),enabled[0],translation[0]);
                key.setText(""); show("ai");
                android.widget.Toast.makeText(this,t("AI 设置已保存","AI settings saved"),android.widget.Toast.LENGTH_SHORT).show();
            } catch(OpenAiChatCodec.Failure error) { status.setText(error.getMessage()); }
        });
        row(configuration,null,t("移除密钥并关闭联网 AI","Remove key and disable online AI"),null,null,"settings.ai.comet.clear",() -> {
            try { comet.clear(); key.setText(""); show("ai"); }
            catch(OpenAiChatCodec.Failure error) { status.setText(error.getMessage()); }
        });
        note(t("密钥加密保存在这台手机上，不进备份。","The key is stored encrypted on this phone and is not backed up."));
        if(!BuildConfig.DEBUG) return;
        // A stand-in for tests on a developer's phone; it never writes anything real.
        LinearLayout service=group(t("本机演示","Local demo")); row(service,KeyboardIcon.MAGIC_WAND,t("本机演示服务","On-device demo service"),"OpenAI Chat Completions · Mock",null,"settings.ai.service",null);
        toggle(service,t("启用 AI Mock","Enable AI Mock"),"settings.ai_mock_enabled",settings.isAiMockEnabled(),settings::setAiMockEnabled);
        row(service,null,t("模型","Model"),OpenAiChatCodec.MOCK_MODEL,null,"settings.ai.model",null);
        row(service,null,t("接口格式","Interface format"),"/v1/chat/completions",null,"settings.ai.format",null);
        row(service,null,t("回复方式","Reply format"),null,t("流式 SSE","Streaming SSE"),"settings.ai.stream",null);
    }

    private void pets() {
        java.util.Set<String> chosen=settings.petRotation(); LinearLayout list=group(t("轻点宠物时轮换","Take turns when the pet is tapped"));
        for(KeyboardTheme theme:KeyboardTheme.ALL) toggle(list,(theme.id.equals("apple")?"":theme.glyph+" ")+theme.title+(PetClip.moves(theme.id)?t(" · 会动"," · Animated"):""),"settings.pet."+theme.id,chosen.contains(theme.id),on -> { if(!settings.rotatePet(theme.id,on)) { message(t("至少留一只宠物","Keep at least one pet")); render(); } });
    }
    private void poem() {
        PluginOptions store=new PluginOptions(this); org.scholay.rimes.core.Poem.Library library=store.library();
        LinearLayout cards=group(t("词卡","Word cards"));
        for(org.scholay.rimes.core.Poem.Card card:library.cards) row(cards,null,card.name,String.join(" ",card.words),null,"settings.poem.card."+card.id,() -> editPoem(false,card.id));
        row(cards,KeyboardIcon.PLUS,t("添加词卡","Add a word card"),null,null,"settings.poem.card.add",() -> editPoem(false,null));
        LinearLayout forms=group(t("自己的句式","Own forms"));
        for(org.scholay.rimes.core.Poem.Pattern form:library.patterns) row(forms,null,form.name,form.instruction,null,"settings.poem.form."+form.id,() -> editPoem(true,form.id));
        row(forms,KeyboardIcon.PLUS,t("添加句式","Add a form"),null,null,"settings.poem.form.add",() -> editPoem(true,null));
        LinearLayout builtIn=group(t("内置句式","Built-in forms")); for(org.scholay.rimes.core.Poem.Pattern form:org.scholay.rimes.core.Poem.BUILT_IN) row(builtIn,null,form.name,form.instruction,null,null,null);
    }
    /** One dialog for a poem form or a word card; id is null for a new one. */
    private void editPoem(boolean form,String id) {
        PluginOptions store=new PluginOptions(this); org.scholay.rimes.core.Poem.Library library=store.library(); org.scholay.rimes.core.Poem.Pattern pattern=null; org.scholay.rimes.core.Poem.Card card=null;
        for(org.scholay.rimes.core.Poem.Pattern item:library.patterns) if(form && item.id.equals(id)) pattern=item; for(org.scholay.rimes.core.Poem.Card item:library.cards) if(!form && item.id.equals(id)) card=item;
        LinearLayout fields=column(); fields.setPadding(dp(8),dp(8),dp(8),0); EditText name=aiField(fields,form?t("名称，如“七绝”","Name, for example “Quatrain”"):t("名称，如“春日”","Name, for example “Spring”"),pattern!=null?pattern.name:card!=null?card.name:"","settings.poem.name",false);
        EditText body=aiField(fields,form?t("格式要求，如“每句以‘你’结尾”","The form, for example “every line ends with ‘you’”"):t("词语，用空格或逗号分隔","Words, separated by spaces or commas"),pattern!=null?pattern.instruction:card!=null?String.join(" ",card.words):"","settings.poem.body",false);
        body.setSingleLine(false); body.setMinLines(3); body.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_FLAG_MULTI_LINE); body.getLayoutParams().height=dp(100);
        EditText count=form?aiField(fields,t("即兴时的句数，空着就不限","Lines when improvising, empty for any"),pattern==null || pattern.lines<1?"":String.valueOf(pattern.lines),"settings.poem.lines",false):null; if(count!=null) { count.setInputType(InputType.TYPE_CLASS_NUMBER); count.setFilters(new android.text.InputFilter[]{new android.text.InputFilter.LengthFilter(2)}); }
        ScrollView scroll=new ScrollView(this); scroll.addView(fields); String known=id==null?org.scholay.rimes.core.Poem.newID():id;
        android.app.AlertDialog.Builder builder=new android.app.AlertDialog.Builder(this).setTitle(form?t("句式","Form"):t("词卡","Word card")).setView(scroll).setNegativeButton(t("取消","Cancel"),null).setPositiveButton(t("保存","Save"),null);
        if(id!=null) builder.setNeutralButton(t("删除","Delete"),(dialog,which) -> { library.patterns.removeIf(item -> item.id.equals(id)); library.cards.removeIf(item -> item.id.equals(id)); store.library(library); render(); });
        android.app.AlertDialog dialog=builder.create(); dialog.setOnShowListener(d -> dialog.getButton(android.app.AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            String title=name.getText().toString().trim(),text=body.getText().toString().trim(); java.util.List<String> words=org.scholay.rimes.core.Poem.Card.split(text);
            if(title.isEmpty() || !form && words.isEmpty()) { message(form?t("请填写名称","Enter a name"):t("请填写名称和至少一个词语","Enter a name and at least one word")); return; }
            if(form) { org.scholay.rimes.core.Poem.Pattern next=new org.scholay.rimes.core.Poem.Pattern(known,title,text,count.getText().length()==0?0:Integer.parseInt(count.getText().toString())); int at=-1; for(int i=0;i<library.patterns.size();i++) if(library.patterns.get(i).id.equals(known)) at=i; if(at<0) library.patterns.add(next); else library.patterns.set(at,next); }
            else { org.scholay.rimes.core.Poem.Card next=new org.scholay.rimes.core.Poem.Card(known,title,words); int at=-1; for(int i=0;i<library.cards.size();i++) if(library.cards.get(i).id.equals(known)) at=i; if(at<0) library.cards.add(next); else library.cards.set(at,next); }
            store.library(library); dialog.dismiss(); render();
        })); dialog.show();
    }
    private void assistant() {
        AssistantSettings store=new AssistantSettings(this); AssistantSettings.Snapshot library=store.snapshot();
        LinearLayout presets=group(t("我的助手","My assistants"));
        row(presets,KeyboardIcon.CHAT_QUESTION,t("新建助手","New assistant"),null,null,"settings.assistant.new",() -> editAssistant(null));
        for(AssistantSettings.Preset preset:library.presets) {
            row(presets,KeyboardIcon.CHAT_QUESTION,preset.name,preset.placeholder,null,"settings.assistant."+preset.id,() -> {
                String[] actions={t("编辑","Edit"),t("删除","Delete")};
                new android.app.AlertDialog.Builder(this).setTitle(preset.name).setItems(actions,(dialog,index) -> {
                    if(index==0) editAssistant(preset);
                    else new android.app.AlertDialog.Builder(this).setMessage(t("删除这个助手？","Delete this assistant?"))
                        .setNegativeButton(android.R.string.cancel,null).setPositiveButton(android.R.string.ok,(d,w) -> { store.remove(preset.id); render(); }).show();
                }).show();
            });
        }
        LinearLayout starters=group(t("助手模板","Assistant starters"));
        try (java.io.InputStream input=getAssets().open("assistant-starters.json")) {
            java.io.ByteArrayOutputStream bytes=new java.io.ByteArrayOutputStream(); byte[] block=new byte[4096]; int length;
            while((length=input.read(block))!=-1) { bytes.write(block,0,length); if(bytes.size()>65536) throw new java.io.IOException("Starter catalog too large"); }
            org.json.JSONArray templates=new org.json.JSONObject(bytes.toString("UTF-8")).getJSONArray("starters");
            for(int i=0;i<templates.length();i++) {
                org.json.JSONObject template=templates.getJSONObject(i);
                String zh=template.getString("nameZH"),en=template.getString("nameEN");
                if(library.presets.stream().anyMatch(p -> p.name.equals(zh)||p.name.equals(en))) continue;
                String name=t(zh,en),instruction=t(template.getString("instructionZH"),template.getString("instructionEN")),hint=t(template.getString("placeholderZH"),template.getString("placeholderEN"));
                row(starters,KeyboardIcon.CHAT_QUESTION,name,t(template.getString("taglineZH"),template.getString("taglineEN")),t("添加","Add"),"settings.assistant.starter."+template.getString("id"),() -> {
                    try { AssistantSettings.Preset preset=AssistantSettings.create(name,instruction,hint); store.save(preset);render(); }
                    catch(Exception error) { android.widget.Toast.makeText(this,error.getMessage(),android.widget.Toast.LENGTH_LONG).show(); }
                });
            }
        } catch(Exception error) { paragraph(starters,t("模板暂时不可用，仍可创建自定义助手。","Starters unavailable; custom assistants can still be created.")); }
        LinearLayout bar=group(t("键盘快捷入口","Keyboard shortcut bar"));
        java.util.List<String> all=new java.util.ArrayList<>(AssistantSettings.BUILT_INS);
        for(AssistantSettings.Preset preset:library.presets) all.add(preset.id);
        java.util.Map<String,String> names=new java.util.HashMap<>();
        for(String id:all) {
            AssistantSettings.Preset preset=library.preset(id);
            String name=preset!=null?preset.name:id.equals("translate")?t("翻译","Translate"):id.equals("ask")?t("快问","Ask"):id.equals("polish")?t("润色","Polish"):id.equals("poem")?t("作诗","Poem"):t("画画","Art"); names.put(id,name);
            toggle(bar,name,"settings.assistant.entrance."+id,library.entrance.contains(id),enabled -> { store.entrance(id,enabled); render(); });
        }
        LinearLayout order=group(t("入口顺序","Shortcut order"));
        for(int i=0;i<library.entrance.size();i++) {
            String id=library.entrance.get(i);
            row(order,null,(i+1)+" · "+names.get(id),t("点按调整顺序","Tap to reorder"),null,"settings.assistant.order."+id,() -> {
                new android.app.AlertDialog.Builder(this).setItems(new String[]{t("向前移动","Move earlier"),t("向后移动","Move later")},(dialog,index) -> { store.move(id,index==0?-1:1); render(); }).show();
            });
        }
    }
    private void editAssistant(AssistantSettings.Preset preset) {
        LinearLayout fields=column();
        EditText name=aiField(fields,t("名称","Name"),preset==null?"":preset.name,"settings.assistant.name",false);
        EditText instruction=aiField(fields,t("提示词","Instruction"),preset==null?"":preset.instruction,"settings.assistant.instruction",false);
        instruction.setSingleLine(false); instruction.setMinLines(4); instruction.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_FLAG_MULTI_LINE|InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        instruction.getLayoutParams().height=dp(130);
        EditText hint=aiField(fields,t("输入提示（可选）","Placeholder (optional)"),preset==null?"":preset.placeholder,"settings.assistant.placeholder",false);
        ScrollView scroll=new ScrollView(this); scroll.addView(fields);
        android.app.AlertDialog dialog=new android.app.AlertDialog.Builder(this).setTitle(t("AI 助手","AI assistant")).setView(scroll)
            .setNegativeButton(t("取消","Cancel"),null).setPositiveButton(t("保存","Save"),null).create();
        dialog.setOnShowListener(d -> dialog.getButton(android.app.AlertDialog.BUTTON_POSITIVE).setOnClickListener(v -> {
            try {
                AssistantSettings.Preset edited=preset==null?AssistantSettings.create(name.getText().toString(),instruction.getText().toString(),hint.getText().toString())
                    :new AssistantSettings.Preset(preset.id,name.getText().toString(),instruction.getText().toString(),hint.getText().toString());
                new AssistantSettings(this).save(edited); dialog.dismiss(); render();
            } catch(IllegalArgumentException error) { android.widget.Toast.makeText(this,error.getMessage(),android.widget.Toast.LENGTH_LONG).show(); }
        }));
        dialog.show();
    }

    private void data() {
        LinearLayout learning=group(t("用户词库","Learned words")); toggle(learning,getString(R.string.learning),"settings.learning",settings.isLearningEnabled(),settings::setLearningEnabled);
        LinearLayout next=group(t("联想学习","Learned associations"));
        row(next,KeyboardIcon.TRASH,t("清除联想学习记录","Clear learned associations"),null,null,"settings.associations.clear",() -> confirm(t("清除联想学习记录？","Clear learned associations?"),
                t("只清除记住的词语搭配，用户词库和设置保持不变。此操作无法撤销。","Only learned word pairs are removed; learned words and settings stay. This cannot be undone."),t("清除","Clear"),() -> AssociationStore.clear(this,() -> { if(!isDestroyed()) message(t("联想学习记录已清除","Learned associations cleared")); })));
        LinearLayout local=group(t("本机数据","Local data")); paragraph(local,t("用户词库位于应用私有目录，排除系统备份。覆盖升级会保留词库、方案偏好和设置。\n\nBuffer 只保留本次草稿，换框或关闭键盘后清空。这里不保存完整输入历史，也不保存 AI 请求或试打文字。","Learned words stay in the app’s private directory, excluded from system backup. Updating preserves words, scheme preferences and settings.\n\nBuffer holds the current draft and clears when the field changes or the keyboard closes. Full typing history, AI requests and playground text are not saved."));
    }
    private void privacy() {
        LinearLayout input=group(t("输入与学习","Typing & learning")); paragraph(input,getString(R.string.privacy)+"\n\n"+getString(R.string.learning_detail));
        LinearLayout clipboard=group(t("本地剪贴板","Local clipboard")); paragraph(clipboard,t("胶囊里的“剪贴板”只在主动点“收录当前文字”后保存文字，不自动监听。最多 40 条、总共 128 KiB、单条 16 KiB，保存在本机私有且不参与备份的目录。可逐条删除或清空；缓冲区开着时点条目加入缓冲区，结果确认后再插入；缓冲区关着时点条目直接上屏；当前若启用实时 AI 翻译，会自动翻译已确认的原文。密码和私密输入框禁用。在键盘上点“胶囊”打开。","Tap Capsule on the keyboard to open the clipboard. Only Collect current text saves a record; there is no monitoring. Up to 40 entries, 128 KiB total and 16 KiB each stay in private device-only storage, excluded from backup. Delete entries or clear history. Tapping an entry adds it to Buffer while Buffer is on, and inserts it into the app while Buffer is off; enabled live AI translation automatically translates confirmed source. Insert the result explicitly when ready. Password and private fields disable this feature."));
        LinearLayout kept=group(t("胶囊笔记","Capsule notes")); paragraph(kept,t("胶囊里的“笔记”是你自己存下、留着再用的文字，最多 200 条，每条不超过缓冲区的上限。它们只在这台手机上，保存在本机私有且不参与备份的目录，不同步，也不发往任何地方；卸载应用会一并删除。","Notes in Capsule are texts you keep to use again: up to 200, each within the Buffer’s limit. They stay on this phone only, in private storage excluded from backup; they are not synced or sent anywhere, and uninstalling the app deletes them."));
        LinearLayout plugins=group(t("翻译与 AI","Translation & AI")); paragraph(plugins,t("翻译默认查阅本机 CC-CEDICT 词典。联网 AI 需在 AI 服务中配置并启用。实时翻译自动处理已确认的缓冲区原文；若开启 AI 翻译，会自动发送本次原文给已配置的服务，其他 AI 插件需点执行。只有主动点“粘贴剪贴板文字”才读取当前文字到缓冲区，不监听剪贴板，不读取联系人或完整输入历史。结果只有点发送后进入当前输入框。","Translation defaults to bundled CC-CEDICT lookup. Online AI requires explicit configuration and enabling. Live translation runs on confirmed Buffer input; enabling AI translation sends that source automatically to the configured provider. Other AI plugins require Run. An explicit Paste clipboard text tap reads the current text into Buffer; there is no clipboard monitoring, contacts or full typing-history access. Results enter the current field only after you insert them."));
        LinearLayout service=group(t("犀术账号与犀术AI","XSIME account & XSIME AI")); paragraph(service,t("使用犀术AI 时，你发送的内容由阿里云生成回答，对话保存在服务器上。在自己的设备之间传的文字和同步的设置，在设备上加密，服务器看不到内容。存什么、存多久，见《隐私说明》。","When you use XSIME AI, Alibaba Cloud generates the answer from what you send, and the conversation is kept on the server. Text sent between your devices and synced settings are encrypted on the device; the server cannot read them. See the privacy notice for what is kept and for how long."));
        row(service,null,t("《隐私说明》","Privacy notice"),null,null,"settings.privacy.service",() -> { if(!UserAccount.open(this,AccountPages.PRIVACY)) message(t("没有可用的浏览器","No browser is available.")); });
        LinearLayout legal=group(t("开源软件与资源","Open-source software & resources")); row(legal,KeyboardIcon.BOOK,t("第三方许可","Third-party licenses"),null,null,"settings.privacy.licenses",() -> navigate("licenses"));
    }
    private void licenses() {
        LinearLayout list=group(t("随应用提供的许可证","Licenses bundled with the app"));
        try { String[] files=getAssets().list("licenses"); if(files!=null) { java.util.Arrays.sort(files); for(String file:files) row(list,KeyboardIcon.BOOK,file,null,null,"settings.license."+file,() -> openLicense(file)); } }
        catch(java.io.IOException error) { paragraph(list,t("许可列表暂不可用，请返回重试。","The license list is unavailable. Return and try again.")); }
    }
    private void openLicense(String name) { license=name; navigate("license"); }
    private void document() {
        LinearLayout group=group(t("许可文本","License text")); TextView body=text(t("正在读取…","Loading…"),14,ink,false); body.setTextIsSelectable(true); body.setPadding(dp(16),dp(16),dp(16),dp(16)); group.addView(body);
        long generation=documentGeneration; String filename=license;
        if(filename==null || filename.contains("/") || filename.contains("..")) { body.setText(t("许可不可用","License unavailable")); return; }
        documents.execute(() -> {
            String value;
            try(InputStream input=getAssets().open("licenses/"+filename);java.io.ByteArrayOutputStream bytes=new java.io.ByteArrayOutputStream()) {
                byte[] block=new byte[8192]; int count; while((count=input.read(block))!=-1) { if(bytes.size()+count>262144) throw new java.io.IOException("License too large"); bytes.write(block,0,count); }
                value=new String(bytes.toByteArray(),StandardCharsets.UTF_8);
            } catch(java.io.IOException error) { value=t("许可暂不可用，请返回重试。","License unavailable. Return and try again."); }
            String result=value; runOnUiThread(() -> { if(!destroyed && generation==documentGeneration && page.equals("license")) body.setText(result); });
        });
    }
}
