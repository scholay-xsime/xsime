package org.scholay.rimes.android;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.net.ConnectivityManager;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.SystemClock;
import java.io.File;
import java.lang.ref.WeakReference;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.function.Consumer;
import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;
import org.scholay.xsime.service.HttpClient;
import org.scholay.xsime.service.KeystoreSecrets;
import org.scholay.xsime.service.ServiceCore;
import org.scholay.xsime.service.UrlHttpClient;

/**
 * The account at xsime.com and this phone among the user's devices, for the app's pages and for the
 * keyboard: the one {@link ServiceCore} of this process. The app and the keyboard are the same process; no other one
 * may have it. Everything that can wait runs on threads of its own, and nothing is loaded before a
 * page or a question needs it, so typing never depends on any of this. Main-thread callers only
 * read {@link #state}. Nothing here is logged.
 */
final class UserAccount implements ServiceCore.Host {
    interface Listener {
        void accountChanged();
        /** {@link #devices()} is a new one. */
        default void devicesChanged() {}
        /** A text came into 信箱, was seen or was deleted. */
        default void inboxChanged() {}
    }
    /** Shows a page of the service. False when nothing can. */
    interface Browser { boolean open(String url); }

    /** What is known now. Never changes; a new one takes its place. */
    static final class State {
        final boolean loaded,busy,deleted,hasPassword,member,aiKnown,aiOffered;
        final String phase,error,name,membership,benefit,accountPage,privacyPage,allowanceNote,none,model;
        /** 服务器地址: whether it is the official service; where a sign-in goes; how the page names it; what the signed-out page says of it. */
        final boolean official; final String serverAddress,serverValue,signedOutNote;
        /** Null when there is no choice to show. */
        final Boolean improvement;
        final List<Allowance> allowance=new ArrayList<>();
        private final String source;
        State(JSONObject json) {
            source=json.toString(); loaded=json.optBoolean("loaded"); busy=json.optBoolean("busy"); deleted=json.optBoolean("deleted"); hasPassword=json.optBoolean("hasPassword");
            phase=json.optString("phase","signedOut"); JSONObject failure=json.optJSONObject("error"); error=failure==null?null:text(failure,"message");
            String called=text(json,"name"); name=called==null?"":called.trim(); membership=text(json,"membership"); member=membership!=null; benefit=text(json,"aiBenefit");
            accountPage=text(json,"accountPage"); privacyPage=text(json,"privacyPage"); improvement=json.isNull("improvement")?null:(Boolean)json.optBoolean("improvement");
            JSONObject server=json.optJSONObject("server"); official=server==null || server.optBoolean("isOfficial",true); serverAddress=server==null?"":server.optString("address"); serverValue=server==null?"":server.optString("value"); signedOutNote=text(json,"signedOutNote");
            JSONObject ai=json.optJSONObject("ai"); aiKnown=ai!=null; aiOffered=ai!=null && ai.optBoolean("isOffered");
            allowanceNote=ai==null?null:text(ai,"note"); none=ai==null?null:text(ai,"none"); String notice=ai==null?null:text(ai,"model"); model=notice==null?"":notice;
            JSONArray rows=ai==null?null:ai.optJSONArray("allowance");
            for(int i=0;rows!=null && i<rows.length();i++) if(rows.optJSONObject(i)!=null) allowance.add(new Allowance(rows.optJSONObject(i)));
        }
        boolean signedIn() { return phase.equals("signedIn"); }
        boolean signingIn() { return phase.equals("signingIn"); }
        @Override public boolean equals(Object other) { return other instanceof State && ((State)other).source.equals(source); }
        @Override public int hashCode() { return source.hashCode(); }
        private static String text(JSONObject json,String name) { return json.isNull(name)?null:json.optString(name); }
    }
    static final class Allowance {
        final String title,count,reset; final int limit,remaining;
        private Allowance(JSONObject json) { title=json.optString("title"); count=json.optString("count"); reset=State.text(json,"reset"); limit=json.optInt("limit"); remaining=json.optInt("remaining"); }
    }

