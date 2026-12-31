package org.scholay.rimes.android;

import android.app.Instrumentation;
import android.content.Context;
import android.os.Build;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.InputMethodManager;
import android.widget.EditText;
import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONObject;
import org.scholay.rimes.core.BufferSession;
import org.scholay.xsime.service.ServiceCore;

/**
 * 我的设备, 信箱 and 设置同步 as far as one phone can show them, against {@link PracticeSite}. What
 * takes a second device is in {@link DeviceTransferContract}.
 */
class DevicesContract extends UserAccountContract {
    private static final String IME="/org.scholay.rimes.android.RimesInputMethodService";
    private static final String[] KEYS={BuiltInAi.KEY,OpenAiSettings.KEY,KeyboardSettings.KEY_INPUT_HABITS,KeyboardSettings.KEY_TRANSLATION_DIRECTION,SyncedSettings.KEY_OTHER_LANGUAGES,"devices_could_send_v1","devices_last_computer_v1"};
    private final JSONObject before=new JSONObject();
    private String keyboardBefore;
    EditText editor;

    DevicesContract(Instrumentation instrumentation,String pictures) { super(instrumentation,pictures); }
    interface Work { void run() throws Exception; }
    static int run(Instrumentation instrumentation,String pictures) throws Exception {
        DevicesContract contract=new DevicesContract(instrumentation,pictures);
        return contract.guarded(() -> { contract.codes(); contract.inboxStore(); contract.settings(); contract.signedOut(); contract.notMember(); contract.unpaired(); contract.offline(); contract.brokenStore(); contract.restoredText(); contract.leftWhileAsking(); contract.keyboard(); contract.writtenOn(); contract.refusedAfterLeaving(); });
    }
    /** Leaves the app's own settings and keyboard as they were. */
    int guarded(Work work) throws Exception {
        for(String key:KEYS) if(preferences.contains(key)) before.put(key,preferences.getAll().get(key));
        UserAccount account=UserAccount.replace(null);
        try { clear(); work.run(); return checks; }
        finally {
            if(keyboardBefore!=null) shell("ime set "+keyboardBefore); UserAccount.replace(account); if(activity!=null) instrumentation.runOnMainSync(activity::finish);
            clear(); android.content.SharedPreferences.Editor edit=preferences.edit();
            for(String key:KEYS) if(before.has(key)) { Object value=before.get(key); if(value instanceof Boolean) edit.putBoolean(key,(Boolean)value); else edit.putString(key,(String)value); }
            edit.commit(); for(File folder:folders) { delete(folder); delete(new File(folder.getParentFile(),folder.getName()+"-inbox")); }
        }
    }
    void clear() { android.content.SharedPreferences.Editor edit=preferences.edit(); for(String key:KEYS) edit.remove(key); edit.commit(); }

    // Without the service

    static String letter(String id,String text,String title) throws Exception { return new JSONObject().put("id",id).put("text",text).put("title",title).put("device","d").put("deviceName","书房的电脑").put("platform","linux").put("sentAt",1.7e9).toString(); }
    private void inboxStore() throws Exception {
        File folder=folder(); int[] told={0}; DeviceInbox inbox=new DeviceInbox(folder,3,() -> told[0]++); inbox.reload(); check(inbox.items().isEmpty() && inbox.unread()==0 && !inbox.isFull() && told[0]==0,"an inbox starts empty");
        String odd="第一行\n\t第二行\u202E 藏\u2067 起\u0007来 😀"; check(inbox.receive(letter("one",odd,"标题\n两行"))==ServiceCore.Host.ACCEPTED,"a text is taken in"); DeviceInbox.Item item=inbox.items().get(0);
        check(odd.equals(inbox.text(item)) && item.fresh && inbox.unread()==1 && told[0]==1,"exactly as it was sent"); DeviceInbox.Preview preview=inbox.preview(item);
        check(preview.title.equals("标题 两行") && preview.excerpt.equals("第一行 第二行 藏 起来 😀") && preview.deviceName.equals("书房的电脑") && preview.characters==odd.codePointCount(0,odd.length()),"a list shows one harmless line: "+preview.excerpt);
        // The process ended before it could tell the service that it has it.
        check(inbox.receive(letter("one",odd,""))==ServiceCore.Host.ACCEPTED && inbox.items().size()==1,"the same text twice is there once");
        inbox.markSeen(inbox.items()); check(inbox.unread()==0 && inbox.items().size()==1 && odd.equals(inbox.text(item)),"seen, and still readable from an older list"); check(inbox.receive(letter("one",odd,""))==ServiceCore.Host.ACCEPTED && inbox.unread()==0,"and it does not become new again");
        DeviceInbox later=new DeviceInbox(folder,3,() -> {}); later.reload(); check(later.items().size()==1 && later.unread()==0 && odd.equals(later.text(later.items().get(0))),"another start of the app finds it");
        StringBuilder big=new StringBuilder(); while(big.length()<DeviceInbox.MAX_TEXT_BYTES) big.append('a'); check(inbox.receive(letter("big",big.toString(),""))==ServiceCore.Host.ACCEPTED && inbox.text(inbox.items().get(0)).length()==DeviceInbox.MAX_TEXT_BYTES,"the longest text"); check(inbox.receive(letter("bigger",big+"a",""))==ServiceCore.Host.TOO_LARGE,"one that is longer");
        check(inbox.preview(inbox.items().get(0)).excerpt.endsWith("…"),"a long text is cut in the list"); check(inbox.receive(letter("three","",""))==ServiceCore.Host.ACCEPTED && inbox.isFull(),"an empty text, and full"); check(inbox.receive(letter("four","four",""))==ServiceCore.Host.LATER,"what does not fit waits at the service"); check(inbox.receive("not a letter")==ServiceCore.Host.LATER,"nonsense is not taken for received");
        check(inbox.remove(Collections.singletonList(item)) && inbox.items().size()==2 && inbox.text(item)==null && !inbox.isFull(),"deleted"); check(inbox.receive(letter("four","four",""))==ServiceCore.Host.ACCEPTED,"and there is room again");
        // Left over from a process that ended, a damaged one, and something else entirely.
        for(String name:new String[]{"x.part","0000000000001-00000000000000000000000000000000-5.new","notes.txt"}) try(FileOutputStream output=new FileOutputStream(new File(folder,name))) { output.write("{\n".getBytes(StandardCharsets.UTF_8)); }
        inbox.remove(inbox.items().subList(0,1)); inbox.reload(); DeviceInbox.Item damaged=inbox.items().get(inbox.items().size()-1); check(inbox.preview(damaged)==null && inbox.text(damaged)==null,"a damaged one is said to be unreadable"); inbox.remove(inbox.items()); check(inbox.receive(letter("five","five",""))==ServiceCore.Host.ACCEPTED && !new File(folder,"x.part").exists() && new File(folder,"notes.txt").exists(),"half a file is cleaned up");
        File real=folder(); real.mkdirs(); File link=new File(real.getParentFile(),real.getName()+"-link"); folders.add(link); android.system.Os.symlink(real.getPath(),link.getPath()); check(new DeviceInbox(link,3,() -> {}).receive(letter("six","six",""))==ServiceCore.Host.LATER && real.list().length==0,"nothing goes through a link");
    }
    /** Codes as a camera sees them: small, tilted, light on dark, with noise, in rows wider than the picture. */
    private void codes() throws Exception {
        String code="xsime://pair?practice="+new String(new char[180]).replace('\0','A'); com.google.zxing.common.BitMatrix matrix=new com.google.zxing.qrcode.QRCodeWriter().encode(code,com.google.zxing.BarcodeFormat.QR_CODE,0,0); int modules=matrix.getWidth(),width=1280,height=960,stride=1344; java.util.Random noise=new java.util.Random(7);
        for(double angle:new double[]{0,8,20,90,173,270}) for(double module:new double[]{4,8}) for(boolean inverted:new boolean[]{false,true}) {
            byte[] light=new byte[stride*height]; double cos=Math.cos(Math.toRadians(angle)),sin=Math.sin(Math.toRadians(angle));
            for(int y=0;y<height;y++) for(int x=0;x<stride;x++) { double dx=x-width/2.0,dy=y-height/2.0; int mx=(int)Math.floor((dx*cos+dy*sin)/module+modules/2.0),my=(int)Math.floor((dy*cos-dx*sin)/module+modules/2.0); boolean dark=mx>=0 && my>=0 && mx<modules && my<modules && matrix.get(mx,my); light[y*stride+x]=(byte)((dark!=inverted?50:200)+noise.nextInt(30)); }
            CodeReader reader=new CodeReader(); String read=null; long start=SystemClock.elapsedRealtime(); int looks=0; while(read==null && looks++<4) read=reader.read(light,stride,width,height);
            check(code.equals(read),"a code at "+angle+" degrees, "+module+" pixels, inverted "+inverted); check(SystemClock.elapsedRealtime()-start<6000,"in time");
        }
        check(new CodeReader().read(new byte[640*480],640,640,480)==null,"nothing in an empty picture"); check(new CodeReader().read(new byte[10],640,640,480)==null,"nor in half of one");
    }
    private void settings() throws Exception {
        SyncedSettings synced=new SyncedSettings(preferences); KeyboardSettings here=new KeyboardSettings(preferences); String width="habit/wubi86/full_shape",mark="habit/lingxi_wubi/ascii_punct"; clear();
        JSONObject now=synced.read(); check(now.length()==11 && now.isNull(width) && now.isNull(SyncedSettings.LANGUAGES) && !now.has("translation/speak"),"nothing chosen is said as nothing chosen, and what Android lacks is not named");
        synced.apply(new JSONObject().put(width,true).put(mark,false)); now=synced.read(); check(now.getBoolean(width) && !now.getBoolean(mark) && now.isNull("habit/lingxi_wubi/full_shape"),"only what was named has changed");
        check(preferences.getString(KeyboardSettings.KEY_INPUT_HABITS,"").contains("builtin:rimes_wubi"),"the keyboard reads the same settings"); synced.apply(new JSONObject().put(width,JSONObject.NULL)); check(synced.read().isNull(width) && !synced.read().getBoolean(mark),"taken back");
        synced.apply(new JSONObject().put(SyncedSettings.LANGUAGES,"en>zh-Hans")); check(here.getTranslationDirection().equals("en-zh") && "en>zh-Hans".equals(synced.read().getString(SyncedSettings.LANGUAGES)),"the direction");
        // Japanese on the Mac: this phone cannot do it, and must not take it away from the others.
        synced.apply(new JSONObject().put(SyncedSettings.LANGUAGES,"ja>zh-Hans")); check(here.getTranslationDirection().equals("en-zh") && "ja>zh-Hans".equals(synced.read().getString(SyncedSettings.LANGUAGES)),"languages this phone has no word for are kept"); here.setTranslationDirection("zh-en"); synced.directionChosen(); check("zh-Hans>en".equals(synced.read().getString(SyncedSettings.LANGUAGES)),"until the user chooses here"); here.setTranslationDirection("en-zh"); check("en>zh-Hans".equals(synced.read().getString(SyncedSettings.LANGUAGES)),"and for good");
        synced.apply(new JSONObject().put(SyncedSettings.LANGUAGES,"zh-Hans>en")); check(synced.read().isNull(SyncedSettings.LANGUAGES) || "zh-Hans>en".equals(synced.read().getString(SyncedSettings.LANGUAGES)),"the usual languages"); check(!here.getTranslationDirection().equals("en-zh"),"are the usual direction");
        String kept=synced.read().toString(); try { synced.apply(new JSONObject().put(mark,true).put("habit/unknown/full_shape",true)); check(false,"an unknown setting is refused"); } catch(org.json.JSONException refused) { check(kept.equals(synced.read().toString()),"and nothing of it was applied"); }
        preferences.edit().putString(KeyboardSettings.KEY_INPUT_HABITS,"{broken").commit(); try { synced.read(); check(false,"damaged settings must not look like none"); } catch(org.json.JSONException damaged) { check(true,"damaged settings are not synced"); } clear();
    }

