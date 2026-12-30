package org.scholay.rimes.android;

import android.Manifest;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.provider.Settings;
import android.text.InputType;
import android.text.TextUtils;
import android.text.format.DateUtils;
import android.view.Gravity;
import android.view.View;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.Switch;
import android.widget.TextView;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import org.json.JSONArray;
import org.json.JSONObject;

/**
 * The user's own devices on the app's pages, as on the iPhone: 我的设备 with pairing by scan, 信箱
 * and 设置同步. Everything here is between devices of one account, and nothing that arrives is used
 * until the user takes it.
 */
final class DevicePages implements UserAccount.Listener {
    static final String DEVICES="devices",DEVICE="devices.one",PAIR="devices.pair",PROTECTION="devices.protection",TEXT="inbox.text",SYNC="sync",EXPLANATION="sync.explanation";
    private static final int CAMERA=3101,ROWS=50;
    private final SetupActivity page;
    private final UserAccount account;
    private final DeviceInbox inbox;
    /** What the pages show now. */
    private DeviceState drawn; private List<DeviceInbox.Item> listed; private String pairing="";
    /** The device or the text whose page is open. */
    String device,text;
    /** New when 信箱 showed them. Showing them makes them seen, and the dots stay until the user leaves. */
    private final Set<String> fresh=new HashSet<>();
    /** The beginnings of the texts whose rows were on the screen. */
    private final Map<String,DeviceInbox.Preview> previews=new HashMap<>();
    private int rows=ROWS;
    private boolean offered;
    private boolean visible,asking,refused,clearing;
    /** The page of a text is open, and which texts there are has not been read yet. */
    private boolean awaited;
    private Boolean wanted;

    DevicePages(SetupActivity page) { this.page=page; account=UserAccount.of(page); inbox=account.inbox(); }
    void start() { visible=true; account.observe(this); String shown=page.shownPage(); opened(shown); if(!account.devices().equals(drawn)) devicesChanged(); if(!inbox.items().equals(listed) || awaited) inboxChanged(); else if(page.showsInbox()) see(); }
    void stop() { visible=false; account.forget(this); }
    static boolean shows(String name) { return name.equals(DEVICES) || name.equals(DEVICE) || name.equals(PAIR) || name.equals(PROTECTION) || name.equals(TEXT) || name.equals(SYNC) || name.equals(EXPLANATION); }
    /** A page has come into view. The owner may have made the user a member since the service was last asked. */
    void opened(String shown) { if(shown.equals(DEVICES)) account.showDevices(); else if(shown.equals(SYNC)) account.show(); }
    /** @param next what is shown instead. */
    void left(String shown,String next) {
        if(shown.equals(PAIR) && !next.equals(PAIR)) { asking=false; pairing=""; account.closePairing(); }
    }
    void leftInbox() { fresh.clear(); rows=ROWS; }
    private String t(String chinese,String english) { return page.t(chinese,english); }
    private JSONObject words() { return account.words(); }
    private int orange() { return AccountPages.orange(page.dark()); }

    @Override public void accountChanged() { if(page.shownPage().equals("hub") && offered!=(account.state().signedIn() || !inbox.items().isEmpty())) page.redraw(); }
    @Override public void devicesChanged() {
        String shown=page.shownPage();
        // The camera and what it waits for stay where they are until the pairing is a step further.
        if(shown.equals(PAIR)) { if(!pairing.equals(step())) page.redraw(); return; }
        if(shown.equals(DEVICES) || shown.equals(DEVICE) || shown.equals(SYNC) || shown.equals("settings") || shown.equals("me") || page.showsInbox()) page.redraw();
    }
    @Override public void inboxChanged() {
        String shown=page.shownPage(); listed=inbox.items();
        if(shown.equals(TEXT) && awaited) page.redraw();
        if(shown.equals(PAIR) || shown.equals(TEXT)) return;
        // The number on the tab 插件 is on every page, but none is drawn anew while the user may be typing in it.
        if(page.showsInbox() || shown.equals("hub") && offered!=(account.state().signedIn() || !listed.isEmpty())) page.redraw(); else page.countUnread();
    }