    /** Asked again when the app comes back after this long; the account page asks more often by itself. */
    private static final long STALE_MILLIS=600_000;
    private static UserAccount shared;
    static synchronized UserAccount of(Context context) {
        if(shared==null) {
            Context app=context.getApplicationContext(); File folder=new File(app.getNoBackupFilesDir(),"service");
            shared=new UserAccount(app,folder,BuildConfig.SERVICE_ADDRESS,new UrlHttpClient(),new KeystoreSecrets(new File(folder,"secrets")));
        }
        return shared;
    }
    /** For tests: takes the place of the real one. Null brings that back. */
    static synchronized UserAccount replace(UserAccount other) { UserAccount before=shared; shared=other; return before; }

    private final Context context;
    private final File folder;
    private final String address;
    private final HttpClient http;
    private final ServiceCore.Secrets secrets;
    private final BuiltInAi builtIn;
    private final DeviceInbox inbox;
    private final SharedPreferences preferences;
    private final SyncedSettings synced;
    private final SharedPreferences.OnSharedPreferenceChangeListener chosen=this::chosen;
    private final Handler main=new Handler(Looper.getMainLooper());
    private final ExecutorService work=Executors.newCachedThreadPool(task -> { Thread thread=new Thread(task,"XSIME-account"); thread.setDaemon(true); return thread; });
    private final List<Listener> listeners=new ArrayList<>();
    /** Held while the state is read and replaced, never on the main thread. */
    private final Object reading=new Object();
    private volatile State state=new State(new JSONObject());
    private volatile DeviceState devices=new DeviceState(new JSONObject());
    /** Whether the app is in front. Then the connection to the other devices stays open. */
    private volatile boolean front;
    /** What the settings that sync were when the core last heard of them. */
    private volatile String told="";
    private final Object attending=new Object();
    /** Held while listening for the network begins or ends. The callback is there only while a text waits for a connection. */
    private final Object watching=new Object();
    private volatile ConnectivityManager.NetworkCallback network;
    /** On the main thread: texts that were refused after their field had been left, for the next field with a Buffer. */
    final java.util.ArrayDeque<KeyboardDevices.Unsent> unsent=new java.util.ArrayDeque<>();
    private volatile JSONObject words=new JSONObject();
    private volatile ServiceCore core;
    private volatile long askedAt;
    private volatile boolean closed;
    private volatile Browser browser=url -> false;

    UserAccount(Context context,File folder,String address,HttpClient http,ServiceCore.Secrets secrets) {
        if(!mainProcess()) throw new IllegalStateException("The account belongs to the main process");
        this.context=context; this.folder=folder; this.address=address; this.http=http; this.secrets=secrets; builtIn=new BuiltInAi(context);
        // Beside the core's own folder, and like it neither backed up nor carried over to another phone.
        inbox=new DeviceInbox(new File(folder.getParentFile(),folder.getName()+"-inbox"),() -> tell(Listener::inboxChanged));
        preferences=context.getSharedPreferences(KeyboardSettings.PREFERENCES_NAME,Context.MODE_PRIVATE); synced=new SyncedSettings(preferences); preferences.registerOnSharedPreferenceChangeListener(chosen);
    }
    /** RimeSchemesActivity has a process of its own, named after the package and a colon. */
    private static boolean mainProcess() {
        String name;
        if(Build.VERSION.SDK_INT>=28) name=android.app.Application.getProcessName();
        else try(java.io.FileInputStream input=new java.io.FileInputStream("/proc/self/cmdline")) { byte[] bytes=new byte[256]; int count=input.read(bytes),end=0; while(end<count && bytes[end]!=0) end++; name=new String(bytes,0,end,java.nio.charset.StandardCharsets.UTF_8); }
        catch(java.io.IOException unknown) { return true; }
        return name==null || name.indexOf(':')<0;
    }

    State state() { return state; }
    DeviceState devices() { return devices; }
    DeviceInbox inbox() { return inbox; }
    /** The sentences that never change. Read with the first state; empty until then, when no page needs them. */
    JSONObject words() { return words; }
    boolean chinese() { return SettingsActivity.chinese(context); }
    /** On the main thread, after something is a new one. */
    void observe(Listener listener) { synchronized(listeners) { listeners.add(listener); } }
    void forget(Listener listener) { synchronized(listeners) { listeners.remove(listener); } }

