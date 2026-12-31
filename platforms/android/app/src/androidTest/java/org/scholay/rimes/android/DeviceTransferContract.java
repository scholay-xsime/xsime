package org.scholay.rimes.android;

import android.app.Instrumentation;
import android.os.SystemClock;
import android.view.View;
import java.io.BufferedReader;
import java.io.File;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.InetAddress;
import java.net.Socket;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;
import org.json.JSONArray;
import org.json.JSONObject;
import org.scholay.xsime.service.HttpClient;

/**
 * This phone and a computer of the same account, through a practice service on the developer's
 * machine. `platforms/android/scripts/device-transfer.py` is the computer and the site's pages.
 */
final class DeviceTransferContract extends DevicesContract {
    private static final String COMPUTER="书房的电脑",WIDTH="habit/wubi86/full_shape",MARK="habit/wubi86/ascii_punct";
    private final String service; private final Socket socket; private final BufferedReader answers;
    private UserAccount phone; private File home; private boolean slow;

    private DeviceTransferContract(Instrumentation instrumentation,String pictures,String service,int port) throws Exception {
        super(instrumentation,pictures); this.service=service; if(!service.startsWith("http://127.0.0.1:")) throw new IllegalArgumentException("a practice service only");
        socket=new Socket(InetAddress.getByName("127.0.0.1"),port); socket.setSoTimeout(60_000); answers=new BufferedReader(new InputStreamReader(socket.getInputStream(),StandardCharsets.UTF_8));
    }
    private volatile boolean losesReceipts; private final AtomicInteger lost=new AtomicInteger(),receipts=new AtomicInteger();
    /** A connection that can break when this phone says what it has taken in. */
    @Override HttpClient http() {
        HttpClient real=super.http();
        return (method,url,headers,body,idle,total) -> {
            boolean receipt=url.endsWith("/api/relay/ack"); HttpClient.Exchange exchange=real.exchange(method,url,headers,body,idle,total);
            return new HttpClient.Exchange() {
                @Override public void run(HttpClient.Answer answer) throws java.io.IOException {
                    // The practice service is reached past the phone's own network. Without one, no service can be.
                    if(noNetwork()) throw new java.io.IOException("no network");
                    if(receipt && losesReceipts) { lost.incrementAndGet(); throw new java.io.IOException("lost"); } exchange.run(answer); if(receipt) receipts.incrementAndGet();
                }
                @Override public void cancel() { exchange.cancel(); }
            };
        };
    }
    private boolean noNetwork() { return context.getSystemService(android.net.ConnectivityManager.class).getActiveNetwork()==null; }
    static int run(Instrumentation instrumentation,String pictures,String service,int port,boolean slow) throws Exception {
        DeviceTransferContract contract=new DeviceTransferContract(instrumentation,pictures,service,port); contract.slow=slow;
        try { return contract.guarded(contract::all); } catch(Throwable failed) { if(contract.activity!=null) contract.picture("failed"); throw failed; } finally { contract.socket.close(); }
    }
    private Object ask(JSONObject question) throws Exception {
        OutputStream output=socket.getOutputStream(); output.write((question+"\n").getBytes(StandardCharsets.UTF_8)); output.flush(); JSONObject answer=new JSONObject(answers.readLine());
        if(answer.has("error")) throw new AssertionError("computer: "+answer.getString("error")); return answer.opt("result");
    }
    private void computer(String command) throws Exception { ask(new JSONObject().put("what","do").put("command",command)); }
    private JSONObject now() throws Exception { return (JSONObject)ask(new JSONObject().put("what","now")); }
    private interface Fact { boolean met() throws Exception; }
    private void eventually(String label,Fact fact) { until(label,() -> { try { return fact.met(); } catch(Exception failed) { throw new AssertionError(failed); } }); }
    private void member(boolean on) throws Exception { ask(new JSONObject().put("what","member").put("on",on)); }
    private void phoneSignsIn() {
        phone.signIn(page -> { new Thread(() -> { try { phone.answer((String)ask(new JSONObject().put("what","agree").put("page",page))); } catch(Exception failed) { phone.cancelSignIn(); } }).start(); return true; });
        until("the phone is signed in",() -> phone.state().signedIn() && !phone.state().busy && phone.devices().loaded && phone.devices().signedIn);
    }
    private List<String> computerTexts() throws Exception { List<String> all=new ArrayList<>(); JSONArray rows=now().optJSONArray("texts"); for(int i=0;rows!=null && i<rows.length();i++) all.add(rows.getJSONObject(i).getString("text")); return all; }
    private int phoneHas(String text) { int count=0; for(DeviceInbox.Item item:phone.inbox().items()) if(text.equals(phone.inbox().text(item))) count++; return count; }
    private UserAccount.Outcome send(String text,String[] message) { AtomicReference<UserAccount.Outcome> outcome=new AtomicReference<>(); phone.send(text,"",phone.devices().computers.get(0).id,(result,said) -> { message[0]=said; outcome.set(result); }); until("an answer to sending",() -> outcome.get()!=null); return outcome.get(); }
    private String code() throws Exception { computer("show"); eventually("a code",() -> now().getJSONObject("pairing").getString("state").equals("showing")); return now().getJSONObject("pairing").getString("code"); }
    /** Through the app's own page, with the code as the camera would give it. */
    private void pair(String pictureName) throws Exception {
        tap("settings.tab.me"); if(find("devices.rename")==null) tap("me.devices"); until("can pair",() -> find("devices.pair")!=null && find("devices.pair").isEnabled()); tap("devices.pair"); DevicePages pages=devices(); String code=code(); instrumentation.runOnMainSync(() -> pages.ask(code));
        eventually("the computer asks",() -> now().getJSONObject("pairing").getString("state").equals("asking")); until("the phone says what to do",() -> (text().contains("请在电脑上点“允许”") || text().contains("Choose Allow on the computer"))); if(pictureName!=null) picture(pictureName+"-allow");
        computer("allow"); until("paired",() -> find("pairing.done")!=null); if(pictureName!=null) picture(pictureName+"-paired"); tap("pairing.done"); until("a computer to send to",() -> phone.devices().computers.size()==1); computer("close");
    }

