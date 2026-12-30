package org.scholay.rimes.android;

import android.app.Activity;
import android.content.ActivityNotFoundException;
import android.content.Context;
import android.content.Intent;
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
 * The account at xsime.com, for the app's pages and for 犀术AI in the keyboard: the one
 * {@link ServiceCore} of this process. The app and the keyboard are the same process; no other one
 * may have it. Everything that can wait runs on threads of its own, and nothing is loaded before a
 * page or a question needs it, so typing never depends on any of this. Main-thread callers only
 * read {@link #state}. Nothing here is logged.
 */
final class UserAccount implements ServiceCore.Host {
    interface Listener { void accountChanged(); }
    /** Shows a page of the service. False when nothing can. */
    interface Browser { boolean open(String url); }

    /** What is known now. Never changes; a new one takes its place. */
    static final class State {
        final boolean loaded,busy,deleted,hasPassword,member,aiKnown,aiOffered;
        final String phase,error,name,membership,benefit,accountPage,privacyPage,allowanceNote,none,model;
        /** Null when there is no choice to show. */
        final Boolean improvement;
        final List<Allowance> allowance=new ArrayList<>();
        private final String source;
        State(JSONObject json) {
            source=json.toString(); loaded=json.optBoolean("loaded"); busy=json.optBoolean("busy"); deleted=json.optBoolean("deleted"); hasPassword=json.optBoolean("hasPassword");
            phase=json.optString("phase","signedOut"); JSONObject failure=json.optJSONObject("error"); error=failure==null?null:text(failure,"message");
            String called=text(json,"name"); name=called==null?"":called.trim(); membership=text(json,"membership"); member=membership!=null; benefit=text(json,"aiBenefit");
            accountPage=text(json,"accountPage"); privacyPage=text(json,"privacyPage"); improvement=json.isNull("improvement")?null:(Boolean)json.optBoolean("improvement");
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
    private final Handler main=new Handler(Looper.getMainLooper());
    private final ExecutorService work=Executors.newCachedThreadPool(task -> { Thread thread=new Thread(task,"XSIME-account"); thread.setDaemon(true); return thread; });
    private final List<Listener> listeners=new ArrayList<>();
    /** Held while the state is read and replaced, never on the main thread. */
    private final Object reading=new Object();
    private volatile State state=new State(new JSONObject());
    private volatile JSONObject words=new JSONObject();
    private volatile ServiceCore core;
    private volatile long askedAt;
    private volatile boolean closed;
    private volatile Browser browser=url -> false;

    UserAccount(Context context,File folder,String address,HttpClient http,ServiceCore.Secrets secrets) {
        if(!mainProcess()) throw new IllegalStateException("The account belongs to the main process");
        this.context=context; this.folder=folder; this.address=address; this.http=http; this.secrets=secrets; builtIn=new BuiltInAi(context);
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
    /** The sentences that never change. Read with the first state; empty until then, when no page needs them. */
    JSONObject words() { return words; }
    boolean chinese() { return SettingsActivity.chinese(context); }
    /** On the main thread, after {@link #state} is a new one. */
    void observe(Listener listener) { synchronized(listeners) { listeners.add(listener); } }
    void forget(Listener listener) { synchronized(listeners) { listeners.remove(listener); } }

    // For the pages. Each returns at once; what came of it is in the state.

    /**
     * The app is in front. Without a sign-in this only looks into the phone's own store. What could
     * not be found out is asked again at once, what is known only when it is old.
     */
    void come() { State now=state; if(askedAt==0 || now.error!=null || now.signedIn() && !now.aiKnown || SystemClock.elapsedRealtime()-askedAt>STALE_MILLIS) load(); }
    void load() { askedAt=Math.max(1,SystemClock.elapsedRealtime()); run("load"); }
    /** The page 服务与账号 has come into view. */
    void show() { run("showAccount"); }
    /** The app is out of sight: nothing has to be connected for it. */
    void rest() { ServiceCore open=core; if(open!=null) work.execute(() -> call(open,"stop",new JSONObject())); }
    void clearError() { run("clearError"); }
    void signOut() { run("signOut"); }
    void deleteAccount(String password,Consumer<Boolean> done) { ask("deleteAccount",json("password",password),done); }
    void confirmDeleted(Consumer<Boolean> done) { ask("confirmDeletedOnSite",new JSONObject(),done); }
    void improve(boolean on,Consumer<Boolean> done) { ask("setImprovement",json("on",on),done); }
    void forgetConversations(Consumer<Boolean> done) { ask("forgetConversations",new JSONObject(),done); }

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

    // For the keyboard.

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
    private void run(String name) { work.execute(() -> { ServiceCore open=open(); if(open!=null) call(open,name,new JSONObject()); }); }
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
    void close() { ServiceCore open; synchronized(this) { synchronized(reading) { closed=true; } open=core; core=null; } if(open!=null) { call(open,"cancelSignIn",new JSONObject()); open.close(); } }

    @Override public boolean openPage(String url) { return browser.open(url); }
    /** On a thread of the library's, or of ours after a call: the last one to read has the newest. */
    @Override public void changed() {
        ServiceCore open=core; if(open==null) return;
        synchronized(reading) {
            JSONObject all=call(open,"state",new JSONObject()).optJSONObject("result");
            JSONObject sentences=call(open,"words",new JSONObject()).optJSONObject("result"); if(sentences!=null) words=sentences;
            JSONObject account=all==null?null:all.optJSONObject("account"); if(account==null) return;
            take(account);
        }
    }
    private void take(JSONObject json) {
        State next=new State(json);
        synchronized(reading) {
            if(closed || next.equals(state)) return;
            builtIn.follow(next); state=next;
        }
        main.post(() -> { List<Listener> all; synchronized(listeners) { all=new ArrayList<>(listeners); } for(Listener listener:all) listener.accountChanged(); });
    }
    /** Texts from other devices wait at the service until 信箱 can take them here. */
    @Override public int receive(String text) { return LATER; }
    /** Nothing syncs on Android yet: a setting that is not named is never applied. */
    @Override public String settings() { return "{}"; }
    @Override public void apply(String settings) { throw new UnsupportedOperationException(); }
}