    // For the pages. Each returns at once; what came of it is in the state.

    /** The app is in front. */
    void arrive() { front=true; attend(); lookAtInbox(); }
    /**
     * A page wants to know who is signed in. Without a sign-in this only looks into the phone's own store. What could
     * not be found out is asked again at once, what is known only when it is old.
     */
    void come() {
        State now=state;
        if(askedAt==0 || now.error!=null || now.signedIn() && !now.aiKnown && now.official || SystemClock.elapsedRealtime()-askedAt>STALE_MILLIS) load();
    }
    void load() { askedAt=Math.max(1,SystemClock.elapsedRealtime()); run("load"); }
    /** The page 服务与账号 has come into view. */
    void show() { visit("showAccount"); }
    /** Both visits connect this phone, and may do so only after the user has left the app. */
    private void visit(String name) { work.execute(() -> { ServiceCore open=open(); if(open!=null) call(open,name,new JSONObject()); if(!front) attend(); }); }
    /** The app is out of sight: nothing has to be connected for it. */
    void rest() { front=false; attend(); }
    /** Connects this phone to the user's others while the app is in front, if it ever was one of them. */
    private void attend() {
        work.execute(() -> { synchronized(attending) {
            if(!front) { ServiceCore open=core; if(open!=null) call(open,"stop",new JSONObject()); watchNetwork(); return; }
            ServiceCore open=wasDevice()?open():null; if(open!=null) call(open,"start",new JSONObject());
        } });
    }
    private boolean wasDevice() { return new File(folder,"devices").exists(); }
    void clearError() { run("clearError"); }
    void signOut() { run("signOut"); }
    void deleteAccount(String password,Consumer<Boolean> done) { ask("deleteAccount",json("password",password),done); }
    void confirmDeleted(Consumer<Boolean> done) { ask("confirmDeletedOnSite",new JSONObject(),done); }
    void improve(boolean on,Consumer<Boolean> done) { ask("setImprovement",json("on",on),done); }
    void forgetConversations(Consumer<Boolean> done) { ask("forgetConversations",new JSONObject(),done); }
    /** The official service, or a server of the user's own; nothing typed is the official one. Signs out first where someone is signed in. */
    void useServer(String address,Consumer<Boolean> done) { ask("useServer",json("address",address),done); }

    /** The sign-in page opens over this activity; the answer comes through {@link SignInActivity}. */
    void signIn(Activity activity) {
        WeakReference<Activity> owner=new WeakReference<>(activity);
        signIn(url -> { Activity shown=owner.get(); return shown!=null && !shown.isDestroyed() && open(shown,url); });
    }
    void signIn(Browser browser) {
        // A second tap while one is under way opens no second page.
        if(state.signingIn()) return;
        this.browser=browser;
        run("signIn");
    }
    void cancelSignIn() { run("cancelSignIn"); }
    /** The address the browser came back with. Whoever did not begin a sign-in here gets no answer. */
    void answer(String address) { answer(address,() -> {}); }
    /** @param unheard on the main thread, when no sign-in waited: the app was ended while the browser was open. */
    void answer(String address,Runnable unheard) {
        work.execute(() -> {
            ServiceCore waiting=core; if(waiting!=null && call(waiting,"answer",json("address",address)).optBoolean("result")) return;
            // A browser may bring the same address twice, and a new process does not know yet who is signed in.
            if(!state.loaded) { ServiceCore open=open(); if(open!=null) call(open,"load",new JSONObject()); }
            if(!state.signedIn() && !state.signingIn()) main.post(unheard);
        });
    }

    /** A page of the service in the user's own browser, as a tab over the app where the browser can. */
    static boolean open(Activity activity,String url) {
        Bundle tab=new Bundle(); tab.putBinder("android.support.customtabs.extra.SESSION",null);
        try { activity.startActivity(new Intent(Intent.ACTION_VIEW,Uri.parse(url)).addCategory(Intent.CATEGORY_BROWSABLE).putExtras(tab)); return true; }
        catch(ActivityNotFoundException | SecurityException none) { return false; }
    }