    // The pages

    UserAccount fresh(PracticeSite site) { return account(site.address,folder()); }
    void go(String page) { instrumentation.runOnMainSync(() -> activity.navigate(page)); instrumentation.waitForIdleSync(); }
    void inboxPage() { tap("settings.tab.hub"); tap("settings.segment.inbox"); }
    private void signedOut() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=fresh(site); show(account); tap("settings.tab.me"); picture("01-me-signed-out"); tap("me.devices"); until("sign in first",() -> find("devices.signIn")!=null); check(find("devices.pair")==null && find("devices.rename")==null,"no devices without an account"); picture("02-devices-signed-out");
            tap("settings.back"); tap("settings.tab.hub"); check(find("settings.segment.inbox")==null,"no inbox without an account or a text"); picture("03-hub-signed-out"); tap("settings.tab.settings"); tap("settings.open.sync"); until("and so does the sync",() -> find("devices.signIn")!=null && find("sync.group")!=null); check(find("sync.switch")==null && !text().contains("朗读"),"no switch, and nothing this phone does not have"); picture("04-sync-signed-out");
            KeyboardDevices keyboard=new KeyboardDevices(context); check(keyboard.sending().kind==KeyboardDevices.Sending.Kind.HIDDEN && !keyboard.offersInbox(),"the keyboard does not bring it up"); check(site.requests.isEmpty(),"somebody signed out sends nothing"); finish(account);
        }
    }
    void finish(UserAccount account) { if(activity!=null) { SetupActivity shown=activity; activity=null; instrumentation.runOnMainSync(shown::finish); instrumentation.waitForIdleSync(); } account.close(); UserAccount.replace(null); clear(); }
    private void notMember() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            site.member=false; UserAccount account=fresh(site); signIn(account); show(account); tap("settings.tab.me"); tap("me.devices"); until("this phone",() -> find("devices.rename")!=null && account.devices().loaded && account.devices().signedIn); check(!find("devices.pair").isEnabled(),"no pairing without a membership"); String only=account.words().optString("membersOnly"); until("in words",() -> text().contains(only)); picture("05-devices-not-member");
            for(String word:new String[]{"购买","付费","订阅","价格"}) check(!text().contains(word),"nothing sounds like a purchase");
            tap("settings.tab.settings"); tap("settings.open.sync"); until("the switch",() -> find("sync.switch")!=null); check(!switchOf("sync.switch").isEnabled() && text().contains(only),"no sync without a membership"); picture("06-sync-not-member");
            KeyboardDevices keyboard=new KeyboardDevices(context); check(keyboard.sending().kind==KeyboardDevices.Sending.Kind.BLOCKED && keyboard.sending().reason.equals(only),"the keyboard gives the same reason"); finish(account);
        }
    }
    View switchOf(String tag) { return find(tag); }
    private void unpaired() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=fresh(site); signIn(account); show(account); until("one of the account's devices",() -> site.record!=null); tap("settings.tab.me"); tap("me.devices"); until("can pair",() -> find("devices.pair")!=null && find("devices.pair").isEnabled()); picture("07-devices-unpaired"); tap("devices.protection"); check(text().contains(account.words().optString("protection")),"how text is protected, in the service's words"); tap("settings.back");
            KeyboardDevices keyboard=new KeyboardDevices(context); check(keyboard.sending().brief.equals("先在 App 里配对电脑") && keyboard.sending().reason.equals(KeyboardDevices.PAIR_FIRST),"the keyboard says how to go on"); check(!account.couldSend(),"and will know it before the devices are read");
            // A code of something else entirely, and one nobody could have made.
            for(String wrong:new String[]{"https://example.test/","xsime://pair?code=00"}) { account.scan(wrong,() -> {}); until("a wrong code is refused",() -> account.devices().pairing.equals("failed")); check(!account.devices().pairingFailure.isEmpty() && account.devices().recipients==0,"in words, and nobody is trusted"); account.closePairing(); until("closed",() -> account.devices().pairing.equals("idle")); }
            tap("devices.pair"); allowCamera(); until("the scanner, or why there is none",() -> find("pairing.camera")!=null || find("pairing.title")!=null); picture("08-pairing"); DevicePages pages=devices(); instrumentation.runOnMainSync(() -> pages.ask("https://example.test/")); until("no pairing",() -> find("pairing.again")!=null); picture("09-pairing-wrong-code"); tap("pairing.again"); until("from the start",() -> find("pairing.again")==null); tap("settings.back"); until("back",() -> find("devices.rename")!=null);
            inboxPage(); until("how it gets filled",() -> find("inbox.pair")!=null); picture("10-inbox-unpaired");
            // Texts, as the service core hands them over.
            account.receive(letter("a","会议改到周五下午三点，地点不变。\n请转告小组。","")); account.receive(letter("b","参考链接和第二段草稿","草稿")); until("two rows",() -> find("inbox.item")!=null && text().contains("草稿") && text().contains("会议改到周五")); until("seen because they are on the screen",() -> account.inbox().unread()==0); picture("11-inbox"); tap("inbox.item"); until("the text",() -> find("inbox.text")!=null); picture("12-inbox-text"); tap("inbox.text.delete"); until("deleted",() -> account.inbox().items().size()==1);
            tap("settings.tab.me"); account.receive(letter("c","新的一条","")); until("the number on the tab",() -> find("settings.tab.unread")!=null); picture("13-unread");
            tap("settings.tab.settings"); tap("settings.open.sync"); until("the switch",() -> find("sync.switch")!=null && switchOf("sync.switch").isEnabled()); check(text().contains(account.words().optString("syncNote")),"what sync means"); picture("14-sync-off");
            tap("sync.explanation"); check(text().contains(account.words().optString("syncExplanation")),"how"); tap("settings.back");
            // Received texts belong to the user: signing out leaves them, and takes the devices away.
            account.signOut(); until("signed out",() -> !account.state().signedIn() && account.devices().loaded && !account.devices().signedIn); check(account.inbox().items().size()==2 && new KeyboardDevices(context).offersInbox(),"signing out keeps what was received"); check(new KeyboardDevices(context).sending().kind==KeyboardDevices.Sending.Kind.HIDDEN,"and nothing can be sent"); finish(account);
        }
    }
    DevicePages devices() throws Exception { java.lang.reflect.Field field=SetupActivity.class.getDeclaredField("devices"); field.setAccessible(true); DevicePages pages=(DevicePages)field.get(activity); return pages; }
    void allowCamera() { instrumentation.getUiAutomation().grantRuntimePermission(context.getPackageName(),android.Manifest.permission.CAMERA); }
    private void offline() throws Exception {
        PracticeSite site=new PracticeSite(); UserAccount account=fresh(site); signIn(account); until("a device",() -> site.record!=null && account.devices().loaded); site.close(); show(account); tap("settings.tab.me"); tap("me.devices"); until("this phone, without the service",() -> find("devices.rename")!=null); SystemClock.sleep(1500); picture("15-devices-offline");
        AtomicReference<String> said=new AtomicReference<>(); account.send("一句话","","nobody",(outcome,message) -> said.set(outcome+" "+message)); until("a text to nobody is refused",() -> said.get()!=null); check(said.get().startsWith("REFUSED ") && said.get().length()>9,"in words: "+said.get()); finish(account);
    }
    private void brokenStore() throws Exception {
        File folder=folder(); folder.getParentFile().mkdirs(); try(FileOutputStream output=new FileOutputStream(folder)) { output.write(1); }
        UserAccount account=account("http://127.0.0.1:9",folder); show(account); tap("settings.tab.me"); tap("me.devices"); account.refreshDevices(); account.lookAtInbox(); SystemClock.sleep(500); KeyboardDevices keyboard=new KeyboardDevices(context); check(keyboard.sending().kind==KeyboardDevices.Sending.Kind.HIDDEN && !keyboard.offersInbox(),"a store that cannot be opened leaves the keyboard as it was");
        AtomicReference<UserAccount.Outcome> outcome=new AtomicReference<>(); account.send("一句话","","nobody",(result,message) -> outcome.set(result)); until("and refuses to send",() -> outcome.get()==UserAccount.Outcome.REFUSED); finish(account); folder.delete();
    }
    /** The system ended the process while a text was open. The page is back before the inbox has been read. */
    private void restoredText() throws Exception {
        File folder=folder(); UserAccount account=account("http://127.0.0.1:9",folder); account.receive(letter("r","读到一半的一段话","")); show(account); inboxPage(); tap("inbox.item"); until("the text",() -> find("inbox.text")!=null);
        for(boolean there:new boolean[]{true,false}) {
            if(!there) { DeviceInbox store=new DeviceInbox(new File(folder.getParentFile(),folder.getName()+"-inbox"),() -> {}); store.reload(); check(store.remove(store.items()),"deleted meanwhile"); }
            UserAccount before=UserAccount.of(context),after=account("http://127.0.0.1:9",folder); check(!after.inbox().isRead(),"nothing is read yet"); UserAccount.replace(after); before.close();
            Instrumentation.ActivityMonitor monitor=instrumentation.addMonitor(SetupActivity.class.getName(),null,false); instrumentation.runOnMainSync(activity::recreate); activity=(SetupActivity)monitor.waitForActivityWithTimeout(10_000); instrumentation.removeMonitor(monitor); check(activity!=null,"the app is back"); instrumentation.waitForIdleSync();
            until("the inbox is read",() -> after.inbox().isRead()); instrumentation.waitForIdleSync(); SystemClock.sleep(500);
            check((activity.shownPage().equals(DevicePages.TEXT) && find("inbox.text")!=null && text().contains("读到一半的一段话"))==there,there?"the text is still open":"one that is gone closes itself"); check(there || activity.shownPage().equals("hub"),"and the list is shown");
        }
        finish(UserAccount.of(context));
    }
    /** The app is left while the service has not answered the page yet: no connection may stay behind. */
    private void leftWhileAsking() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            File folder=folder(); UserAccount first=account(site.address,folder); signIn(first); until("one of the account's devices",() -> site.record!=null && first.devices().canSync); first.sync(true,() -> {}); until("something to be connected for",() -> !first.devices().sync.equals("off")); first.close();
            UserAccount account=account(site.address,folder); CountDownLatch hold=new CountDownLatch(1); site.holdAllowance=hold; int asked=site.asked("GET /api/ai/session"); account.arrive(); until("connected while the app is in front",() -> site.listening.get()==1); account.showDevices(); until("the page waits for the service",() -> site.asked("GET /api/ai/session")>asked);
            account.rest(); until("nothing is connected",() -> site.listening.get()==0); SystemClock.sleep(500); int listed=site.asked("GET /api/account/devices"); site.holdAllowance=null; hold.countDown(); until("the page goes on",() -> site.asked("GET /api/account/devices")>listed); SystemClock.sleep(1500);
            until("nothing is connected once it is done",() -> site.listening.get()==0); int since=site.asked("GET /api/account/events"); SystemClock.sleep(2500); check(site.listening.get()==0 && site.asked("GET /api/account/events")==since,"and nothing connects again"); account.close(); clear();
        }
    }

    // The real keyboard

    String shell(String command) throws Exception { try(java.io.InputStream input=new android.os.ParcelFileDescriptor.AutoCloseInputStream(instrumentation.getUiAutomation().executeShellCommand(command)); java.io.ByteArrayOutputStream all=new java.io.ByteArrayOutputStream()) { byte[] block=new byte[4096]; int count; while((count=input.read(block))!=-1) all.write(block,0,count); return new String(all.toByteArray(),StandardCharsets.UTF_8).trim(); } }
    /** Brings the keyboard up over an empty field of the app. */
    void keyboardUp() throws Exception {
        String own=context.getPackageName()+IME; if(keyboardBefore==null) { keyboardBefore=shell("settings get secure default_input_method"); shell("ime enable "+own); } shell("settings put secure show_ime_with_hard_keyboard 1");
        // A keyboard of its own for this account: the running one may have been made with another.
        shell("ime disable "+own); SystemClock.sleep(500); shell("ime enable "+own); shell("ime set "+own);
        instrumentation.runOnMainSync(() -> { editor=new EditText(activity); editor.setGravity(android.view.Gravity.TOP); editor.setPadding(40,200,40,40); editor.setHint("这里是别的 App 的输入框"); activity.setContentView(editor); editor.requestFocus(); });
        long end=SystemClock.elapsedRealtime()+40000;
        while(key("keyboard.entry.keyboard")==null && key("keyboard.pet.buffer")==null) { if(SystemClock.elapsedRealtime()>end) throw new AssertionError("the keyboard never came up"); instrumentation.runOnMainSync(() -> context.getSystemService(InputMethodManager.class).showSoftInput(editor,0)); SystemClock.sleep(500); }
        checks++; instrumentation.waitForIdleSync();
    }
    /** Brings the keyboard up over another empty field. */
    void field(RimesInputMethodService service,int type) {
        instrumentation.runOnMainSync(() -> { editor=new EditText(activity); editor.setGravity(android.view.Gravity.TOP); editor.setPadding(40,200,40,40); editor.setInputType(type); activity.setContentView(editor); editor.requestFocus(); });
        until("the keyboard over another field",() -> { AtomicReference<Boolean> up=new AtomicReference<>(); instrumentation.runOnMainSync(() -> { android.view.inputmethod.EditorInfo info=service.getCurrentInputEditorInfo(); up.set(service.isInputViewShown() && service.getCurrentInputStarted() && info!=null && info.inputType==type && context.getSystemService(InputMethodManager.class).isActive(editor)); if(!up.get()) context.getSystemService(InputMethodManager.class).showSoftInput(editor,0); }); if(!up.get()) SystemClock.sleep(200); return up.get(); });
        instrumentation.waitForIdleSync(); SystemClock.sleep(300);
    }
    /** The keyboard with a computer to send to that answers when the test says so. */
    final class PracticeComputer extends KeyboardDevices {
        final java.util.List<String> texts=new java.util.ArrayList<>(); final RimesInputMethodService service; UserAccount.Sent waiting; private final java.util.List<DeviceState.Device> computers;
        PracticeComputer() throws Exception {
            super(context); View view=key("keyboard.entry.keyboard")!=null?key("keyboard.entry.keyboard"):key("keyboard.pet.buffer"); Context owner=view.getContext(); while(!(owner instanceof RimesInputMethodService)) owner=((android.content.ContextWrapper)owner).getBaseContext(); service=(RimesInputMethodService)owner;
            computers=new DeviceState(new JSONObject("{\"recipients\":[\"c\"],\"devices\":[{\"id\":\"c\",\"name\":\"书房的电脑\",\"isComputer\":true}]}")).computers; java.lang.reflect.Field devices=RimesInputMethodService.class.getDeclaredField("devices"); devices.setAccessible(true); instrumentation.runOnMainSync(() -> { try { devices.set(service,this); } catch(IllegalAccessException impossible) { throw new AssertionError(impossible); } });
        }
        @Override Sending sending() { return new Sending(Sending.Kind.READY,computers,computers.get(0),"",""); }
        @Override void send(String text,String title,String computer,UserAccount.Sent sent) { texts.add(text); waiting=sent; }
        void answer(UserAccount.Outcome outcome) { instrumentation.runOnMainSync(() -> { UserAccount.Sent sent=waiting; waiting=null; sent.done(outcome,"练习"); }); instrumentation.waitForIdleSync(); }
        BufferSession buffer() { try { java.lang.reflect.Field field=RimesInputMethodService.class.getDeclaredField("buffer"); field.setAccessible(true); return (BufferSession)field.get(service); } catch(ReflectiveOperationException impossible) { throw new AssertionError(impossible); } }
        String buffered() { AtomicReference<String> text=new AtomicReference<>(); instrumentation.runOnMainSync(() -> text.set(buffer().text())); return text.get(); }
        void delete() { instrumentation.runOnMainSync(() -> { try { java.lang.reflect.Method delete=RimesInputMethodService.class.getDeclaredMethod("delete"); delete.setAccessible(true); delete.invoke(service); } catch(ReflectiveOperationException impossible) { throw new AssertionError(impossible); } }); instrumentation.waitForIdleSync(); }
        private int letters;
        /** Puts a text into the Buffer the way a user can: from 信箱, with the Buffer on. */
        void write(String text) throws Exception { account().receive(letter("w"+System.nanoTime()+letters++,text,"")); if(!selected("keyboard.entry.buffer")) { press("keyboard.entry.buffer"); until("the Buffer on",() -> selected("keyboard.entry.buffer")); } press("keyboard.entry.mailbox"); until("the text in the list",() -> keyText("keyboard.devices").contains(text)); press("keyboard.devices.text"); until("in the Buffer",() -> buffered().endsWith(text)); }
        void plane() { press("发送到“书房的电脑”"); }
    }
    private PracticeComputer sender(PracticeSite site) throws Exception { UserAccount account=fresh(site); signIn(account); until("a device",() -> site.record!=null && account.devices().loaded && account.devices().signedIn); show(account); keyboardUp(); SystemClock.sleep(1000); return new PracticeComputer(); }
    /** The user goes on writing while a text is on its way. */
    private void writtenOn() throws Exception {
        if(!hasKeyboardTests()) return;
        try(PracticeSite site=new PracticeSite()) {
            PracticeComputer computer=sender(site);
            for(UserAccount.Outcome outcome:new UserAccount.Outcome[]{UserAccount.Outcome.SENT,UserAccount.Outcome.WAITING}) {
                computer.texts.clear(); computer.write("第一句。"); computer.plane(); computer.write("第二句。"); computer.answer(outcome); check(computer.buffered().equals("第二句。"),"only what was sent is gone after "+outcome+": "+computer.buffered());
                computer.plane(); computer.answer(UserAccount.Outcome.SENT); check(computer.texts.equals(java.util.Arrays.asList("第一句。","第二句。")) && computer.buffered().isEmpty(),"each sentence goes out once: "+computer.texts);
            }
            computer.write("第三句。"); computer.plane(); computer.delete(); computer.write("改过的第三句。"); computer.answer(UserAccount.Outcome.SENT); check(computer.buffered().equals("改过的第三句。"),"what was edited stays as it is"); check(written().isEmpty(),"nothing went into the app");
        } catch(AssertionError failed) { picture("failed"); throw failed; } finally { finish(UserAccount.of(context)); }
    }
    /** The user has left the field before the text is refused. */
    private void refusedAfterLeaving() throws Exception {
        if(!hasKeyboardTests()) return; int plain=android.text.InputType.TYPE_CLASS_TEXT|android.text.InputType.TYPE_TEXT_FLAG_MULTI_LINE,secret=android.text.InputType.TYPE_CLASS_TEXT|android.text.InputType.TYPE_TEXT_VARIATION_PASSWORD;
        try(PracticeSite site=new PracticeSite()) {
            PracticeComputer computer=sender(site); String text="还没送到的一段话"; computer.write(text); computer.plane();
            shell("input keyevent KEYCODE_HOME"); until("the keyboard is gone",() -> !computer.service.isInputViewShown() && computer.buffered().isEmpty()); computer.answer(UserAccount.Outcome.REFUSED); check(computer.buffered().isEmpty(),"nothing comes back without a field");
            shell("am start -n "+context.getPackageName()+"/org.scholay.rimes.android.SetupActivity -f 0x20020000"); until("the app is in front",() -> activity.hasWindowFocus());
            field(computer.service,secret); check(computer.buffered().isEmpty() && written().isEmpty(),"never in a private field");
            field(computer.service,plain); check(computer.buffered().equals(text),"it is back in the Buffer: "+computer.buffered()); check(written().isEmpty(),"and not in the app"); picture("34-keyboard-text-back");
            // Neither looked at nor used: it stays. Sent again and refused at once, it stays where it is.
            field(computer.service,plain); check(computer.buffered().equals(text),"it waits for the user"); computer.plane(); check(computer.texts.equals(java.util.Arrays.asList(text,text)),"it can be sent again"); computer.answer(UserAccount.Outcome.REFUSED); check(computer.buffered().equals(text),"a refusal in the same field leaves it");
            // The other field is there before the answer.
            computer.plane(); field(computer.service,plain); check(computer.buffered().isEmpty(),"on its way"); computer.answer(UserAccount.Outcome.REFUSED); check(computer.buffered().equals(text) && written().isEmpty(),"back at once"); computer.plane(); field(computer.service,plain); computer.answer(UserAccount.Outcome.SENT); check(computer.buffered().isEmpty(),"what arrived does not come back");
            computer.write(text); computer.plane(); field(computer.service,plain); computer.answer(UserAccount.Outcome.REFUSED); computer.delete(); check(computer.buffered().isEmpty(),"deleted by the user"); field(computer.service,plain); check(computer.buffered().isEmpty() && written().isEmpty(),"and gone for good");
        } catch(AssertionError failed) { picture("failed"); throw failed; } finally { finish(UserAccount.of(context)); }
    }
    /** A shown view of the keyboard's window, by its tag or by what it is called. */
    View key(String name) {
        AtomicReference<View> found=new AtomicReference<>();
        instrumentation.runOnMainSync(() -> { for(View root:android.view.inspector.WindowInspector.getGlobalWindowViews()) if(root!=activity.getWindow().getDecorView()) { View one=search(root,name); if(one!=null) found.set(one); } }); return found.get();
    }
    private static View search(View view,String name) {
        if(view.getVisibility()!=View.VISIBLE) return null; if((name.equals(view.getTag()) || view.getContentDescription()!=null && name.contentEquals(view.getContentDescription())) && view.isShown()) return view;
        if(view instanceof ViewGroup) for(int i=0;i<((ViewGroup)view).getChildCount();i++) { View one=search(((ViewGroup)view).getChildAt(i),name); if(one!=null) return one; } return null;
    }
    /** Taps a key, which never takes the main thread long. */
    void press(String name) { until("the key "+name,() -> key(name)!=null && key(name).isEnabled()); View view=key(name); long[] took={0}; instrumentation.runOnMainSync(() -> { long start=SystemClock.elapsedRealtime(); view.performClick(); took[0]=SystemClock.elapsedRealtime()-start; }); check(took[0]<400,"a key never waits: "+name+" took "+took[0]+" ms"); instrumentation.waitForIdleSync(); }
    /** Through its entry in the top row, where 信箱 always is. */
    void openInbox() { press("keyboard.entry.mailbox"); until("the list",() -> key("keyboard.devices")!=null); }
    /** The entry 信箱 carries its dot, and says how many texts were not seen. */
    boolean unread(int count) { View entry=key("keyboard.entry.mailbox"); return entry!=null && context.getString(R.string.entry_mailbox_unread,context.getString(R.string.entry_mailbox),count).contentEquals(entry.getContentDescription()); }
    /** A real touch at the middle of a key, through the keyboard's window: whether the key under the finger is that key. */
    boolean touched(String name) {
        until("the key "+name,() -> key(name)!=null && key(name).isEnabled()); View view=key(name); boolean[] pressed={false};
        instrumentation.runOnMainSync(() -> {
            View root=view.getRootView(); int[] at=new int[2],origin=new int[2]; view.getLocationInWindow(at); root.getLocationInWindow(origin);
            float x=at[0]-origin[0]+view.getWidth()/2f,y=at[1]-origin[1]+view.getHeight()/2f; long down=SystemClock.uptimeMillis();
            android.view.MotionEvent event=android.view.MotionEvent.obtain(down,down,android.view.MotionEvent.ACTION_DOWN,x,y,0); root.dispatchTouchEvent(event); event.recycle(); pressed[0]=view.isPressed();
            event=android.view.MotionEvent.obtain(down,SystemClock.uptimeMillis(),android.view.MotionEvent.ACTION_UP,x,y,0); root.dispatchTouchEvent(event); event.recycle();
        }); instrumentation.waitForIdleSync(); SystemClock.sleep(120); return pressed[0];
    }
    boolean selected(String name) { View view=key(name); return view!=null && view.isSelected(); }
    void hold(String name) { until("the key "+name,() -> key(name)!=null && key(name).isEnabled()); View view=key(name); instrumentation.runOnMainSync(view::performLongClick); instrumentation.waitForIdleSync(); }
    String written() { AtomicReference<String> text=new AtomicReference<>(); instrumentation.runOnMainSync(() -> text.set(editor.getText().toString())); return text.get(); }
    String keyText(String name) { View view=key(name); if(view==null) return ""; StringBuilder all=new StringBuilder(); instrumentation.runOnMainSync(() -> collect(view,all)); return all.toString(); }
    /** 胶囊 in the app: the notes are listed, added, changed and deleted. The fields of the editor are in a window of their own. */
    private void notesInTheApp() throws Exception {
        CapsuleNotes store=new CapsuleNotes(context); for(CapsuleNotes.Note old:store.load()) store.remove(old.id);
        tap("settings.tab.hub"); tap("settings.segment.capsule"); until("the empty page of 胶囊",() -> find("settings.capsule.add")!=null && find("settings.capsule.note")==null); picture("15-capsule-empty");
        tap("settings.capsule.add"); until("the editor",() -> key("settings.capsule.text")!=null && key("settings.capsule.title")!=null);
        fill("settings.capsule.text","   "); dialogButton(android.R.id.button1); SystemClock.sleep(300); check(key("settings.capsule.text")!=null && store.load().isEmpty(),"a note without text is not kept, and the editor stays");
        fill("settings.capsule.title","地址"); fill("settings.capsule.text","上海市某路 1 号\n二单元"); dialogButton(android.R.id.button1);
        until("the note is kept and listed",() -> store.load().size()==1 && find("settings.capsule.note")!=null && key("settings.capsule.text")==null);
        CapsuleNotes.Note made=store.load().get(0); check(made.title.equals("地址") && made.text.equals("上海市某路 1 号\n二单元") && String.valueOf(find("settings.capsule.note").getContentDescription()).startsWith("地址"),"with its title and its text"); picture("15-capsule");
        tap("settings.capsule.note"); until("the editor with the note",() -> key("settings.capsule.text")!=null && ((EditText)key("settings.capsule.text")).getText().toString().equals(made.text) && ((EditText)key("settings.capsule.title")).getText().toString().equals("地址"));
        fill("settings.capsule.title",""); fill("settings.capsule.text","上海市某路 2 号"); dialogButton(android.R.id.button1);
        until("the note is changed",() -> store.load().size()==1 && store.load().get(0).text.equals("上海市某路 2 号") && key("settings.capsule.text")==null);
        check(store.load().get(0).id.equals(made.id) && store.load().get(0).title.isEmpty() && store.load().get(0).created==made.created && String.valueOf(find("settings.capsule.note").getContentDescription()).startsWith("上海市某路 2 号"),"it is the same note, listed by its first line now");
        tap("settings.capsule.note"); until("the editor",() -> key("settings.capsule.text")!=null); dialogButton(android.R.id.button2); until("cancelled",() -> key("settings.capsule.text")==null); check(store.load().size()==1,"cancelling changes nothing");
        tap("settings.capsule.note"); until("the editor",() -> key("settings.capsule.text")!=null); dialogButton(android.R.id.button3); until("the question",() -> key("settings.capsule.text")==null && dialogHas(android.R.id.button1)); check(store.load().size()==1,"deleting asks first");
        dialogButton(android.R.id.button1); until("deleted",() -> store.load().isEmpty() && find("settings.capsule.note")==null && find("settings.capsule.add")!=null);
    }
    private void fill(String tag,String text) { View field=key(tag); instrumentation.runOnMainSync(() -> ((EditText)field).setText(text)); instrumentation.waitForIdleSync(); }
    private View dialogView(int id) {
        AtomicReference<View> found=new AtomicReference<>();
        instrumentation.runOnMainSync(() -> { for(View root:android.view.inspector.WindowInspector.getGlobalWindowViews()) if(root!=activity.getWindow().getDecorView()) { View one=root.findViewById(id); if(one!=null && one.isShown()) found.set(one); } }); return found.get();
    }
    private boolean dialogHas(int id) { return dialogView(id)!=null; }
    private void dialogButton(int id) throws Exception { until("a dialog's button",() -> dialogHas(id)); View button=dialogView(id); instrumentation.runOnMainSync(button::performClick); instrumentation.waitForIdleSync(); }
    /** 胶囊 › 笔记 in the keyboard: keeping from each place, and every action of a note with the Buffer off and on. It starts and ends with the Buffer off. */
    private void notesInTheKeyboard(String text,String add,String commit) throws Exception {
        CapsuleNotes store=new CapsuleNotes(context); for(CapsuleNotes.Note old:store.load()) store.remove(old.id);
        String before=written(),next=context.getString(R.string.insert_next),back=context.getString(R.string.backspace),second="要留着再用的一句";
        press("keyboard.entry.capsule"); until("胶囊",() -> key("keyboard.capsule")!=null); press("keyboard.capsule.item.notes");
        until("the empty page 笔记",() -> selected("keyboard.capsule.item.notes") && key("keyboard.notes.empty")!=null && key("keyboard.notes.entry")==null && key("keyboard.clipboard.entry")==null); check(!key("keyboard.notes.keep").isEnabled() && !selected("keyboard.entry.buffer"),"nothing to keep without a text in the Buffer"); picture("20-keyboard-notes-empty");
        // 存进胶囊, from a text that came and from a clipboard entry. The lists stay open, and nothing is typed.
        press("keyboard.entry.mailbox"); until("the texts",() -> keyText("keyboard.devices").contains(text)); hold("keyboard.devices.text"); until("the menu",() -> key("keyboard.item.menu.keep")!=null); picture("20-keyboard-item-menu-keep");
        press("keyboard.item.menu.keep"); until("the text is kept",() -> store.load().size()==1 && store.load().get(0).text.equals(text)); check(key("keyboard.devices.text")!=null && written().equals(before) && !selected("keyboard.entry.buffer"),"keeping a received text leaves it in its list and types nothing");
        instrumentation.runOnMainSync(() -> context.getSystemService(android.content.ClipboardManager.class).setPrimaryClip(android.content.ClipData.newPlainText("",second)));
        press("keyboard.entry.capsule"); until("胶囊 opens on the page it was left on",() -> selected("keyboard.capsule.item.notes") && key("keyboard.notes.entry")!=null);
        press("keyboard.capsule.item.clipboard"); until("the clipboard",() -> selected("keyboard.capsule.item.clipboard") && key("keyboard.notes.entry")==null); press(context.getString(R.string.clipboard_collect)); until("collected",() -> key("keyboard.clipboard.entry")!=null);
        hold("keyboard.clipboard.entry"); until("the menu",() -> key("keyboard.item.menu.keep")!=null && key("keyboard.item.menu.other")!=null && key("keyboard.item.menu.delete")!=null); press("keyboard.item.menu.keep");
        until("the entry is kept",() -> store.load().size()==2 && store.load().get(0).text.equals(second)); check(key("keyboard.clipboard.entry")!=null && written().equals(before),"keeping a clipboard entry leaves it there and types nothing");
        press(context.getString(R.string.clipboard_delete)); until("the clipboard is empty again",() -> key("keyboard.clipboard.entry")==null);
        press("keyboard.capsule.item.notes"); until("both notes are listed",() -> keyText("keyboard.notes").contains(text) && keyText("keyboard.notes").contains(second) && key("keyboard.notes.empty")==null); picture("20-keyboard-notes");
        check(String.valueOf(key("keyboard.notes.entry").getContentDescription()).startsWith(commit),"without the Buffer a tap is said to put the note into the app");
        // Buffer off: a tap puts the note into the app, once.
        press("keyboard.notes.entry"); until("into the app",() -> written().equals(before+second) && key("keyboard.capsule")==null && selected("keyboard.entry.keyboard")); SystemClock.sleep(400);
        check(written().equals(before+second) && !selected("keyboard.entry.buffer") && key("keyboard.pet.buffer")==null,"exactly once, and the Buffer stays off");
        // Buffer off: the menu offers the Buffer, which it turns on.
        press("keyboard.entry.capsule"); until("the notes",() -> key("keyboard.notes.entry")!=null); hold("keyboard.notes.entry");
        until("the menu of a note",() -> key("keyboard.item.menu.edit")!=null && key(add)!=null && key("keyboard.item.menu.delete")!=null); picture("20-keyboard-note-menu");
        press("keyboard.item.menu.other"); until("into the Buffer",() -> selected("keyboard.entry.buffer") && key("keyboard.capsule")==null && key(next)!=null && key(next).isEnabled()); check(written().equals(before+second),"加入缓冲区 turns the Buffer on and types nothing");
        // Buffer on: 存当前缓冲区文字 keeps what the Buffer holds, and the Buffer keeps it too.
        press("keyboard.entry.mailbox"); until("the texts",() -> keyText("keyboard.devices").contains(text)); press("keyboard.devices.text"); until("a second text in the Buffer",() -> key("keyboard.devices")==null);
        press("keyboard.entry.capsule"); until("the notes under the Buffer",() -> key("keyboard.notes.entry")!=null && key("keyboard.notes.keep").isEnabled() && String.valueOf(key("keyboard.notes.entry").getContentDescription()).startsWith(add)); picture("20-keyboard-notes-buffer");
        press("keyboard.notes.keep"); until("the Buffer's text is kept",() -> store.load().size()==3 && store.load().get(0).text.startsWith(second) && store.load().get(0).text.endsWith(text));
        String both=store.load().get(0).text; check(key("keyboard.capsule")!=null && written().equals(before+second) && selected("keyboard.entry.buffer"),"and nothing left the Buffer or went into the app");
        // Buffer on: the menu offers the app; a tap adds to the Buffer.
        until("the new note is first",() -> keyText("keyboard.notes").indexOf(second)>=0 && String.valueOf(key("keyboard.notes.entry").getContentDescription()).contains(second)); hold("keyboard.notes.entry"); until("the menu",() -> key(commit)!=null);
        press("keyboard.item.menu.other"); until("straight into the app",() -> written().equals(before+second+both) && key("keyboard.capsule")==null); check(selected("keyboard.entry.buffer") && key(next).isEnabled(),"直接上屏 leaves the Buffer and its text alone");
        // 存进胶囊 where 清空 and 全部插入 are: the same text is not kept twice.
        hold("keyboard.entry.keyboard"); until("the keyboard's settings",() -> key("keyboard.settings")!=null); press("keyboard.settings.item.more"); press(context.getString(R.string.capsule_keep)); SystemClock.sleep(300);
        check(store.load().size()==3 && store.load().get(0).text.equals(both),"the Buffer's text is kept from 更多操作, and a text that is kept already is not kept twice"); press("keyboard.entry.keyboard"); until("the keys",() -> key("keyboard.settings")==null && key("q")!=null);
        // 编辑 waits for an empty Buffer.
        press("keyboard.entry.capsule"); until("the notes",() -> key("keyboard.notes.entry")!=null); hold("keyboard.notes.entry"); until("the menu",() -> key("keyboard.item.menu.edit")!=null); press("keyboard.item.menu.edit"); SystemClock.sleep(300);
        check(key("keyboard.capsule")!=null && key("keyboard.buffer.note")==null && store.load().get(0).text.equals(both),"a note is not loaded over a text in the Buffer");
        press("keyboard.entry.keyboard"); until("the keys",() -> key("keyboard.capsule")==null && key("q")!=null);
        for(int i=0;i<6 && key(next).isEnabled();i++) press(back); until("the Buffer is empty",() -> !key(next).isEnabled());
        // 编辑: the note goes into the Buffer, the keyboard changes it, 存回笔记 writes it back.
        press("keyboard.entry.capsule"); until("the notes",() -> key("keyboard.notes.entry")!=null); hold("keyboard.notes.entry"); until("the menu",() -> key("keyboard.item.menu.edit")!=null); press("keyboard.item.menu.edit");
        until("the note is in the Buffer",() -> key("keyboard.buffer.note")!=null && key("keyboard.capsule")==null && selected("keyboard.entry.buffer") && selected("keyboard.entry.keyboard") && key(next).isEnabled()); picture("20-keyboard-note-edit");
        press("keyboard.entry.mailbox"); until("the texts",() -> keyText("keyboard.devices").contains(text)); press("keyboard.devices.text"); until("more text in the Buffer",() -> key("keyboard.devices")==null && key("keyboard.buffer.note")!=null && key("keyboard.buffer.note").isEnabled());
        press("keyboard.buffer.note"); until("saved back",() -> store.load().get(0).text.equals(both+text) && key("keyboard.buffer.note")==null && !key(next).isEnabled());
        check(store.load().size()==3 && written().equals(before+second+both) && selected("keyboard.entry.buffer"),"the note has the Buffer's text, the Buffer is empty, and nothing went into the app");
        // 删除.
        press("keyboard.entry.capsule"); until("the notes",() -> key("keyboard.notes.entry")!=null); hold("keyboard.notes.entry"); until("the menu",() -> key("keyboard.item.menu.delete")!=null); press("keyboard.item.menu.delete");
        until("deleted",() -> store.load().size()==2 && !keyText("keyboard.notes").contains(both)); check(key("keyboard.capsule")!=null,"the list stays open");
        // A Buffer that is switched off gives the change of a note up.
        hold("keyboard.notes.entry"); until("the menu",() -> key("keyboard.item.menu.edit")!=null); press("keyboard.item.menu.edit"); until("a note in the Buffer",() -> key("keyboard.buffer.note")!=null);
        String kept=store.load().get(0).text; press("keyboard.entry.buffer"); until("the Buffer off",() -> !selected("keyboard.entry.buffer") && key("keyboard.pet.buffer")==null);
        press("keyboard.entry.buffer"); until("the Buffer on",() -> selected("keyboard.entry.buffer")); check(key("keyboard.buffer.note")==null && store.load().get(0).text.equals(kept),"and the note is as it was");
        for(int i=0;i<6 && key(next).isEnabled();i++) press(back);
        press("keyboard.entry.buffer"); until("the Buffer off",() -> !selected("keyboard.entry.buffer") && key("keyboard.pet.buffer")==null);
        for(CapsuleNotes.Note note:store.load()) store.remove(note.id);
    }
    /** The rule of the items once more with the column of tools unfolded: 收件, 剪贴板 and 笔记, Buffer on and off. It starts and ends with the Buffer off and the column folded away. */
    private void itemsBesideTheColumn(String text,String add,String commit) throws Exception {
        CapsuleNotes store=new CapsuleNotes(context); for(CapsuleNotes.Note old:store.load()) store.remove(old.id); String note="笔记里的一句",clip="剪贴板里的另一句",next=context.getString(R.string.insert_next),back=context.getString(R.string.backspace);
        check(store.add(null,note,System.currentTimeMillis())==CapsuleNotes.Result.SAVED,"a note to use");
        instrumentation.runOnMainSync(() -> context.getSystemService(android.content.ClipboardManager.class).setPrimaryClip(android.content.ClipData.newPlainText("",clip)));
        press("keyboard.entry.buffer"); until("the Buffer",() -> selected("keyboard.entry.buffer") && key("keyboard.buffer.tool")!=null); press("keyboard.buffer.tool"); until("the column unfolded",() -> key("keyboard.tools")!=null);
        press("keyboard.entry.capsule"); press("keyboard.capsule.item.clipboard"); until("the clipboard",() -> selected("keyboard.capsule.item.clipboard")); press(context.getString(R.string.clipboard_collect)); until("collected",() -> key("keyboard.clipboard.entry")!=null);
        press("keyboard.entry.keyboard"); until("the keys beside the column",() -> key("keyboard.capsule")==null && key("keyboard.tools")!=null && key("q")!=null);
        String[] names={"收件","剪贴板","笔记"},rows={"keyboard.devices.text","keyboard.clipboard.entry","keyboard.notes.entry"},texts={text,clip,note};
        for(int i=0;i<3;i++) {
            final int at=i; String before=written(); Work open=() -> { press(at==0?"keyboard.entry.mailbox":"keyboard.entry.capsule"); if(at>0) press(at==1?"keyboard.capsule.item.clipboard":"keyboard.capsule.item.notes"); until("the list "+names[at],() -> key(rows[at])!=null); };
            // Buffer on, column unfolded: a tap adds to the Buffer, and the keys come back beside the column.
            open.run(); check(key("keyboard.tools")==null && selected("keyboard.entry.buffer") && String.valueOf(key(rows[at]).getContentDescription()).startsWith(add),names[at]+": the panel has the room of the column, and a tap is said to add");
            press(rows[at]); until(names[at]+": added to the Buffer",() -> key(rows[at])==null && key("keyboard.tools")!=null && key("q")!=null && key(next).isEnabled()); check(written().equals(before) && selected("keyboard.entry.keyboard"),names[at]+": nothing went into the app, and the column is there again");
            for(int n=0;n<6 && key(next).isEnabled();n++) press(back); until("the Buffer is empty",() -> !key(next).isEnabled());
            // Buffer on: the menu puts it into the app, once; the column stays.
            open.run(); hold(rows[at]); until("the menu",() -> key("keyboard.item.menu.other")!=null && key(commit)!=null); press("keyboard.item.menu.other");
            until(names[at]+": into the app",() -> written().equals(before+texts[at]) && key(rows[at])==null && key("keyboard.tools")!=null); SystemClock.sleep(300); check(written().equals(before+texts[at]) && !key(next).isEnabled() && selected("keyboard.entry.buffer"),names[at]+": once, and nothing in the Buffer");
            // Buffer off: no column; a tap puts it into the app, once.
            press("keyboard.entry.buffer"); until("the Buffer off",() -> !selected("keyboard.entry.buffer") && key("keyboard.tools")==null && key("keyboard.buffer.tool")==null);
            open.run(); check(String.valueOf(key(rows[at]).getContentDescription()).startsWith(commit),names[at]+": without the Buffer a tap is said to go into the app"); press(rows[at]);
            until(names[at]+": into the app",() -> written().equals(before+texts[at]+texts[at]) && key(rows[at])==null); SystemClock.sleep(300); check(written().equals(before+texts[at]+texts[at]) && !selected("keyboard.entry.buffer") && key("keyboard.tools")==null,names[at]+": once, the Buffer stays off, and no column comes");
            // Buffer off: the menu turns the Buffer on, and the column is unfolded as it was left.
            open.run(); hold(rows[at]); until("the menu",() -> key("keyboard.item.menu.other")!=null && key(add)!=null); press("keyboard.item.menu.other");
            until(names[at]+": the Buffer on, with the column",() -> selected("keyboard.entry.buffer") && key(rows[at])==null && key("keyboard.tools")!=null && key("q")!=null && key(next).isEnabled()); check(written().equals(before+texts[at]+texts[at]),names[at]+": and nothing more went into the app");
            for(int n=0;n<6 && key(next).isEnabled();n++) press(back); until("the Buffer is empty",() -> !key(next).isEnabled());
        }
        press("keyboard.entry.capsule"); press("keyboard.capsule.item.clipboard"); until("the clipboard",() -> key("keyboard.clipboard.entry")!=null); press(context.getString(R.string.clipboard_delete)); until("deleted",() -> key("keyboard.clipboard.entry")==null);
        press("keyboard.entry.keyboard"); until("the keys",() -> key("keyboard.tools")!=null && key("q")!=null); press("keyboard.tools.item.collapse"); until("folded away",() -> key("keyboard.tools")==null);
        press("keyboard.entry.buffer"); until("the Buffer off",() -> !selected("keyboard.entry.buffer")); for(CapsuleNotes.Note left:store.load()) store.remove(left.id);
    }
    boolean hasKeyboardTests() { return Build.VERSION.SDK_INT>=29; }
    private void keyboard() throws Exception {
        if(!hasKeyboardTests()) return;
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=fresh(site); signIn(account); until("a device",() -> site.record!=null && account.devices().loaded && account.devices().signedIn); show(account); notesInTheApp(); keyboardUp(); picture("16-keyboard");
            account.receive(letter("k1","从电脑来的一句话","")); check(selected("keyboard.entry.keyboard") && key("keyboard.inbox")==null,"the keyboard comes up as 键盘");
            // 键盘 once more: its settings, in a ribbon over the keys.
            press("keyboard.entry.keyboard"); until("the settings",() -> selected("keyboard.settings.item.pets") && selected("keyboard.entry.keyboard")); picture("16-keyboard-settings");
            press("keyboard.settings.item.keys"); until("the page of keys",() -> selected("keyboard.settings.item.keys") && key("布局 26 键")!=null); picture("16-keyboard-settings-keys");
            press("keyboard.settings.item.more"); until("the page of actions",() -> selected("keyboard.settings.item.more") && key(context.getString(R.string.switch_keyboard))!=null); picture("16-keyboard-settings-more");
            check(key("keyboard.action.inbox")==null && key("keyboard.action.send")==null && key(context.getString(R.string.clipboard_history))==null,"信箱, sending and the clipboard have left the settings");
            press("keyboard.entry.keyboard"); until("back at the keys",() -> key("keyboard.settings")==null && key("q")!=null && selected("keyboard.entry.keyboard"));
            // 缓冲区 is a switch: on, the Buffer stands above the keys, and the place below stays 键盘.
            int full=key("q").getWidth(); check(!selected("keyboard.entry.buffer") && key("keyboard.pet.buffer")==null,"the Buffer starts off");
            press("keyboard.entry.buffer"); until("the Buffer",() -> selected("keyboard.entry.buffer") && selected("keyboard.entry.keyboard") && key("q")!=null && (key("keyboard.buffer.tool")!=null || key("keyboard.tools")!=null));
            // The column of tools is folded away until the user unfolds it; an earlier run may have left it unfolded.
            if(key("keyboard.tools")!=null) press("keyboard.tools.item.collapse");
            until("the folded column",() -> key("keyboard.tools")==null && key("缓冲区工具：缓冲区")!=null && key("q").getWidth()==full); picture("16-keyboard-buffer-folded");
            check(touched("q") && touched("p"),"the finger finds the keys at their whole width"); until("letters are being written",() -> key("keyboard.entries")==null);
            press(context.getString(R.string.backspace)); press(context.getString(R.string.backspace)); until("the letters are gone",() -> key("keyboard.entries")!=null && selected("keyboard.entry.buffer"));
            press("keyboard.buffer.tool"); until("the column",() -> key("keyboard.tools")!=null && selected("keyboard.tools.item.") && key("keyboard.buffer.tool")==null && key("q").getWidth()<full); picture("16-keyboard-buffer");
            check(key("缓冲区插件：翻译")!=null && key("keyboard.tools.settings")!=null && key("收起工具栏")!=null,"the tools stand beside the keys");
            // A finger on the narrower keys lands on the key under it.
            for(String letter:new String[]{"q","p","m"}) check(touched(letter),"the finger finds "+letter+" beside the column");
            until("letters are being written",() -> key("keyboard.entries")==null); press(context.getString(R.string.backspace)); press(context.getString(R.string.backspace)); press(context.getString(R.string.backspace));
            until("the letters are gone",() -> key("keyboard.entries")!=null && selected("keyboard.entry.buffer"));
            // The other layouts beside the column: numbers, symbols, nine keys, chord keys.
            press("数字与字母"); until("the numbers",() -> key("q")==null && key("1")!=null && key("keyboard.tools")!=null); picture("16-keyboard-buffer-numbers"); check(touched("1"),"the finger finds 1 beside the column");
            until("a digit in the Buffer",() -> key(context.getString(R.string.insert_next)).isEnabled()); press(context.getString(R.string.backspace)); until("gone again",() -> !key(context.getString(R.string.insert_next)).isEnabled());
            press("符号页"); until("the symbols",() -> key("keyboard.tools")!=null); SystemClock.sleep(300); picture("16-keyboard-buffer-symbols");
            press("数字与字母"); until("the letters",() -> key("q")!=null);
            KeyboardSettings layouts=new KeyboardSettings(context); String layoutBefore=layouts.snapshot().layout;
            try {
                instrumentation.runOnMainSync(() -> layouts.setLayout("nineKey")); until("nine keys",() -> key("q")==null && key("keyboard.tools")!=null && key("数字与字母")!=null); SystemClock.sleep(300); picture("16-keyboard-buffer-nine");
                instrumentation.runOnMainSync(() -> layouts.setLayout("orthogonal")); SystemClock.sleep(800); until("the chord keys",() -> key("q")==null && key("keyboard.tools")!=null && key("keyboard.entries")!=null); SystemClock.sleep(300); picture("16-keyboard-buffer-chord");
            } finally { instrumentation.runOnMainSync(() -> layouts.setLayout(layoutBefore)); }
            until("the letters again",() -> key("q")!=null && key("keyboard.tools")!=null && selected("keyboard.tools.item."));
            press("缓冲区插件：翻译"); until("the tool in use",() -> selected("keyboard.tools.item.translate") && !selected("keyboard.tools.item.") && key("keyboard.tools")!=null); picture("16-keyboard-buffer-tool");
            press("keyboard.entry.buffer"); until("the Buffer off",() -> !selected("keyboard.entry.buffer") && selected("keyboard.entry.keyboard") && key("keyboard.tools")==null && key("q").getWidth()==full);
            press("keyboard.entry.buffer"); until("the tool is remembered",() -> selected("keyboard.entry.buffer") && selected("keyboard.tools.item.translate"));
            hold("缓冲区插件：作诗");
            until("the settings of a tool",() -> key("keyboard.plugin")!=null && selected("keyboard.tools.item.poem") && selected("keyboard.tools.settings") && selected("keyboard.entry.buffer")); picture("16-keyboard-plugin-settings");
            press("keyboard.tools.settings"); until("the keys again",() -> key("keyboard.plugin")==null && key("q")!=null && selected("keyboard.tools.item.poem"));
            // A panel over a Buffer that is on: the Buffer stays, the column and the Buffer's lower row make room.
            press("keyboard.entry.capsule"); until("a panel under the Buffer",() -> key("keyboard.capsule")!=null && key("keyboard.tools")==null && selected("keyboard.entry.capsule") && selected("keyboard.entry.buffer") && key("keyboard.pet.buffer")!=null); picture("18-keyboard-capsule-buffer");
            press("keyboard.entry.keyboard"); until("back at the keys",() -> key("keyboard.capsule")==null && key("keyboard.tools")!=null && key("q")!=null && selected("keyboard.entry.buffer") && selected("keyboard.entry.keyboard"));
            press("keyboard.tools.item."); until("the plain Buffer",() -> selected("keyboard.tools.item."));
            press("keyboard.tools.item.collapse"); until("folded away again",() -> key("keyboard.tools")==null && key("keyboard.buffer.tool")!=null && key("q").getWidth()==full);
            press("keyboard.entry.buffer"); until("plain typing again",() -> !selected("keyboard.entry.buffer") && key("keyboard.pet.buffer")==null && selected("keyboard.entry.keyboard") && key("q")!=null); check(written().isEmpty(),"choosing where types nothing");
            until("the dot on 信箱",() -> unread(1)); picture("17-keyboard-unread"); check(written().isEmpty(),"a text that comes is not typed");
            // 信箱 with the Buffer off: the panel brings no Buffer with it.
            press("keyboard.entry.mailbox"); until("the texts",() -> keyText("keyboard.devices").contains("从电脑来的一句话")); until("seen",() -> account.inbox().unread()==0); picture("18-keyboard-inbox"); check(written().isEmpty(),"nor when the list is open");
            until("the dot is gone",() -> !unread(1)); check(selected("keyboard.entry.mailbox") && !selected("keyboard.entry.keyboard") && selected("keyboard.mailbox.item.inbox"),"信箱 is selected, on the page 收件");
            check(!selected("keyboard.entry.buffer") && key("keyboard.pet.buffer")==null,"opening 信箱 does not turn the Buffer on");
            // The ribbon: the computers, of which there is none yet, and back.
            press("keyboard.mailbox.item.computers"); until("the page 电脑",() -> selected("keyboard.mailbox.item.computers") && !keyText("keyboard.devices.note").isEmpty()); picture("18-keyboard-computers-none"); check(key("keyboard.devices.text")==null && key("keyboard.devices.computer")==null,"no computer is paired: the page says what to do");
            press("keyboard.mailbox.item.inbox"); until("the texts again",() -> selected("keyboard.mailbox.item.inbox") && keyText("keyboard.devices").contains("从电脑来的一句话"));
            // The selected place closes its panel: back to 键盘, the Buffer as it was.
            press("keyboard.entry.mailbox"); until("closed by its entry",() -> key("keyboard.devices")==null && selected("keyboard.entry.keyboard")); check(!selected("keyboard.entry.buffer") && key("keyboard.pet.buffer")==null,"the Buffer is as it was: off");
            press("keyboard.entry.capsule"); until("胶囊",() -> selected("keyboard.entry.capsule") && selected("keyboard.capsule.item.clipboard")); picture("18-keyboard-capsule"); check(keyText("keyboard.capsule").contains(context.getString(R.string.clipboard_collect)) && !selected("keyboard.entry.buffer"),"the clipboard is the page of 胶囊, without the Buffer");
            press("keyboard.entry.keyboard"); until("键盘 closes it",() -> key("keyboard.capsule")==null && selected("keyboard.entry.keyboard") && key("keyboard.pet.buffer")==null); check(written().isEmpty(),"none of this typed anything");
            // A held text offers the other thing to do with it, and deleting it. With the Buffer off the other thing is the Buffer, which it turns on.
            String add=context.getString(R.string.clipboard_insert),commit=context.getString(R.string.item_commit),text="从电脑来的一句话";
            press("keyboard.entry.mailbox"); until("the texts",() -> keyText("keyboard.devices").contains(text)); check(String.valueOf(key("keyboard.devices.text").getContentDescription()).contains(commit),"without the Buffer a tap is said to put the text into the app");
            hold("keyboard.devices.text"); until("the menu",() -> key("keyboard.item.menu")!=null && key(add)!=null && key(context.getString(R.string.item_delete))!=null); picture("19-keyboard-item-menu");
            press("keyboard.item.menu.other"); until("the list is closed",() -> key("keyboard.devices")==null && key("keyboard.item.menu")==null && selected("keyboard.entry.buffer") && selected("keyboard.entry.keyboard")); check(written().isEmpty(),"加入缓冲区 turns the Buffer on and only fills it"); picture("19-keyboard-picked");
            // No computer to send to: the plane key inserts, as it always did.
            press(context.getString(R.string.insert_next)); until("now it is in the field",() -> written().equals(text)); check(account.devices().transfers.isEmpty(),"and nothing was sent");
            // With the Buffer on a tap adds the text to it, and the menu offers the app.
            if(!selected("keyboard.entry.buffer")) { press("keyboard.entry.buffer"); until("the Buffer on",() -> selected("keyboard.entry.buffer")); }
            press("keyboard.entry.mailbox"); until("the texts",() -> keyText("keyboard.devices").contains(text) && String.valueOf(key("keyboard.devices.text").getContentDescription()).contains(add));
            hold("keyboard.devices.text"); until("the menu",() -> key("keyboard.item.menu")!=null && key(commit)!=null);
            press("keyboard.item.menu.other"); until("straight into the app",() -> written().equals(text+text) && key("keyboard.devices")==null); check(selected("keyboard.entry.buffer") && key(context.getString(R.string.insert_next))!=null && !key(context.getString(R.string.insert_next)).isEnabled(),"直接上屏 leaves the Buffer on and adds nothing to it");
            press("keyboard.entry.mailbox"); until("the texts",() -> keyText("keyboard.devices").contains(text)); press("keyboard.devices.text");
            until("added to the Buffer",() -> key("keyboard.devices")==null && key(context.getString(R.string.insert_next))!=null && key(context.getString(R.string.insert_next)).isEnabled()); check(written().equals(text+text),"with the Buffer on a tap goes into the Buffer and not into the app");
            press(context.getString(R.string.backspace)); until("the Buffer is empty",() -> !key(context.getString(R.string.insert_next)).isEnabled());
            // With the Buffer off a tap puts the text into the app, once, and into nothing else.
            press("keyboard.entry.buffer"); until("the Buffer off",() -> !selected("keyboard.entry.buffer") && key("keyboard.pet.buffer")==null);
            press("keyboard.entry.mailbox"); until("the texts",() -> keyText("keyboard.devices").contains(text)); press("keyboard.devices.text");
            until("into the app",() -> written().equals(text+text+text) && key("keyboard.devices")==null && selected("keyboard.entry.keyboard")); SystemClock.sleep(400); check(written().equals(text+text+text) && !selected("keyboard.entry.buffer") && key("keyboard.pet.buffer")==null,"exactly once, and the Buffer stays off and empty");
            // 胶囊 does the same with what the user collected.
            String kept="剪贴板里的话"; instrumentation.runOnMainSync(() -> context.getSystemService(android.content.ClipboardManager.class).setPrimaryClip(android.content.ClipData.newPlainText("",kept)));
            press("keyboard.entry.capsule"); until("胶囊",() -> selected("keyboard.capsule.item.clipboard")); press(context.getString(R.string.clipboard_collect)); until("collected",() -> key("keyboard.clipboard.entry")!=null && keyText("keyboard.capsule").contains(kept)); picture("18-keyboard-capsule-entry");
            press("keyboard.clipboard.entry"); until("into the app",() -> written().equals(text+text+text+kept) && key("keyboard.capsule")==null); check(!selected("keyboard.entry.buffer"),"the Buffer stays off");
            press("keyboard.entry.buffer"); until("the Buffer on",() -> selected("keyboard.entry.buffer")); press("keyboard.entry.capsule"); until("the entry",() -> key("keyboard.clipboard.entry")!=null); press("keyboard.clipboard.entry");
            until("added to the Buffer",() -> key("keyboard.capsule")==null && key(context.getString(R.string.insert_next)).isEnabled()); check(written().equals(text+text+text+kept),"with the Buffer on it goes into the Buffer");
            press(context.getString(R.string.backspace)); until("the Buffer is empty",() -> !key(context.getString(R.string.insert_next)).isEnabled());
            press("keyboard.entry.capsule"); until("the entry",() -> key("keyboard.clipboard.entry")!=null); press(context.getString(R.string.clipboard_delete)); until("deleted",() -> key("keyboard.clipboard.entry")==null);
            press("keyboard.entry.keyboard"); until("the keys",() -> key("keyboard.capsule")==null && key("q")!=null); press("keyboard.entry.buffer"); until("the Buffer off",() -> !selected("keyboard.entry.buffer"));
            notesInTheKeyboard(text,add,commit);
            itemsBesideTheColumn(text,add,commit);
            instrumentation.runOnMainSync(() -> context.getSystemService(android.content.ClipboardManager.class).clearPrimaryClip());
            // The service hangs. Every key goes on.
            CountDownLatch hold=new CountDownLatch(1); site.hold=hold; account.refreshDevices(); SystemClock.sleep(200); openInbox(); check(EngineWorker.QUEUE.submit(() -> true).get(2,TimeUnit.SECONDS),"typing goes on while the service does not answer"); press("keyboard.devices.close"); hold.countDown(); site.hold=null;
        } catch(AssertionError failed) { picture("failed"); throw failed; } finally { UserAccount open=UserAccount.of(context); finish(open); }
    }
}