    private void all() throws Exception {
        allowCamera(); home=folder(); phone=account(service,home); show(phone); phoneSignsIn(); check(!phone.devices().canSend,"an ordinary account cannot send");
        ask(new JSONObject().put("what","computer").put("name",COMPUTER)); member(true); computer("account"); phone.load(); until("a member",() -> phone.devices().canSend); eventually("the computer too",() -> now().getJSONObject("may").getBoolean("send"));
        codes(); pair("20-pairing"); devicesPage(); texts(); keyboardSends(); offline(); networkReturns(); settingsBothWays(); removedWhileSending(); goodbye();
    }
    private void codes() throws Exception {
        // The computer has closed it. Nobody answers, and after five minutes the phone says why.
        String old=code(); computer("close"); phone.scan(old,() -> {}); until("waiting for a computer that shows it no longer",() -> phone.devices().pairing.equals("waiting"));
        if(slow) { long end=SystemClock.elapsedRealtime()+330_000; while(!phone.devices().pairing.equals("failed") && SystemClock.elapsedRealtime()<end) SystemClock.sleep(1000); check(phone.devices().pairing.equals("failed") && (phone.devices().pairingFailure.contains("过期") || phone.devices().pairingFailure.contains("expired")),"an expired code is said to be: "+phone.devices().pairing+" "+phone.devices().pairingFailure); }
        check(phone.devices().recipients==0,"nobody is trusted"); phone.closePairing(); until("closed",() -> phone.devices().pairing.equals("idle"));
        // One character read wrongly.
        String wrong=code(); int at=wrong.length()-6; phone.scan(wrong.substring(0,at)+(wrong.charAt(at)=='A'?'B':'A')+wrong.substring(at+1),() -> {}); until("a code with a mistake",() -> !phone.devices().pairing.equals("idle")); SystemClock.sleep(2000); check(phone.devices().recipients==0 && !now().getJSONObject("pairing").getString("state").equals("asking"),"the computer asks nobody, the phone is "+phone.devices().pairing); phone.closePairing(); computer("close"); until("closed again",() -> phone.devices().pairing.equals("idle"));
        String refused=code(); phone.scan(refused,() -> {}); try { eventually("the computer asks",() -> now().getJSONObject("pairing").getString("state").equals("asking")); } catch(AssertionError failed) { throw new AssertionError(failed.getMessage()+"; the phone is "+phone.devices().pairing+" "+phone.devices().pairingFailure+" "+phone.devices().problem+", the computer "+now().getJSONObject("pairing").getString("state"),failed); } computer("decline"); until("a no on the computer is said on the phone",() -> phone.devices().pairing.equals("failed")); check(phone.devices().recipients==0,"nobody is trusted after a no"); phone.closePairing(); computer("close"); until("closed once more",() -> phone.devices().pairing.equals("idle"));
    }
    private void devicesPage() throws Exception {
        until("the computer in the list",() -> text().contains(COMPUTER)); picture("21-devices-paired"); tap("devices.row"); until("its page",() -> find("devices.remove")!=null); picture("22-device"); tap("settings.back"); tap("settings.back"); picture("23-me-paired");
    }
    private void texts() throws Exception {
        String[] said={""}; String long_=new String(new char[19_000]).replace('\0','长');
        for(String text:new String[]{"你好，世界 🙂","第二条\u3000有\"引号\"和\\反斜线",long_}) { check(send(text,said)==UserAccount.Outcome.SENT,"sent: "+said[0]); computer("send "+text); }
        eventually("all on the computer",() -> computerTexts().size()==3 && computerTexts().contains(long_)); until("all on the phone",() -> phoneHas("你好，世界 🙂")==1 && phoneHas(long_)==1 && phone.inbox().items().size()==3); eventually("the phone's receipts",() -> { for(DeviceState.Transfer one:phone.devices().transfers) if(!one.state.equals("delivered")) return false; return phone.devices().transfers.size()==3; });
        // This phone has a text, but the service never hears that it has: it brings the text again.
        int before=phone.inbox().items().size(); losesReceipts=true; lost.set(0); computer("send 收据丢了"); until("taken in, and the receipt is lost",() -> phoneHas("收据丢了")==1 && lost.get()>0); phone.rest(); SystemClock.sleep(500); losesReceipts=false; int had=receipts.get(); phone.arrive(); until("the service brought it again, and hears now",() -> receipts.get()>had); SystemClock.sleep(500); check(phoneHas("收据丢了")==1 && phone.inbox().items().size()==before+1,"the same text twice is there once"); eventually("and the computer knows",() -> { JSONArray rows=now().getJSONArray("transfers"); for(int n=0;n<rows.length();n++) if(!rows.getString(n).equals("delivered")) return false; return rows.length()==4; });
        inboxPage(); until("the texts on their page",() -> find("inbox.item")!=null && text().contains("你好，世界")); picture("24-inbox-received"); tap("settings.tab.me"); tap("me.devices"); until("what was sent",() -> find("devices.transfer")!=null); picture("25-devices-sent");
    }
    private void keyboardSends() throws Exception {
        String plane="发送到“"+COMPUTER+"”"; keyboardUp(); computer("send 会议改到周五下午三点"); until("the dot",() -> unread(1)); picture("26-keyboard-unread"); check(written().isEmpty(),"what comes is not typed"); press("keyboard.entry.buffer"); until("the Buffer on",() -> selected("keyboard.entry.buffer")); press("keyboard.entry.mailbox"); until("the list",() -> keyText("keyboard.devices").contains("会议改到周五下午三点")); picture("27-keyboard-inbox");
        View row=key("keyboard.devices.text"); instrumentation.runOnMainSync(row::performClick); until("picked",() -> key("keyboard.devices")==null && key(plane)!=null && key(plane).isEnabled()); picture("28-keyboard-ready"); hold(plane); until("where to",() -> key("keyboard.devices.computer")!=null && selected("keyboard.mailbox.item.computers")); picture("29-keyboard-computers"); press("keyboard.devices.close");
        int had=computerTexts().size(); press(plane); eventually("on the computer",() -> computerTexts().size()==had+1 && computerTexts().get(had).equals("会议改到周五下午三点")); until("the Buffer let go of it",() -> key(plane)!=null && !key(plane).isEnabled()); picture("30-keyboard-sent"); check(written().isEmpty(),"and nothing went into the app");
    }
    private void offline() throws Exception {
        ask(new JSONObject().put("what","stop").put("name",COMPUTER)); String[] said={""}; check(send("它不在的时候",said)==UserAccount.Outcome.SENT,"a computer that is off: "+said[0]); check(phone.devices().transfers.get(0).state.equals("sent"),"sent, not delivered"); ask(new JSONObject().put("what","start").put("name",COMPUTER)); eventually("it gets it later",() -> computerTexts().contains("它不在的时候")); until("and then the phone knows",() -> phone.devices().transfers.get(0).state.equals("delivered"));
        // The other way round: this app is not running.
        int had=phone.inbox().items().size(); instrumentation.runOnMainSync(activity::finish); instrumentation.waitForIdleSync(); phone.close(); UserAccount.replace(null); computer("send 手机不在的时候"); phone=account(service,home); show(phone); until("what was sent meanwhile",() -> phoneHas("手机不在的时候")==1 && phone.inbox().items().size()==had+1);
    }
    /** This phone has no network, and the app is not in front, as when one writes with the keyboard in another app. */
    private void networkReturns() throws Exception {
        java.lang.reflect.Field listener=UserAccount.class.getDeclaredField("network"); listener.setAccessible(true); String[] said={""}; phone.rest(); SystemClock.sleep(500); check(listener.get(phone)==null,"nothing listens while nothing waits");
        try {
            shell("cmd connectivity airplane-mode enable"); until("no network",this::noNetwork); check(send("没有网的时候",said)==UserAccount.Outcome.WAITING,"it waits: "+said[0]); until("the phone listens for the network",() -> { try { return listener.get(phone)!=null; } catch(IllegalAccessException impossible) { throw new AssertionError(impossible); } }); SystemClock.sleep(1500); check(!computerTexts().contains("没有网的时候") && phone.devices().transfers.get(0).isWaiting(),"and has not left");
        } finally { shell("cmd connectivity airplane-mode disable"); }
        long end=SystemClock.elapsedRealtime()+90_000; while(noNetwork() && SystemClock.elapsedRealtime()<end) SystemClock.sleep(100); check(!noNetwork(),"the network is back");
        eventually("it goes out by itself",() -> computerTexts().contains("没有网的时候")); until("and nothing listens any more",() -> { try { return listener.get(phone)==null; } catch(IllegalAccessException impossible) { throw new AssertionError(impossible); } }); int count=0; for(String text:computerTexts()) if(text.equals("没有网的时候")) count++; check(count==1,"once"); phone.arrive();
    }
    private void settingsBothWays() throws Exception {
        SyncedSettings here=new SyncedSettings(preferences); computer("set "+WIDTH+" on"); computer("sync on"); tap("settings.tab.settings"); tap("settings.open.sync"); until("the switch",() -> find("sync.switch")!=null && switchOf("sync.switch").isEnabled()); tap("sync.switch"); until("up to date",() -> phone.devices().sync.equals("upToDate")); eventually("the computer's setting is here",() -> here.read().optBoolean(WIDTH)); picture("31-sync-on");
        KeyboardSettings settings=new KeyboardSettings(preferences); JSONObject habits=new JSONObject(preferences.getString(KeyboardSettings.KEY_INPUT_HABITS,"{}")); habits.getJSONObject("builtin:rimes_wubi").put("ascii_punct",true); preferences.edit().putString(KeyboardSettings.KEY_INPUT_HABITS,habits.toString()).commit(); eventually("a setting made here is there",() -> now().getJSONObject("settings").optBoolean(MARK)); check(settings.getTranslationDirection()!=null,"the other settings still read");
        // Both sides change something while the phone is away.
        phone.rest(); SystemClock.sleep(500); computer("set "+WIDTH+" off"); habits.getJSONObject("builtin:rimes_wubi").put("extended_charset",true); preferences.edit().putString(KeyboardSettings.KEY_INPUT_HABITS,habits.toString()).commit(); phone.arrive(); eventually("both changes on the phone",() -> !here.read().optBoolean(WIDTH,true) && here.read().optBoolean("habit/wubi86/extended_charset")); eventually("both on the computer",() -> !now().getJSONObject("settings").optBoolean(WIDTH,true) && now().getJSONObject("settings").optBoolean("habit/wubi86/extended_charset"));
        // The same setting on both sides: they agree on one of the two.
        phone.rest(); SystemClock.sleep(500); computer("set "+MARK+" off"); computer("set "+MARK+" on"); computer("set "+MARK+" off"); habits=new JSONObject(preferences.getString(KeyboardSettings.KEY_INPUT_HABITS,"{}")); habits.getJSONObject("builtin:rimes_wubi").put("ascii_punct",false); preferences.edit().putString(KeyboardSettings.KEY_INPUT_HABITS,habits.toString()).commit(); phone.arrive(); eventually("one answer for both",() -> here.read().optBoolean(MARK,true)==now().getJSONObject("settings").optBoolean(MARK,true) && phone.devices().sync.equals("upToDate"));
    }
    private void removedWhileSending() throws Exception {
        // The computer is removed by this phone while a text for it is on its way.
        AtomicReference<UserAccount.Outcome> outcome=new AtomicReference<>(); AtomicReference<String> said=new AtomicReference<>(); String id=phone.devices().computers.get(0).id; phone.remove(id); phone.send("移除的时候",""  ,id,(result,message) -> { said.set(message); outcome.set(result); }); until("sending ends",() -> outcome.get()!=null); check(outcome.get()==UserAccount.Outcome.SENT || said.get()!=null && !said.get().isEmpty(),"with an answer: "+outcome.get()+" "+said.get()); until("no longer trusted",() -> phone.devices().computers.isEmpty()); String[] later={""}; AtomicReference<UserAccount.Outcome> no=new AtomicReference<>(); phone.send("移除以后","",id,(result,message) -> { later[0]=message; no.set(result); }); until("nothing goes there",() -> no.get()!=null); check(no.get()==UserAccount.Outcome.REFUSED && !later[0].isEmpty(),"in words: "+later[0]);
        eventually("the computer is signed out",() -> !now().optBoolean("signed-in")); check(!computerTexts().contains("移除以后"),"and got nothing"); instrumentation.waitForIdleSync(); tap("settings.tab.me"); if(find("devices.rename")==null) tap("me.devices"); until("none left",() -> find("devices.row")==null); picture("32-devices-removed");
    }
    private void goodbye() throws Exception {
        // The phone is removed from the computer: it is signed out, and what it received stays.
        ask(new JSONObject().put("what","computer").put("name","另一台电脑")); int had=phone.inbox().items().size(); phone.showDevices(); until("another computer",() -> !phone.devices().unpaired.isEmpty()); picture("33-devices-other"); phone.signOut(); until("signed out",() -> !phone.state().signedIn() && !phone.devices().signedIn); check(phone.inbox().items().size()==had,"what was received stays"); finish(phone);
    }
}