    // This phone and the user's others.

    /** 我的设备, 信箱 or 设置同步 has come into view. */
    void showDevices() { visit("showDevices"); }
    void rename(String name) { run("rename",json("name",name)); }
    void remove(String device) { run("remove",json("device",device)); }
    /** What the camera read: a key that works once. It goes to the core and nowhere else. */
    void scan(String code,Runnable asked) { ask("scan",json("text",code),done -> asked.run()); }
    void closePairing() { run("closePairing"); }
    void sync(boolean on,Runnable done) { ask("setSync",json("on",on),ignored -> done.run()); }
    void resetSync() { run("resetSync"); }
    /** @param done with null, or with what went wrong. */
    void clearSync(Consumer<String> done) {
        work.execute(() -> { ServiceCore open=open(); JSONObject failure=open==null?new JSONObject():call(open,"clearSync",new JSONObject()).optJSONObject("error"); String message=failure==null?null:failure.optString("message"); main.post(() -> done.accept(message)); });
    }
    /** Reads which texts there are, without asking the service. */
    void lookAtInbox() { work.execute(this::readInbox); }
    /** That there is nothing is news too, the first time. */
    private void readInbox() { boolean first=!inbox.isRead(); inbox.reload(); if(first && inbox.items().isEmpty()) tell(Listener::inboxChanged); }
    void markSeen(List<DeviceInbox.Item> items) { List<DeviceInbox.Item> shown=new ArrayList<>(items); work.execute(() -> inbox.markSeen(shown)); }
    /** @param done false when something is still there. */
    void delete(List<DeviceInbox.Item> items,Consumer<Boolean> done) {
        List<DeviceInbox.Item> gone=new ArrayList<>(items);
        work.execute(() -> {
            boolean wasFull=inbox.isFull(),deleted=inbox.remove(gone); main.post(() -> done.accept(deleted));
            if(wasFull && !inbox.isFull()) { ServiceCore open=open(); if(open!=null) call(open,"inboxHasRoom",new JSONObject()); }
        });
    }
    private void chosen(SharedPreferences changed,String key) {
        if(!SyncedSettings.concerns(key)) return;
        work.execute(() -> {
            if(KeyboardSettings.KEY_TRANSLATION_DIRECTION.equals(key)) synced.directionChosen();
            ServiceCore open=core; if(open==null) return;
            try { if(synced.read().toString().equals(told)) return; } catch(JSONException damaged) { return; }
            call(open,"settingsChanged",new JSONObject());
        });
    }

    // For the keyboard.

    private static final String COULD_SEND="devices_could_send_v1",LAST_COMPUTER="devices_last_computer_v1";
    /** One round with the service: takes in what waits there and sends what could not be sent before. */
    void refreshDevices() { work.execute(() -> { readInbox(); ServiceCore open=open(); if(open!=null) call(open,"refresh",new JSONObject()); watchNetwork(); }); }
    /**
     * Listens for the network while a text waits for it, and only then. Without the app in front the core
     * does nothing by itself. Once this process is gone, the keyboard sends the text when it next appears.
     */
    private void watchNetwork() {
        synchronized(watching) {
            boolean waits=!closed && devices.waits(); if(waits==(network!=null)) return;
            ConnectivityManager networks=context.getSystemService(ConnectivityManager.class);
            try {
                if(waits) { ConnectivityManager.NetworkCallback next=new Returning(); networks.registerDefaultNetworkCallback(next); network=next; }
                else { ConnectivityManager.NetworkCallback last=network; network=null; networks.unregisterNetworkCallback(last); }
            } catch(RuntimeException refused) { /* The next opening of the keyboard sends it. */ }
        }
    }
    /** Called on a thread of the system's, never the main one. */
    private final class Returning extends ConnectivityManager.NetworkCallback {
        private Network checked; private boolean busy,again;
        @Override public void onAvailable(Network network) { sendWaiting(); }
        /** A network that asks for a sign-in first is there before anything gets through. */
        @Override public void onCapabilitiesChanged(Network network,NetworkCapabilities can) { if(can.hasCapability(NetworkCapabilities.NET_CAPABILITY_VALIDATED) && !network.equals(checked)) { checked=network; sendWaiting(); } }
        private synchronized void sendWaiting() {
            if(busy) { again=true; return; } busy=true;
            work.execute(() -> { do { ServiceCore open=core; if(open!=null && devices.waits()) call(open,"refresh",new JSONObject()); } while(more()); watchNetwork(); });
        }
        private synchronized boolean more() { boolean once=again && devices.waits(); again=false; busy=once; return once; }
    }
    /** Whether a text could be sent to a computer when that was last known: what the plane key does has to be clear before the devices have been read. */
    boolean couldSend() { return preferences.getBoolean(COULD_SEND,false); }
    /** The one a text went to last. Null before that, or once that computer has gone. */
    DeviceState.Device lastComputer() { String last=preferences.getString(LAST_COMPUTER,null); for(DeviceState.Device computer:devices.computers) if(computer.id.equals(last)) return computer; return null; }