    // 我的 and 设置

    void meRow() {
        DeviceState state=drawn=account.devices(); LinearLayout group=page.group();
        page.row(group,KeyboardIcon.COMPUTER,t("我的设备","My devices"),null,state.signedIn && state.recipients>0?t("已配对 "+state.recipients+" 台",state.recipients+" paired"):null,"me.devices",() -> page.navigate(DEVICES));
    }
    void syncRow(LinearLayout group) {
        DeviceState state=drawn=account.devices(); page.row(group,KeyboardIcon.SYNC,t("设置同步","Settings sync"),null,summary(state),"settings.open.sync",() -> page.navigate(SYNC));
    }
    private String summary(DeviceState state) {
        if(!state.signedIn) return null;
        switch(state.sync) {
            case "working":case "upToDate":return t("已打开","On");
            // Only what the user can do something about. The rest goes on by itself, or is for members.
            case "waitingForKey":return t("需要处理","Needs attention");
            case "failed":return state.needsReset?t("需要处理","Needs attention"):t("暂未同步","Not syncing");
            default:return null;
        }
    }
    /** What a page about the user's own devices shows to somebody who is not signed in. */
    private void signInFirst() {
        LinearLayout group=page.group(); page.paragraph(group,words().optString("signInFirst"));
        page.row(group,KeyboardIcon.PERSON,t("登录或注册","Sign in or register"),null,null,"devices.signIn",() -> page.navigate(AccountPages.ACCOUNT));
    }
    private void problem(DeviceState state) { if(state.problem!=null) warning(state.problem,"devices.problem"); }
    private void warning(String value,String tag) { TextView line=line(page.group(),value,orange(),tag); line.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE); }
    private TextView line(LinearLayout group,String value,int color,String tag) { page.divider(group,false); TextView view=page.text(value,16,color,false); view.setLineSpacing(page.dp(4),1); view.setPadding(page.dp(16),page.dp(14),page.dp(16),page.dp(14)); view.setTag(tag); group.addView(view); return view; }
    private String ago(long time) { long now=System.currentTimeMillis(); return now-time<DateUtils.MINUTE_IN_MILLIS?t("刚刚","just now"):DateUtils.getRelativeTimeSpanString(time,now,DateUtils.MINUTE_IN_MILLIS).toString(); }
    private String date(long time) { return DateUtils.formatDateTime(page,time,DateUtils.FORMAT_SHOW_DATE|DateUtils.FORMAT_SHOW_YEAR|DateUtils.FORMAT_SHOW_TIME|DateUtils.FORMAT_ABBREV_MONTH); }
    private void destructive(LinearLayout group,String label,String tag,boolean enabled,Runnable action) {
        page.divider(group,false); TextView view=page.text(label,17,AccountPages.red(page.dark()),false); view.setGravity(Gravity.CENTER_VERTICAL); view.setMinHeight(page.dp(56)); view.setPadding(page.dp(16),page.dp(12),page.dp(16),page.dp(12)); view.setTag(tag); page.clickable(view,action); view.setEnabled(enabled); view.setAlpha(enabled?1:0.4f); group.addView(view,new LinearLayout.LayoutParams(-1,-2));
    }

    // 我的设备

    void devices() {
        DeviceState state=drawn=account.devices(); if(!state.signedIn) { if(state.loaded || account.state().loaded && !account.state().signedIn()) signInFirst(); return; }
        problem(state);
        page.row(page.group(t("这部手机","This phone")),KeyboardIcon.PHONE,state.name,null,t("改名","Rename"),"devices.rename",() -> rename(state.name));
        LinearLayout paired=page.group(state.devices.isEmpty()?t("配对","Pairing"):t("已配对","Paired")); for(DeviceState.Device item:state.devices) row(paired,item);
        LinearLayout scan=page.row(paired,KeyboardIcon.SCAN,t("扫码配对电脑","Scan to pair a computer"),null,null,"devices.pair",() -> page.navigate(PAIR)); scan.setEnabled(state.canSend); scan.setAlpha(state.canSend?1:0.4f);
        page.note(state.canSend?t("在电脑上打开犀术IME 的设置，在“我的设备”里点“显示二维码”，再用这部手机扫。二维码只用来让两台设备互认。","On your computer, open XSIME's settings, choose Show code under My devices, and scan it with this phone. The code only lets the two devices recognize each other."):words().optString("membersOnly"));
        if(!state.unpaired.isEmpty()) { LinearLayout others=page.group(t("账号里的其他设备","Other devices of this account")); for(DeviceState.Device item:state.unpaired) row(others,item); }
        if(!state.transfers.isEmpty()) {
            LinearLayout sent=page.group(t("最近发出","Sent recently"));
            for(DeviceState.Transfer transfer:state.transfers.subList(0,Math.min(10,state.transfers.size()))) page.row(sent,null,transfer.text,ago(transfer.createdAt),null,"devices.transfer",null).setFocusable(true);
        }
        page.row(page.group(),null,t("文字怎样保护","How text is protected"),null,null,"devices.protection",() -> page.navigate(PROTECTION));
    }
    private void row(LinearLayout group,DeviceState.Device item) {
        page.row(group,item.computer?KeyboardIcon.COMPUTER:KeyboardIcon.PHONE,item.name,item.platformName+" · "+item.statusText,null,"devices.row",() -> { device=item.id; page.navigate(DEVICE); });
    }
    private void rename(String name) {
        EditText field=new EditText(page); field.setText(name); field.setSingleLine(true); field.setInputType(InputType.TYPE_CLASS_TEXT); field.setHint(t("名称","Name")); field.setContentDescription(t("名称","Name")); field.setTag("devices.name.field"); field.setSelection(field.length());
        FrameLayout frame=new FrameLayout(page); frame.setPadding(page.dp(20),0,page.dp(20),0); frame.addView(field);
        new android.app.AlertDialog.Builder(page).setTitle(t("这部手机的名称","This phone's name")).setMessage(t("你的其他设备上会显示这个名称。","Your other devices show this name.")).setView(frame)
                .setNegativeButton(t("取消","Cancel"),null).setPositiveButton(t("好","OK"),(dialog,which) -> account.rename(field.getText().toString())).show();
    }
    /** One of the user's other devices, and the way to stop trusting it. */
    void device() {
        DeviceState state=drawn=account.devices(); DeviceState.Device shown=device==null?null:state.device(device); if(shown==null) { if(state.loaded || device==null) page.leave(DEVICE); return; }
        LinearLayout about=page.group(); fact(about,t("类型","Kind"),shown.platformName); fact(about,t("状态","Status"),shown.statusText);
        if(shown.pairedAt>0) fact(about,t("配对时间","Paired on"),date(shown.pairedAt)); if(shown.lastSeen>0) fact(about,t("最近在线","Last online"),ago(shown.lastSeen));
        destructive(page.group(),t("移除这台设备…","Remove this device…"),"devices.remove",true,() -> page.confirm(t("移除“"+shown.name+"”？","Remove “"+shown.name+"”?"),shown.removal,t("移除","Remove"),() -> { account.remove(shown.id); page.leave(DEVICE); }));
    }
    String deviceName() { DeviceState.Device shown=device==null?null:account.devices().device(device); return shown==null?"":shown.name; }
    private void fact(LinearLayout group,String label,String value) {
        page.divider(group,false); LinearLayout line=new LinearLayout(page); line.setGravity(Gravity.CENTER_VERTICAL); line.setMinimumHeight(page.dp(52)); line.setPadding(page.dp(16),page.dp(12),page.dp(16),page.dp(12)); line.addView(page.text(label,17,page.ink,false));
        TextView detail=page.text(value,15,page.secondary,false); detail.setGravity(Gravity.END); detail.setPadding(page.dp(12),0,0,0); line.addView(detail,new LinearLayout.LayoutParams(0,-2,1)); line.setContentDescription(label+", "+value); line.setFocusable(true); group.addView(line);
    }
    void protection() { page.paragraph(page.group(),words().optString("protection")); }

    // 配对电脑

    /** Where the pairing is; the page is drawn anew when this is another. */
    private String step() {
        DeviceState state=account.devices(); switch(state.pairing) { case "paired":return "paired "+state.pairedName;case "failed":return "failed "+state.pairingFailure;case "waiting":return "waiting"; default:return asking?"waiting":"scan"; }
    }
    /**
     * The camera reads the code a computer shows, the user allows it on the computer, and from then on
     * the two devices trust each other. What is read goes to the core, neither onto the screen nor into a log.
     */
    void pair() {
        DeviceState state=drawn=account.devices(); pairing=step();
        if(pairing.startsWith("paired")) note(KeyboardIcon.CHECK,page.accent,t("已和“"+state.pairedName+"”配对","Paired with “"+state.pairedName+"”"),t("在键盘的缓冲区里写好字，点纸飞机就发到电脑。电脑发来的文字在“插件 → 信箱”里，键盘上也能取用。","Write in the keyboard's Buffer and tap the paper plane to send it to the computer. What the computer sends is under Plugins → Inbox, and in the keyboard."),t("好","Done"),"pairing.done",() -> page.leave(PAIR));
        // Without a sign-in no code can be read: the page behind this one leads to a new one.
        else if(pairing.startsWith("failed")) note(KeyboardIcon.WARNING,orange(),t("没有配对","Not paired"),state.pairingFailure,state.signedIn?t("再扫一次","Scan again"):t("好","OK"),state.signedIn?"pairing.again":"pairing.leave",() -> { if(state.signedIn) account.closePairing(); else page.leave(PAIR); });
        else if(pairing.equals("waiting")) {
            LinearLayout column=note(KeyboardIcon.COMPUTER,page.accent,t("请在电脑上点“允许”","Choose Allow on the computer"),t("电脑上会显示这部手机的名称："+state.name+"。两台设备都要保持打开。","The computer shows this phone's name: "+state.name+". Keep both devices open."),null,null,null);
            ProgressBar wheel=new ProgressBar(page); LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(page.dp(40),page.dp(40)); frame.topMargin=page.dp(24); column.addView(wheel,frame);
        } else scanner();
    }
    private void scanner() {
        if(!CodeScanner.hasCamera(page)) {
            LinearLayout column=note(KeyboardIcon.CAMERA,page.secondary,t("没有可用的相机","No camera"),t("配对要用相机扫电脑上的二维码。","Pairing uses the camera to scan the code on the computer."),null,null,null); develop(column); return;
        }
        if(page.checkSelfPermission(Manifest.permission.CAMERA)!=PackageManager.PERMISSION_GRANTED) {
            if(!refused) { page.requestPermissions(new String[]{Manifest.permission.CAMERA},CAMERA); return; }
            LinearLayout column=note(KeyboardIcon.CAMERA,page.secondary,t("没有相机权限","No access to the camera"),t("在系统设置里允许犀术IME 使用相机，才能扫电脑上的二维码。相机只用来扫码，画面不保存，也不上传。","Allow XSIME to use the camera in Settings to scan the code on the computer. The camera is used for scanning only; no picture is saved or sent."),t("打开设置","Open Settings"),"pairing.settings",() -> page.startActivity(new Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS,Uri.fromParts("package",page.getPackageName(),null)))); develop(column); return;
        }
        CodeScanner scanner=new CodeScanner(page,this::ask,() -> { if(page.shownPage().equals(PAIR)) page.message(t("没有可用的相机","No camera")); }); scanner.setTag("pairing.camera"); scanner.setClipToOutline(true); scanner.setBackground(page.shape(0xFF000000,20)); scanner.setContentDescription(t("把电脑上的二维码放进框里","Place the computer's code in the frame"));
        TextView hint=page.text(t("把电脑上的二维码放进框里","Place the computer's code in the frame"),16,0xFFFFFFFF,true); hint.setGravity(Gravity.CENTER); hint.setPadding(page.dp(18),page.dp(12),page.dp(18),page.dp(12)); hint.setBackground(page.shape(0x8C000000,24)); FrameLayout.LayoutParams below=new FrameLayout.LayoutParams(-2,-2,Gravity.BOTTOM|Gravity.CENTER_HORIZONTAL); below.setMargins(page.dp(16),0,page.dp(16),page.dp(24)); scanner.addView(hint,below);
        android.util.DisplayMetrics screen=page.getResources().getDisplayMetrics(); LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,Math.round(screen.heightPixels*(screen.heightPixels>screen.widthPixels?0.62f:0.7f))); frame.topMargin=page.dp(12); page.content.addView(scanner,frame);
    }
    /** An emulator has no computer in front of its camera. A development build takes the code from the clipboard too. */
    private void develop(LinearLayout column) {
        if(BuildConfig.DEBUG) page.button(column,t("粘贴二维码文字（开发版）","Paste the code (development)"),"pairing.development.paste",false,() -> { ClipData clip=page.getSystemService(ClipboardManager.class).getPrimaryClip(); CharSequence code=clip==null || clip.getItemCount()==0?null:clip.getItemAt(0).getText(); if(code!=null) ask(code.toString()); });
    }
    void ask(String code) { if(asking) return; asking=true; account.scan(code,() -> { asking=false; if(page.shownPage().equals(PAIR) && !pairing.equals(step())) page.redraw(); }); if(page.shownPage().equals(PAIR)) page.redraw(); }
    /** False when it was about something else. */
    boolean permission(int request) { if(request!=CAMERA) return false; refused=page.checkSelfPermission(Manifest.permission.CAMERA)!=PackageManager.PERMISSION_GRANTED; if(page.shownPage().equals(PAIR)) page.redraw(); return true; }
    private LinearLayout note(KeyboardIcon symbol,int color,String title,String text,String action,String tag,Runnable perform) {
        LinearLayout column=page.column(); column.setGravity(Gravity.CENTER_HORIZONTAL); column.setPadding(page.dp(16),page.dp(56),page.dp(16),page.dp(24)); page.content.addView(column); column.addView(page.icon(symbol,color,56));
        TextView name=page.text(title,22,page.ink,true); name.setGravity(Gravity.CENTER); name.setPadding(0,page.dp(16),0,page.dp(12)); name.setTag("pairing.title"); name.setAccessibilityLiveRegion(View.ACCESSIBILITY_LIVE_REGION_POLITE); column.addView(name);
        TextView words=page.text(text,16,page.secondary,false); words.setGravity(Gravity.CENTER); words.setLineSpacing(page.dp(4),1); words.setTag("pairing.text"); column.addView(words);
        if(action!=null) { column.addView(page.space(12)); page.button(column,action,tag,true,perform); } return column;
    }

    // 信箱

    /** 信箱 is there with the account, and as long as it holds something. */
    boolean offersInbox() { return offered=account.state().signedIn() || !inbox.items().isEmpty(); }
    int unread() { return inbox.unread(); }
    void inbox() {
        DeviceState state=drawn=account.devices(); List<DeviceInbox.Item> items=listed=inbox.items(); boolean signedOut=(state.loaded || account.state().loaded) && !state.signedIn && !account.state().signedIn();
        see(); if(state.signedIn) problem(state);
        if(inbox.isFull()) warning(t("信箱满了。删掉一些才能继续收。没收下的文字在服务器上最多等 7 天。","The inbox is full. Delete some to receive more. Text not taken in waits on the server for up to seven days."),"inbox.full");
        if(!items.isEmpty()) {
            LinearLayout tools=new LinearLayout(page); tools.setGravity(Gravity.END); page.content.addView(tools); TextView clear=page.tool(tools,t("清空","Clear"),"inbox.clear",true,() -> clear(new ArrayList<>(items))); LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-2,-2); clear.setLayoutParams(frame); clear.setPadding(page.dp(16),0,page.dp(16),0);
            LinearLayout group=page.group(); ((LinearLayout.LayoutParams)group.getLayoutParams()).topMargin=0; for(DeviceInbox.Item item:items.subList(0,Math.min(rows,items.size()))) row(group,item);
            if(items.size()>rows) page.row(page.group(),null,t("显示更多","Show more"),null,null,"inbox.more",() -> { rows+=ROWS; page.redraw(); });
        } else if(state.signedIn && state.computers.isEmpty()) {
            LinearLayout group=page.group(); page.paragraph(group,t("配对以后，电脑发来的文字会出现在这里，键盘上也能取用。","Once paired, text your computer sends appears here and in the keyboard.")); page.row(group,KeyboardIcon.COMPUTER,t("配对电脑","Pair a computer"),null,null,"inbox.pair",() -> page.navigate(DEVICES));
        } else if(state.signedIn) line(page.group(),t("还没有收到文字。在电脑的缓冲区里点“发送到手机”，文字就会出现在这里，键盘上也能取用。","Nothing yet. Choose Send to phone in your computer's Buffer, and the text appears here and in the keyboard."),page.ink,"inbox.empty");
        if(signedOut) signInFirst();
    }
    private void see() {
        if(!visible) return; List<DeviceInbox.Item> shown=new ArrayList<>(); for(DeviceInbox.Item item:inbox.items()) if(item.fresh) { shown.add(item); fresh.add(item.id); }
        if(!shown.isEmpty()) account.markSeen(shown);
    }
    private DeviceInbox.Preview preview(DeviceInbox.Item item) {
        DeviceInbox.Preview known=previews.get(item.id); if(known!=null) return known;
        known=inbox.preview(item); if(previews.size()>=200) previews.clear(); if(known!=null) previews.put(item.id,known); return known;
    }
    private void row(LinearLayout group,DeviceInbox.Item item) {
        DeviceInbox.Preview preview=preview(item); boolean isNew=fresh.contains(item.id); page.divider(group,false);
        LinearLayout row=new LinearLayout(page); row.setPadding(page.dp(16),page.dp(14),page.dp(16),page.dp(14)); row.setTag("inbox.item"); row.setMinimumHeight(page.dp(56));
        View dot=new View(page); dot.setBackground(page.shape(isNew?page.accent:0,4)); LinearLayout.LayoutParams place=new LinearLayout.LayoutParams(page.dp(8),page.dp(8)); place.setMargins(0,page.dp(8),page.dp(10),0); row.addView(dot,place);
        LinearLayout words=page.column(); StringBuilder spoken=new StringBuilder(isNew?t("新，","New, "):""); row.addView(words,new LinearLayout.LayoutParams(0,-2,1));
        if(preview==null) { words.addView(page.text(t("这条读不出来。","This one cannot be read."),16,page.secondary,false)); spoken.append(t("这条读不出来。","This one cannot be read.")); }
        else {
            if(!preview.title.isEmpty()) { TextView title=page.text(preview.title,15,page.ink,true); title.setSingleLine(true); title.setEllipsize(TextUtils.TruncateAt.END); title.setPadding(0,0,0,page.dp(4)); words.addView(title); spoken.append(preview.title).append(", "); }
            String said=preview.excerpt.isEmpty()?t("（空白文字）","(blank text)"):preview.excerpt,from=preview.deviceName+" · "+ago(item.receivedAt); TextView excerpt=page.text(said,16,page.ink,false); excerpt.setMaxLines(3); excerpt.setEllipsize(TextUtils.TruncateAt.END); words.addView(excerpt);
            TextView below=page.text(from,13,page.secondary,false); below.setPadding(0,page.dp(4),0,0); words.addView(below); spoken.append(said).append(", ").append(from);
        }
        row.setContentDescription(spoken); page.clickable(row,() -> { text=item.id; page.navigate(TEXT); });
        row.setOnLongClickListener(view -> { new android.app.AlertDialog.Builder(page).setItems(new String[]{t("复制","Copy"),t("删除","Delete")},(dialog,which) -> { if(which==1) { delete(item); return; } String value=inbox.text(item); if(value!=null) { copy(value); page.message(t("已复制","Copied")); } }).show(); return true; });
        group.addView(row,new LinearLayout.LayoutParams(-1,-2));
    }
    /** One that arrives while the question is open stays. */
    private void clear(List<DeviceInbox.Item> asked) {
        page.confirm(t("清空信箱？","Clear the inbox?"),t("这部手机上收到的 "+asked.size()+" 条文字会删除，不能恢复。","The "+asked.size()+" texts received on this phone are deleted. This cannot be undone."),t("清空","Clear"),() -> account.delete(asked,this::deleted));
    }
    private void delete(DeviceInbox.Item item) { previews.remove(item.id); account.delete(java.util.Collections.singletonList(item),this::deleted); }
    private void deleted(boolean done) { if(!done) page.message(t("删除未完成，请重试","Could not delete; try again")); }
    private void copy(String value) { page.getSystemService(ClipboardManager.class).setPrimaryClip(ClipData.newPlainText("",value)); }
    /** One received text in full. */
    void text() {
        DeviceInbox.Item item=text==null?null:inbox.find(text); awaited=item==null && text!=null && !inbox.isRead(); if(item==null) { if(!awaited) page.leave(TEXT); return; }
        DeviceInbox.Preview preview=preview(item); String value=inbox.text(item);
        if(preview!=null) {
            if(!preview.title.isEmpty()) { TextView title=page.text(preview.title,17,page.ink,true); title.setPadding(page.dp(16),page.dp(8),page.dp(16),0); page.content.addView(title); }
            page.note(t("来自“"+preview.deviceName+"”","From “"+preview.deviceName+"”")+"\n"+date(item.receivedAt)+t(" · "+preview.characters+" 字"," · "+preview.characters+" characters"));
        }
        TextView body=line(page.group(),value==null?t("这条读不出来。","This one cannot be read."):value,page.ink,"inbox.text"); body.setTextIsSelectable(value!=null);
        LinearLayout tools=new LinearLayout(page); LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-1,-2); frame.topMargin=page.dp(8); page.content.addView(tools,frame);
        TextView remove=page.tool(tools,t("删除","Delete"),"inbox.text.delete",true,() -> { delete(item); page.leave(TEXT); }); remove.setTextColor(AccountPages.red(page.dark())); if(value==null) return;
        page.tool(tools,t("分享","Share"),"inbox.text.share",true,() -> page.startActivity(Intent.createChooser(new Intent(Intent.ACTION_SEND).setType("text/plain").putExtra(Intent.EXTRA_TEXT,value),t("分享","Share"))));
        TextView[] button=new TextView[1]; button[0]=page.tool(tools,t("复制","Copy"),"inbox.text.copy",true,() -> { copy(value); button[0].setText(t("已复制","Copied")); });
    }

    // 设置同步

    /** The few settings that can be the same on all of the user's devices. Off until the user turns it on. */
    void sync() {
        DeviceState state=drawn=account.devices();
        if(!state.signedIn) { if(state.loaded || account.state().loaded && !account.state().signedIn()) { signInFirst(); synced(); } return; }
        // A clock that is wrong here or there keeps the key from coming, whatever the other devices do.
        boolean off=state.sync.equals("off"),waiting=state.sync.equals("waitingForKey"),held=waiting && state.problem!=null; if(held) problem(state);
        LinearLayout group=page.group(); page.toggle(group,t("在我的设备之间同步设置","Sync settings between my devices"),"sync.switch",wanted==null?!off:wanted,on -> { wanted=on; account.sync(on,() -> { wanted=null; if(page.shownPage().equals(SYNC)) page.redraw(); }); });
        Switch toggle=(Switch)group.getChildAt(group.getChildCount()-1); boolean usable=!off || state.canSync; toggle.setEnabled(usable); toggle.setAlpha(usable?1:0.4f);
        if(!off && !held) {
            status(group,state);
            if(waiting && state.recipients==0) page.row(group,KeyboardIcon.COMPUTER,t("我的设备","My devices"),null,null,"sync.devices",() -> page.navigate(DEVICES));
            if(waiting || state.needsReset) destructive(group,t("重置同步…","Reset sync…"),"sync.reset",state.canSync,() -> page.confirm(t("重置同步？","Reset sync?"),words().optString("resetConsequences"),t("重置同步","Reset sync"),account::resetSync));
        }
        page.note(words().optString(off && !state.canSync?"membersOnly":"syncNote"));
        synced();
        destructive(page.group(t("服务器上的设置","Settings on the server")),t("清空服务器上的设置…","Clear settings on the server…"),"sync.clear",!clearing,() -> page.confirm(t("清空服务器上的设置？","Clear the settings on the server?"),words().optString("clearConsequences"),t("清空","Clear"),this::clearSync));
        page.row(page.group(),null,t("同步怎样进行","How sync works"),null,null,"sync.explanation",() -> page.navigate(EXPLANATION));
    }
    private void status(LinearLayout group,DeviceState state) {
        boolean working=state.sync.equals("working"),upToDate=state.sync.equals("upToDate"); if(!working && !upToDate) { line(group,state.syncText,state.sync.equals("failed")?orange():page.secondary,"sync.status"); return; }
        page.divider(group,false); LinearLayout line=new LinearLayout(page); line.setGravity(Gravity.CENTER_VERTICAL); line.setMinimumHeight(page.dp(52)); line.setPadding(page.dp(16),page.dp(8),page.dp(16),page.dp(8)); line.setTag("sync.status"); line.addView(page.text(state.syncText,17,page.ink,false),new LinearLayout.LayoutParams(0,-2,1));
        if(working) line.addView(new ProgressBar(page,null,android.R.attr.progressBarStyleSmall)); else line.addView(page.text(ago(state.syncedAt),15,page.secondary,false)); line.setContentDescription(state.syncText+(upToDate?", "+ago(state.syncedAt):"")); group.addView(line,new LinearLayout.LayoutParams(-1,-2));
    }
    private void synced() {
        LinearLayout group=page.group(t("会同步的设置","What syncs")); JSONArray groups=words().optJSONArray("syncGroups");
        for(int i=0;groups!=null && i<groups.length();i++) {
            JSONObject item=groups.optJSONObject(i); if(item==null) continue; boolean languages=String.valueOf(item.optJSONArray("names")).contains("languages");
            // This phone reads no translation aloud.
            if(String.valueOf(item.optJSONArray("names")).contains("speak")) continue;
            page.row(group,languages?KeyboardIcon.TRANSLATE:KeyboardIcon.KEYBOARD,item.optString("title"),item.optString("text"),null,"sync.group",null).setFocusable(true);
        }
    }
    private void clearSync() {
        clearing=true; page.redraw();
        account.clearSync(failure -> { clearing=false; if(page.isDestroyed()) return; if(page.shownPage().equals(SYNC)) page.redraw();
            android.app.AlertDialog.Builder box=new android.app.AlertDialog.Builder(page).setTitle(failure==null?t("已清空服务器上的设置","The settings on the server are cleared"):t("没有清空","Not cleared")).setPositiveButton(t("好","OK"),null); if(failure!=null) box.setMessage(failure.isEmpty()?t("请稍后再试。","Try again later."):failure); box.show(); });
    }
    void explanation() { page.paragraph(page.group(),words().optString("syncExplanation")+t("这部手机在打开 App 时同步。"," This phone syncs while the app is open.")); }
}