    /** How a text fared. The user has to keep it only after REFUSED. */
    enum Outcome { SENT,WAITING,REFUSED }
    interface Sent { void done(Outcome outcome,String message); }
    /** Hands a text over for one of the user's computers. SENT: it is there or on its way. WAITING: it is kept, to be sent later. REFUSED: it went nowhere. */
    void send(String text,String title,String computer,Sent sent) {
        JSONObject letter=json("text",text); put(letter,"title",title); put(letter,"device",computer);
        work.execute(() -> {
            ServiceCore open=open(); JSONObject answer=open==null?json("error",json("message",state.error)):call(open,"send",letter),failure=answer.optJSONObject("error"); DeviceState.Transfer transfer=new DeviceState.Transfer(failure==null?answer.optJSONObject("result"):new JSONObject());
            Outcome outcome=transfer.isSent()?Outcome.SENT:transfer.isWaiting()?Outcome.WAITING:Outcome.REFUSED; if(outcome!=Outcome.REFUSED) preferences.edit().putString(LAST_COMPUTER,computer).apply();
            main.post(() -> sent.done(outcome,failure==null?transfer.text:failure.optString("message")));
            if(outcome==Outcome.WAITING) watchNetwork();
        });
    }

    interface Instruction { String read() throws Exception; }
    /**
     * Asks 犀术AI. The listener is called on another thread, and not at all once this is called off;
     * after a failure nothing of the answer may stay on the screen.
     */
    ServiceCore.Cancellation ask(String source,Instruction instruction,BufferPluginExecutor.Listener listener) {
        ServiceCore.Cancellation cancellation=new ServiceCore.Cancellation();
        work.execute(() -> {
            String rules;
            try { OpenAiChatCodec.validateSource(source); rules=instruction.read(); }
            catch(OpenAiChatCodec.Failure refused) { listener.onFailure(refused.getMessage()); return; }
            catch(Exception unreadable) { listener.onFailure("插件内容不可用"); return; }
            ServiceCore open=open();
            if(open==null) { listener.onFailure(state.error); return; }
            JSONObject question=json("source",source); put(question,"instruction",rules); put(question,"thinking","minimal"); put(question,"chinese",true);
            JSONObject answer=call(open,"ask",question,(text,thinking) -> { if(!text.isEmpty()) listener.onUpdate(text,false); },cancellation);
            JSONObject failure=answer.optJSONObject("error");
            if(failure==null) { listener.onUpdate(answer.optString("result"),true); return; }
            String kind=failure.optString("kind"),code=failure.optString("code");
            if(kind.equals("cancelled")) return;
            listener.onFailure(failure.optString("message"));
            // The sign-in may be over, or 犀术AI no longer there for this account: find out for the next time.
            if(kind.equals("service") && !code.startsWith("ai_")) load();
        });
        return cancellation;
    }

    // The library.

    /** Null when it cannot be opened at all, which the state then says. */
    private synchronized ServiceCore open() {
        if(core!=null || closed) return core;
        try {
            System.loadLibrary("xsime_service");
            core=new ServiceCore(folder.getPath(),Build.MODEL,address,http,secrets,this);
        } catch(RuntimeException | LinkageError broken) {
            take(json("error",json("message",chinese()?"账号暂时用不了，请稍后再试。":"The account cannot be opened right now. Try again later.")));
        }
        return core;
    }
    private void run(String name) { run(name,new JSONObject()); }
    private void run(String name,JSONObject arguments) { work.execute(() -> { ServiceCore open=open(); if(open!=null) call(open,name,arguments); }); }
    private void ask(String name,JSONObject arguments,Consumer<Boolean> done) {
        work.execute(() -> { ServiceCore open=open(); boolean success=open!=null && call(open,name,arguments).optBoolean("result"); main.post(() -> done.accept(success)); });
    }
    private JSONObject call(ServiceCore open,String name,JSONObject arguments) { return call(open,name,arguments,null,null); }
    private JSONObject call(ServiceCore open,String name,JSONObject arguments,ServiceCore.Progress progress,ServiceCore.Cancellation cancellation) {
        if(!arguments.has("chinese")) put(arguments,"chinese",chinese());
        try { JSONObject answer=new JSONObject(open.call(name,arguments.toString(),progress,cancellation)); if(!name.equals("state") && !name.equals("words")) changed(); return answer; }
        // Closed meanwhile, which only a test does.
        catch(JSONException | IllegalStateException over) { return json("error",json("kind","cancelled")); }
    }
    private static JSONObject json(String name,Object value) { JSONObject json=new JSONObject(); put(json,name,value); return json; }
    private static void put(JSONObject json,String name,Object value) { try { json.put(name,value); } catch(JSONException impossible) { throw new IllegalArgumentException(impossible); } }
    /** For a test: ends everything that is under way. */
    void close() {
        preferences.unregisterOnSharedPreferenceChangeListener(chosen); ServiceCore open; synchronized(this) { synchronized(reading) { closed=true; } open=core; core=null; } if(open!=null) { call(open,"cancelSignIn",new JSONObject()); open.close(); }
        watchNetwork();
    }

    @Override public boolean openPage(String url) { return browser.open(url); }
    /** On a thread of the library's, or of ours after a call: the last one to read has the newest. */
    @Override public void changed() {
        ServiceCore open=core; if(open==null) return;
        synchronized(reading) {
            JSONObject all=call(open,"state",new JSONObject()).optJSONObject("result");
            JSONObject sentences=call(open,"words",new JSONObject()).optJSONObject("result"); if(sentences!=null) words=sentences;
            JSONObject account=all==null?null:all.optJSONObject("account"); if(account==null) return;
            boolean wasLoaded=state.loaded,wasSignedIn=state.signedIn(); take(account);
            JSONObject link=all.optJSONObject("devices"); if(link!=null) take(new DeviceState(link));
            // A sign-in makes this phone one of the devices, and that is when there is something to connect.
            if(front && wasLoaded && !wasSignedIn && state.signedIn()) attend();
        }
    }
    private void take(DeviceState next) {
        synchronized(reading) {
            if(closed || next.equals(devices)) return;
            devices=next; boolean can=next.signedIn && next.canSend && !next.computers.isEmpty();
            if(next.loaded && can!=couldSend()) preferences.edit().putBoolean(COULD_SEND,can).apply();
        }
        if(network!=null && !next.waits()) work.execute(this::watchNetwork);
        tell(Listener::devicesChanged);
    }
    private void take(JSONObject json) {
        State next=new State(json);
        synchronized(reading) {
            if(closed || next.equals(state)) return;
            builtIn.follow(next); state=next;
        }
        tell(Listener::accountChanged);
    }
    private void tell(Consumer<Listener> news) { main.post(() -> { List<Listener> all; synchronized(listeners) { all=new ArrayList<>(listeners); } for(Listener listener:all) news.accept(listener); }); }
    @Override public int receive(String text) { return inbox.receive(text); }
    @Override public String settings() throws JSONException { return told=synced.read().toString(); }
    @Override public void apply(String settings) throws JSONException { synced.apply(new JSONObject(settings)); told=synced.read().toString(); }
}
