package org.scholay.rimes.android;

import android.app.Instrumentation;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.graphics.Bitmap;
import android.net.Uri;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.TextView;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;
import org.scholay.xsime.service.KeystoreSecrets;
import org.scholay.xsime.service.ServiceCore;
import org.scholay.xsime.service.UrlHttpClient;

/** Signing in, the account's pages and 犀术AI with the packaged library, against {@link PracticeSite}. */
class UserAccountContract {
    final Instrumentation instrumentation;
    final Context context;
    final SharedPreferences preferences;
    /** Where pictures of the pages go, when asked for. */
    final File pictures;
    final List<File> folders=new ArrayList<>();
    int checks;
    SetupActivity activity;

    UserAccountContract(Instrumentation instrumentation,String pictures) {
        this.instrumentation=instrumentation; context=instrumentation.getTargetContext(); preferences=context.getSharedPreferences(KeyboardSettings.PREFERENCES_NAME,Context.MODE_PRIVATE);
        this.pictures=pictures==null?null:new File(context.getExternalFilesDir(null),pictures);
    }
    static int run(Instrumentation instrumentation,String pictures) throws Exception {
        UserAccountContract contract=new UserAccountContract(instrumentation,pictures);
        String note=contract.preferences.getString(BuiltInAi.KEY,null),own=contract.preferences.getString(OpenAiSettings.KEY,null); UserAccount before=UserAccount.replace(null);
        try {
            contract.reset();
            contract.signedOut(); contract.cancelled(); contract.wrongAddress(); contract.offline(); contract.signedInAndOut(); contract.ownServer(); contract.notMember();
            contract.usedUp(); contract.sessionEnded(); contract.brokenStore(); contract.ownServiceStays(); contract.improvement(); contract.deletion(); contract.returnFromBrowser(); contract.askedAgain(); contract.secondTap(); contract.secondLink();
            contract.keyboard();
            contract.pages(); contract.deletedOnSite();
            return contract.checks;
        } finally {
            UserAccount.replace(before); if(contract.activity!=null) instrumentation.runOnMainSync(contract.activity::finish);
            SharedPreferences.Editor edit=contract.preferences.edit(); if(note==null) edit.remove(BuiltInAi.KEY); else edit.putString(BuiltInAi.KEY,note); if(own==null) edit.remove(OpenAiSettings.KEY); else edit.putString(OpenAiSettings.KEY,own); edit.commit();
            for(File folder:contract.folders) delete(folder);
        }
    }
    static void delete(File file) { File[] inside=file.listFiles(); if(inside!=null) for(File one:inside) delete(one); file.delete(); }
    void check(boolean value,String label) { checks++; if(!value) throw new AssertionError("Account: "+label); }
    interface Condition { boolean met(); }
    void until(String label,Condition condition) {
        long end=SystemClock.elapsedRealtime()+20000; while(!condition.met()) { if(SystemClock.elapsedRealtime()>end) { checks++; throw new AssertionError("Account: never came: "+label); } SystemClock.sleep(20); } checks++;
    }
    void reset() { preferences.edit().remove(BuiltInAi.KEY).remove(OpenAiSettings.KEY).commit(); }
    File folder() { File folder=new File(context.getNoBackupFilesDir(),"practice-"+java.util.UUID.randomUUID()); folders.add(folder); return folder; }
    /** A server of the user's own has an https:// address, and the app sends no plain HTTP. What is asked of this one goes to a stand-in on this phone instead. */
    static final String OWN="https://home.example.test";
    volatile String ownStandIn;
    org.scholay.xsime.service.HttpClient http() {
        UrlHttpClient system=new UrlHttpClient();
        return (method,url,headers,body,idle,total) -> { String there=ownStandIn; return system.exchange(method,there!=null && url.startsWith(OWN+"/")?there+url.substring(OWN.length()):url,headers,body,idle,total); };
    }
    UserAccount account(String address,File folder) { return new UserAccount(context,folder,address,http(),new KeystoreSecrets(new File(folder,"secrets"))); }
    BuiltInAi.Note note() { return new BuiltInAi(preferences).note(); }
    private OpenAiSettings.Snapshot service() { return new OpenAiSettings(preferences).snapshot(); }

    /** What the site's page answers with, once the user has signed in there. */
    static String answer(String page) { Uri uri=Uri.parse(page); return uri.getQueryParameter("redirect_uri")+"?state="+Uri.encode(uri.getQueryParameter("state"))+"&code=practice-code"; }
    void signIn(UserAccount account) {
        account.signIn(page -> { account.answer(answer(page)); return true; });
        until("signed in",() -> account.state().signedIn() && account.state().aiKnown && !account.state().busy);
    }

    private void signedOut() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=account(site.address,folder()); check(!account.state().loaded,"nothing is claimed before the store was read");
            account.load(); until("loaded",() -> account.state().loaded);
            check(!account.state().signedIn() && account.state().error==null,"signed out without a complaint"); check(site.requests.isEmpty(),"somebody signed out sends nothing");
            check(!note().signedIn && !service().enabled,"no 犀术AI without an account"); account.close();
        }
    }
    private void cancelled() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=account(site.address,folder()); account.load(); until("loaded",() -> account.state().loaded); AtomicInteger opened=new AtomicInteger(); UserAccount.Browser browser=page -> { opened.incrementAndGet(); return true; };
            account.signIn(browser); until("waiting",() -> account.state().signingIn() && opened.get()==1); account.signIn(browser); SystemClock.sleep(200); check(opened.get()==1,"a second tap opens no second page");
            account.cancelSignIn(); until("called off",() -> !account.state().signingIn() && !account.state().busy); check(!account.state().signedIn() && account.state().error==null && site.requests.isEmpty(),"cancelling leaves no trace");
            // The user said no on the page itself.
            // Only once the page is open: before that nobody is signing in either.
            AtomicReference<String> refused=new AtomicReference<>(); account.signIn(page -> { refused.set(page); return true; }); until("the page is open",() -> refused.get()!=null && account.state().signingIn());
            account.answer("xsime://sign-in?state="+Uri.encode(Uri.parse(refused.get()).getQueryParameter("state"))+"&error=access_denied");
            until("refused on the page",() -> !account.state().signingIn() && !account.state().busy); check(!account.state().signedIn() && !note().signedIn,"nobody is signed in after a no");
            account.signIn(page -> false); until("no browser",() -> account.state().error!=null); check(!account.state().signedIn(),"without a browser nobody is signed in"); signIn(account); check(account.state().error==null,"the next try works"); account.close(); reset();
        }
    }
    private void wrongAddress() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=account(site.address,folder()); account.load(); until("loaded",() -> account.state().loaded);
            account.answer("xsime://sign-in?state=unasked&code=unasked"); SystemClock.sleep(200); check(!account.state().signedIn() && account.state().error==null && site.requests.isEmpty(),"an answer nobody waits for does nothing");
            // Every page and program can open such an address. The sign-in goes on, and nothing is said.
            AtomicReference<String> page=new AtomicReference<>(); AtomicInteger unheard=new AtomicInteger(); account.signIn(url -> { page.set(url); return true; }); until("waiting",() -> page.get()!=null && account.state().signingIn()); SystemClock.sleep(200);
            for(String wrong:new String[]{"xsime://sign-in?state=wrong&code=stolen","xsime://sign-in","xsime://sign-in?code=stolen","xsime://other?state=wrong&code=stolen","xsime://sign-in?state=wrong&error=access_denied"}) {
                account.answer(wrong,unheard::incrementAndGet); SystemClock.sleep(200); check(account.state().signingIn() && account.state().error==null && unheard.get()==0,"still waiting after "+wrong); check(site.asked("POST /api/account/token")==0,"a foreign code is never redeemed");
            }
            account.answer(answer(page.get())); until("its own answer counts",() -> account.state().signedIn() && account.state().aiKnown); reset();
            account.close();
        }
    }
    private void offline() throws Exception {
        PracticeSite site=new PracticeSite(); File folder=folder(); UserAccount account=account(site.address,folder); site.close();
        account.signIn(page -> { account.answer(answer(page)); return true; }); until("offline is said",() -> account.state().error!=null && !account.state().busy); check(!account.state().signedIn(),"offline nobody signs in"); account.close();
        // Signed in before: the account stays, and so does what is known of 犀术AI.
        site=new PracticeSite(); UserAccount online=account(site.address,folder); signIn(online); online.close(); site.close(); check(note().offered,"犀术AI is known");
        UserAccount later=account(site.address,folder); later.load(); until("read offline",() -> later.state().signedIn() && !later.state().busy); check(note().offered && service().builtIn,"offline 犀术AI stays chosen");
        Answer answer=ask(later); check(answer.failure!=null && !answer.failure.isEmpty(),"offline a question fails with words"); check(later.state().signedIn(),"and nobody is signed out for it"); later.close(); reset();
    }
    private void signedInAndOut() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            File folder=folder(); UserAccount account=account(site.address,folder); signIn(account); UserAccount.State state=account.state();
            check(state.member && state.membership!=null && state.name.equals(PracticeSite.EMAIL) && state.aiOffered && state.allowance.size()==3 && state.model.contains("Practice-0001"),"a member's page has everything");
            check(note().signedIn && note().offered && note().chosen==null && service().builtIn && service().enabled,"犀术AI works right after signing in");
            check(service().remote("ask") && service().remote("polish") && !service().remote("translate"),"translation never goes to 犀术AI"); check(!service().hasKey(),"no key is involved");
            String stored=preferences.getString(BuiltInAi.KEY,""); check(!stored.contains(PracticeSite.EMAIL) && !stored.contains("practice-"),"the keyboard's note holds nobody's name or token");
            Answer answer=ask(account); check("第一句，第二句。".equals(answer.text) && answer.updates>=2 && answer.failure==null,"the answer arrives bit by bit"); check(site.questions.size()==1 && site.questions.get(0).toString().contains("一句指令"),"with the plug-in's own instruction");
            site.cut=true; Answer half=ask(account); check(half.failure!=null && !half.failure.isEmpty(),"half an answer is a failure"); site.cut=false;
            // Another start of the app.
            account.close(); UserAccount again=account(site.address,folder); again.load(); until("still signed in",() -> again.state().signedIn() && again.state().aiKnown);
            again.signOut(); until("signed out",() -> again.state().loaded && !again.state().signedIn() && !again.state().busy); check(!note().signedIn && !note().offered && !service().enabled,"signing out takes 犀术AI away"); until("the service was told",() -> site.asked("POST /api/account/token/revoke")==1); again.close(); reset();
        }
    }
    /** 服务器地址: a server of the user's own. Nobody is called a member there, and there is no 犀术AI. */
    private void ownServer() throws Exception {
        try(PracticeSite official=new PracticeSite(); PracticeSite own=new PracticeSite()) {
            ownStandIn=own.address; File folder=folder(); UserAccount account=account(official.address,folder); signIn(account); check(account.state().official && account.state().member,"the official service is the start");
            // An address that cannot be used changes nothing, and says why.
            AtomicReference<Boolean> done=new AtomicReference<>(); account.useServer("http://example.org",done::set); until("refused",() -> done.get()!=null && !account.state().busy);
            String invalid=account.state().error; check(!done.get() && account.state().signedIn() && account.state().official && invalid!=null && invalid.contains("https://"),"an address that cannot be used changes nothing"); check(!new File(folder,"server-address").exists(),"and nothing is kept");
            account.clearError(); until("forgotten",() -> account.state().error==null);
            // The app sends no plain HTTP, so a server on the user's own network is turned down too, with a sentence of its own, and the stand-in is not even tried.
            for(String plain:new String[]{"http://192.168.1.20:8080",own.address,"http://localhost:8080"}) {
                done.set(null); account.useServer(plain,done::set); until("turned down: "+plain,() -> done.get()!=null && !account.state().busy); String needs=account.state().error;
                check(!done.get() && account.state().signedIn() && account.state().official && account.state().member && needs!=null && needs.contains("https://") && !needs.equals(invalid),"plain HTTP is turned down in words of its own: "+plain); check(!new File(folder,"server-address").exists() && own.requests.isEmpty() && official.asked("POST /api/account/token/revoke")==0,"and nothing changed: "+plain);
                account.clearError(); until("forgotten",() -> account.state().error==null);
            }
            // Changing it signs out where the account was.
            done.set(null); account.useServer(" "+OWN+"/ ",done::set); until("changed",() -> done.get()!=null && !account.state().signedIn() && !account.state().busy);
            check(done.get() && !account.state().official && account.state().serverAddress.equals(OWN) && account.state().error==null,"the server is the user's own"); check(account.state().signedOutNote.contains(OWN.substring(8)),"the page says where a sign-in goes");
            until("the service that was left was told",() -> official.asked("POST /api/account/token/revoke")==1); check(!note().signedIn && !service().enabled,"犀术AI went with the sign-in"); int heard=official.requests.size();
            // Another start of the app goes there too.
            account.close(); UserAccount again=account(official.address,folder); again.load(); until("kept",() -> again.state().loaded && !again.state().official && again.state().serverAddress.equals(OWN));
            AtomicReference<String> page=new AtomicReference<>(); again.signIn(url -> { page.set(url); again.answer(answer(url)); return true; }); until("signed in there",() -> again.state().signedIn() && !again.state().busy);
            check(page.get().startsWith(OWN+"/account/authorize/?"),"the sign-in page is the server's"); again.load(); until("asked again",() -> !again.state().busy && own.asked("GET /api/account/me")>=1); SystemClock.sleep(300);
            UserAccount.State state=again.state(); check(state.signedIn() && !state.member && state.membership==null && state.benefit==null,"nobody is called a member there"); check(!state.aiKnown && !state.aiOffered && state.none==null && state.improvement==null && state.allowance.isEmpty(),"and there is no 犀术AI");
            check(note().signedIn && !note().offered && !service().enabled,"the keyboard is offered none"); for(String request:own.requests) check(!request.contains("/api/ai/"),"the server is not asked for 犀术AI: "+request); check(official.requests.size()==heard,"the official service hears nothing of it");
            // Nothing typed is the official service again.
            done.set(null); again.useServer(" ",done::set); until("back",() -> done.get()!=null && again.state().official && !again.state().signedIn() && !again.state().busy); until("the server was told",() -> own.asked("POST /api/account/token/revoke")==1);
            check(done.get() && !new File(folder,"server-address").exists(),"nothing is kept for the official service"); again.close(); reset();
        } finally { ownStandIn=null;
        }
    }
    private void notMember() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            site.member=false; UserAccount account=account(site.address,folder()); signIn(account); UserAccount.State state=account.state();
            check(!state.member && state.membership==null && !state.aiOffered && state.none!=null,"an ordinary account has no 犀术AI, in words"); for(String word:new String[]{"购买","开通","付费","订阅","价格"}) check(!state.none.contains(word),"nothing sounds like a purchase");
            check(note().signedIn && !note().offered && !service().enabled,"the keyboard does not offer it");
            site.member=true; account.load(); until("became a member",() -> account.state().aiOffered); check(service().builtIn,"and it is there once the membership is"); account.close(); reset();
        }
    }
    private void usedUp() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=account(site.address,folder()); signIn(account); site.left=0; site.refusal="ai_five_hour_limit";
            Answer answer=ask(account); check(answer.failure!=null && answer.failure.matches("(?s).*[\\u4e00-\\u9fff].*") && !answer.failure.contains("ai_five"),"a used-up allowance is said in words"); check(account.state().signedIn() && service().builtIn,"and changes nothing else"); account.close(); reset();
        }
    }
    private void sessionEnded() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=account(site.address,folder()); signIn(account); site.ended=true;
            Answer answer=ask(account); check(answer.failure!=null && !answer.failure.isEmpty(),"a question in an ended session fails with words");
            until("the session's end is known",() -> account.state().loaded && !account.state().signedIn() && !note().signedIn); check(!service().enabled,"the keyboard stops offering 犀术AI");
            // Between the sign-in and the first answer about 犀术AI nobody claims that there is none.
            AtomicInteger denied=new AtomicInteger(); UserAccount.Listener watch=() -> { UserAccount.State now=account.state(); if(now.signedIn() && now.aiKnown && !now.aiOffered) denied.incrementAndGet(); }; account.observe(watch);
            site.ended=false; signIn(account); instrumentation.waitForIdleSync(); account.forget(watch); check(denied.get()==0,"no false word in between"); check(service().builtIn,"signing in again brings it back"); account.close(); reset();
        }
    }
    private void brokenStore() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            ServiceCore.Secrets broken=new ServiceCore.Secrets() {
                public byte[] read(String key) throws Exception { throw new java.security.KeyStoreException("practice"); }
                public void write(String key,byte[] value) throws Exception { throw new java.security.KeyStoreException("practice"); }
                public void delete(String key) throws Exception { throw new java.security.KeyStoreException("practice"); }
            };
            UserAccount account=new UserAccount(context,folder(),site.address,new UrlHttpClient(),broken); account.load(); until("the store's trouble is said",() -> account.state().error!=null);
            check(!account.state().signedIn() && !service().enabled,"nobody is signed in with a broken store"); Answer answer=ask(account); check(answer.failure!=null && !answer.failure.isEmpty(),"a question fails with words"); account.close(); reset();
        }
    }
    private void ownServiceStays() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            OpenAiSettings own=new OpenAiSettings(preferences); own.save("https://own.example.test/v1","own-model","synthetic-own-key",true,true); String stored=preferences.getString(OpenAiSettings.KEY,null);
            UserAccount account=account(site.address,folder()); signIn(account); check(note().offered && !service().builtIn && service().model.equals("own-model"),"a service set up before stays the one in use"); check(stored.equals(preferences.getString(OpenAiSettings.KEY,null)),"and is not touched");
            BuiltInAi choice=new BuiltInAi(preferences); choice.choose(true); check(service().builtIn && own.own().model.equals("own-model") && own.credential(own.own()).equals("synthetic-own-key"),"the user may choose 犀术AI and keep their own"); check(panel("ask").contains("xsime.com") && panel("translate").contains("own.example.test") && !panel("translate").contains("犀术AI"),"the keyboard says who gets the text"); choice.choose(false); check(!service().builtIn,"and go back");
            choice.choose(true); own.save("https://own.example.test/v1","own-model","",false,false); own.save("https://own.example.test/v1","own-model","",true,false); check(!service().builtIn,"turning one's own on uses it");
            choice.choose(true); account.signOut(); until("signed out",() -> !account.state().signedIn() && !note().signedIn); check(service().model.equals("own-model"),"after signing out one's own is used"); own.clear(); check(!service().enabled,"nothing left"); account.close(); reset();
        }
    }
    /** What the keyboard's page about a plug-in says. */
    private String panel(String plugin) {
        StringBuilder all=new StringBuilder(); instrumentation.runOnMainSync(() -> { BufferPluginPanel panel=new BufferPluginPanel(context,(BufferPluginPanel.Listener)java.lang.reflect.Proxy.newProxyInstance(BufferPluginPanel.class.getClassLoader(),new Class<?>[]{BufferPluginPanel.Listener.class},(self,method,arguments) -> null)); panel.render(KeyboardTheme.named(KeyboardSettings.DEFAULT_THEME),plugin,"auto"); collect(panel,all); }); return all.toString();
    }
    private boolean done(java.util.function.Consumer<java.util.function.Consumer<Boolean>> call) throws Exception {
        CountDownLatch answered=new CountDownLatch(1); AtomicReference<Boolean> value=new AtomicReference<>(); call.accept(success -> { value.set(success); answered.countDown(); }); check(answered.await(20,TimeUnit.SECONDS),"answered"); return value.get();
    }
    private void improvement() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=account(site.address,folder()); signIn(account); check(Boolean.TRUE.equals(account.state().improvement),"the service's choice is shown");
            check(done(answer -> account.improve(false,answer)) && !site.improve && Boolean.FALSE.equals(account.state().improvement),"turned off at the service");
            site.failing=true; check(!done(answer -> account.improve(true,answer)) && Boolean.FALSE.equals(account.state().improvement) && account.state().error!=null,"a failure leaves it as it was"); site.failing=false;
            check(done(account::forgetConversations),"conversations are deleted"); account.close(); reset();
        }
    }
    private void deletion() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=account(site.address,folder()); signIn(account); check(account.state().hasPassword,"has a password");
            check(!done(answer -> account.deleteAccount("wrong",answer)) && account.state().signedIn() && account.state().error!=null,"a wrong password deletes nothing");
            check(done(answer -> account.deleteAccount(PracticeSite.PASSWORD,answer)),"deleted"); until("shown",() -> account.state().deleted && !account.state().signedIn() && !note().signedIn); account.close(); reset();
        }
    }
    /** The link opens the app's own activity, which passes it on and leaves. */
    private void returnFromBrowser() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=account(site.address,folder()); UserAccount.replace(account);
            account.signIn(page -> { context.startActivity(new Intent(Intent.ACTION_VIEW,Uri.parse(answer(page))).addCategory(Intent.CATEGORY_BROWSABLE).setPackage(context.getPackageName()).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)); return true; });
            until("signed in through the link",() -> account.state().signedIn() && account.state().aiKnown); account.close(); UserAccount.replace(null); reset();
        }
    }

    /** What could not be found out is asked again as soon as the app is back, and only then. */
    private void askedAgain() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=account(site.address,folder()); account.load(); until("signed out is known",() -> account.state().loaded); site.noAllowance=true;
            account.signIn(page -> { account.answer(answer(page)); return true; }); until("signed in without an answer about 犀术AI",() -> account.state().signedIn() && !account.state().busy && account.state().error!=null);
            site.noAllowance=false; account.come(); until("asked again after signing in",() -> account.state().aiKnown && account.state().aiOffered && note().offered && account.state().error==null);
            account.load(); until("asked",() -> account.state().error==null && !account.state().busy); site.failing=true; account.load(); until("a later look fails",() -> account.state().error!=null); check(note().offered,"what was known stays"); site.failing=false;
            account.come(); until("asked again after a failure",() -> account.state().error==null); SystemClock.sleep(300); int asked=site.requests.size(); account.come(); SystemClock.sleep(300); check(site.requests.size()==asked,"what is known is not asked at every turn"); account.close(); reset();
        }
    }
    /** Two taps faster than the page can change: one sign-in, and no false word in between. */
    private void secondTap() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=account(site.address,folder()); account.load(); until("signed out is known",() -> account.state().loaded); AtomicInteger opened=new AtomicInteger(); CountDownLatch hold=site.holdAllowance=new CountDownLatch(1);
            UserAccount.Browser browser=page -> { opened.incrementAndGet(); SystemClock.sleep(200); account.answer(answer(page)); return true; }; account.signIn(browser); account.signIn(browser);
            until("signed in",() -> account.state().signedIn()); SystemClock.sleep(200); check(!account.state().aiKnown && account.state().none==null,"nothing is said of 犀术AI before the service has answered"); hold.countDown(); until("known",() -> account.state().aiOffered && note().offered); check(opened.get()==1 && site.asked("POST /api/account/token")==1,"one page and one sign-in"); account.close(); reset();
        }
    }
    /** The word that a sign-in did not finish appears only when that is so. */
    private void secondLink() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            File folder=folder(); UserAccount account=account(site.address,folder); AtomicInteger unheard=new AtomicInteger(); CountDownLatch hold=new CountDownLatch(1);
            account.signIn(page -> { site.hold=hold; String link=answer(page); account.answer(link,unheard::incrementAndGet); SystemClock.sleep(200); account.answer(link,unheard::incrementAndGet); return true; });
            SystemClock.sleep(800); check(unheard.get()==0,"the same link twice while the sign-in goes on"); site.hold=null; hold.countDown(); until("signed in",() -> account.state().signedIn() && account.state().aiKnown); account.close();
            UserAccount fresh=account(site.address,folder); fresh.answer("xsime://sign-in?state=late&code=late",unheard::incrementAndGet); SystemClock.sleep(800); check(unheard.get()==0,"a new process finds out first who is signed in"); fresh.close();
            UserAccount nobody=account(site.address,folder()); nobody.answer("xsime://sign-in?state=late&code=late",unheard::incrementAndGet); until("nobody is signed in: said",() -> unheard.get()==1); check(!nobody.state().signedIn(),"and nobody is"); nobody.close(); reset();
        }
    }
    private static final class Answer { String text; String failure; int updates; }
    private Answer ask(UserAccount account) throws Exception {
        Answer answer=new Answer(); CountDownLatch over=new CountDownLatch(1);
        account.ask("一句话",() -> "一句指令",new BufferPluginExecutor.Listener() {
            public void onUpdate(String text,boolean complete) { answer.updates++; answer.text=text; if(complete) over.countDown(); }
            public void onFailure(String message) { answer.failure=message; over.countDown(); }
        });
        check(over.await(30,TimeUnit.SECONDS),"a question ends"); return answer;
    }
    private void keyboard() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=account(site.address,folder()); signIn(account); UserAccount.replace(account);
            checks+=ServiceDeliveryContract.builtInAi(instrumentation,site,preferences.getString(BuiltInAi.KEY,null)); account.close(); UserAccount.replace(null); reset();
        }
    }

    // The pages

    View find(String tag) { AtomicReference<View> view=new AtomicReference<>(); instrumentation.runOnMainSync(() -> { View found=activity.getWindow().getDecorView().findViewWithTag(tag); if(found!=null && found.isShown()) view.set(found); }); return view.get(); }
    void tap(String tag) { until(tag,() -> find(tag)!=null); View view=find(tag); instrumentation.runOnMainSync(() -> { check(view.isEnabled(),"can be tapped: "+tag); view.performClick(); }); instrumentation.waitForIdleSync(); }
    String text() { StringBuilder all=new StringBuilder(); instrumentation.runOnMainSync(() -> collect(activity.getWindow().getDecorView(),all)); return all.toString(); }
    static void collect(View view,StringBuilder all) {
        if(view.getVisibility()!=View.VISIBLE) return; if(view instanceof TextView) all.append(((TextView)view).getText()).append('\n');
        if(view instanceof ViewGroup) for(int i=0;i<((ViewGroup)view).getChildCount();i++) collect(((ViewGroup)view).getChildAt(i),all);
    }
    void picture(String name) throws Exception {
        if(pictures==null) return; pictures.mkdirs(); instrumentation.waitForIdleSync(); SystemClock.sleep(700); Bitmap shown=instrumentation.getUiAutomation().takeScreenshot();
        try(java.io.OutputStream output=new java.io.FileOutputStream(new File(pictures,name+".png"))) { shown.compress(Bitmap.CompressFormat.PNG,100,output); }
    }
    void show(UserAccount account) {
        if(activity!=null) instrumentation.runOnMainSync(activity::finish); UserAccount.replace(account);
        activity=(SetupActivity)instrumentation.startActivitySync(new Intent(context,SetupActivity.class).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK|Intent.FLAG_ACTIVITY_CLEAR_TASK)); instrumentation.waitForIdleSync();
    }
    private void pages() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            UserAccount account=account(site.address,folder()); show(account); until("the row on 首页",() -> find("settings.home.account")!=null); picture("01-home-signed-out");
            tap("settings.tab.hub"); until("the short way to an AI service",() -> find("ai.entry.signIn")!=null); picture("02-hub-signed-out");
            tap("settings.tab.me"); until("the card in 我的",() -> find("settings.me.account")!=null); picture("03-me-signed-out"); tap("settings.me.account"); until("the button",() -> find("service.signIn")!=null); picture("04-account-signed-out");
            server(account);
            // Waiting for the browser, and back without an answer.
            account.signIn(page -> true); until("the way out",() -> find("service.signIn.cancel")!=null); check(!find("service.signIn").isEnabled(),"no second sign-in while one waits"); picture("05-account-waiting"); tap("service.signIn.cancel"); until("back",() -> find("service.signIn.cancel")==null && find("service.signIn").isEnabled());
            account.signIn(page -> false); until("the error",() -> find("service.error")!=null); picture("06-account-error");
            signIn(account); until("the member's page",() -> find("service.membership")!=null && find("service.ai.use")!=null); check(find("service.error")==null,"the error is gone"); picture("07-account-member");
            check(text().contains(PracticeSite.EMAIL),"who is signed in"); check(((android.widget.CompoundButton)find("service.ai.use")).isChecked(),"犀术AI is in use"); tap("service.ai.use"); check(!service().builtIn,"turned off for the keyboard"); tap("service.ai.use"); check(service().builtIn,"and on");
            tap("service.ai.improve"); until("improving off",() -> !site.improve && Boolean.FALSE.equals(account.state().improvement)); scroll(); picture("08-account-member-bottom");
            site.left=0; account.load(); until("used up",() -> account.state().allowance.get(0).remaining==0); instrumentation.waitForIdleSync(); SystemClock.sleep(300); top(); picture("09-account-used-up");
            tap("settings.back"); tap("settings.tab.home"); until("the name on 首页",() -> text().contains(PracticeSite.EMAIL) && find("account.member")!=null); picture("10-home-member"); tap("settings.tab.me"); picture("11-me-member");
            tap("settings.tab.settings"); tap("settings.open.ai"); until("the services",() -> find("ai.service.builtIn")!=null); picture("12-ai-services"); tap("settings.back"); tap("settings.tab.hub"); until("no hint once there is a service",() -> find("ai.entry.signIn")==null && find("ai.entry.add")==null);
            // Deleting: what is typed stays while the page learns something new.
            tap("settings.tab.me"); tap("settings.me.account"); tap("service.delete"); until("the password",() -> find("service.delete.password")!=null); check(!find("service.delete.confirm").isEnabled(),"not without a password"); EditText password=(EditText)find("service.delete.password");
            instrumentation.runOnMainSync(() -> password.setText("wrong")); account.load(); SystemClock.sleep(300); check(find("service.delete.password")==password && password.getText().toString().equals("wrong"),"typing is not disturbed"); picture("13-delete");
            tap("service.delete.confirm"); until("said",() -> ((TextView)activity.getWindow().getDecorView().findViewWithTag("service.delete.error")).length()>0); check(account.state().signedIn(),"still there"); picture("14-delete-wrong-password");
            // The trouble with the password belongs to that page, even when it is said after leaving.
            until("ready again",() -> password.isEnabled()); tap("settings.back"); until("the account's page",() -> find("service.delete")!=null); SystemClock.sleep(500); check(find("service.error")==null && account.state().error==null,"a wrong password is not said on the next page");
            tap("service.delete"); until("the password again",() -> find("service.delete.password")!=null); CountDownLatch hold=new CountDownLatch(1); instrumentation.runOnMainSync(() -> ((EditText)find0(activity.getWindow().getDecorView(),"service.delete.password")).setText("wrong")); site.hold=hold; tap("service.delete.confirm"); until("asking",() -> account.state().busy); tap("settings.back"); site.hold=null; hold.countDown(); until("answered",() -> !account.state().busy); SystemClock.sleep(500); check(account.state().signedIn() && find("service.error")==null,"nor when the answer comes later");
            tap("service.delete"); until("the password once more",() -> find("service.delete.password")!=null); instrumentation.runOnMainSync(() -> ((EditText)find0(activity.getWindow().getDecorView(),"service.delete.password")).setText(PracticeSite.PASSWORD)); tap("service.delete.confirm"); until("the account is gone",() -> find("service.deleted")!=null && find("service.signIn")!=null); picture("15-deleted"); account.close();
        }
        try(PracticeSite site=new PracticeSite()) {
            site.member=false; site.hasPassword=false; UserAccount account=account(site.address,folder()); signIn(account); show(account); until("the name",() -> text().contains("practice-user")); check(find("account.member")==null,"no badge"); picture("16-home-not-member"); tap("settings.home.account"); until("no 犀术AI",() -> find("service.ai.none")!=null); check(find("service.membership")==null && find("service.ai.use")==null,"nothing hints at a membership"); picture("17-account-not-member");
            tap("service.delete"); until("on the site",() -> find("service.delete.openPage")!=null && find("service.delete.confirmOnSite")!=null); picture("18-delete-on-site"); tap("service.delete.confirmOnSite"); until("still there",() -> ((TextView)activity.getWindow().getDecorView().findViewWithTag("service.delete.error")).length()>0); check(account.state().signedIn(),"an account that is still there stays");
            tap("settings.back"); site.ended=true; account.load(); until("the end of the session is said",() -> find("service.error")!=null && find("service.signIn")!=null); picture("19-session-ended"); account.close();
        }
        reset();
    }
    /** 服务器地址 on the page: to a server of the user's own, a sign-in there, and back. */
    private void server(UserAccount account) throws Exception {
        java.lang.reflect.Field field=SetupActivity.class.getDeclaredField("account"); field.setAccessible(true); AccountPages pages=(AccountPages)field.get(activity);
        try(PracticeSite own=new PracticeSite()) {
            ownStandIn=own.address;
            // In the phone's language, whichever it is: the sentences are compared with what the page was given, never with a literal.
            String host=OWN.substring(8),title=account.words().optString("serverTitle"),pitch=account.words().optString("ownServerPitch"); check(!title.isEmpty() && text().contains(title),"the row is there before signing in");
            check(!pitch.isEmpty() && find("service.pitch")!=null && !((TextView)find("service.pitch")).getText().toString().equals(pitch),"the official service speaks of 犀术AI");
            tap("service.server"); until("the question",() -> pages.serverQuestion!=null && pages.serverQuestion.isShowing()); check(pages.serverField.length()==0,"nothing stands for the official service"); picture("04a-server-question");
            instrumentation.runOnMainSync(() -> { pages.serverField.setText(OWN); pages.serverQuestion.getButton(android.content.DialogInterface.BUTTON_POSITIVE).performClick(); });
            until("the user's own server",() -> !account.state().official && !account.state().busy && find("service.pitch")!=null && ((TextView)find("service.pitch")).getText().toString().equals(pitch) && text().contains(host)); check(!text().contains("API Key") && !text().contains("API key"),"nothing of 犀术AI before signing in there"); picture("04b-own-server-signed-out");
            account.signIn(page -> { account.answer(answer(page)); return true; }); until("signed in there",() -> account.state().signedIn() && !account.state().busy && text().contains(PracticeSite.EMAIL) && find("service.server")!=null && find("service.signOut")!=null);
            check(find("service.membership")==null && find("account.member")==null,"no member on a server of the user's own"); check(find("service.ai.use")==null && find("service.ai.none")==null && find("service.ai.improve")==null && find("service.ai.notice")==null && find("service.ai.forget")==null,"and nothing of 犀术AI"); picture("04c-own-server-signed-in");
            // The field holds the address in use; emptied, it is the official service again.
            tap("service.server"); until("the question again",() -> pages.serverQuestion!=null && pages.serverQuestion.isShowing()); check(pages.serverField.getText().toString().equals(OWN),"the address in use stands in the field"); picture("04d-server-question-signed-in");
            instrumentation.runOnMainSync(() -> { pages.serverField.setText(""); pages.serverQuestion.getButton(android.content.DialogInterface.BUTTON_POSITIVE).performClick(); });
            until("the official service again",() -> account.state().official && !account.state().signedIn() && !account.state().busy && find("service.signIn")!=null && find("service.signIn").isEnabled() && find("service.pitch")!=null && !((TextView)find("service.pitch")).getText().toString().equals(pitch)); until("the server was told",() -> own.asked("POST /api/account/token/revoke")==1);
        } finally { ownStandIn=null; }
    }
    /** Deleted in the browser. Coming back asks nothing: "我已注销" does, and then clears this phone. */
    private void deletedOnSite() throws Exception {
        try(PracticeSite site=new PracticeSite()) {
            site.hasPassword=false; site.noAllowance=true; UserAccount account=account(site.address,folder()); account.signIn(page -> { account.answer(answer(page)); return true; }); until("signed in",() -> account.state().signedIn() && !account.state().busy); show(account);
            tap("settings.home.account"); tap("service.delete"); until("on the site",() -> find("service.delete.confirmOnSite")!=null); SystemClock.sleep(500);
            instrumentation.runOnMainSync(() -> instrumentation.callActivityOnStop(activity)); site.noAllowance=false; site.ended=true; int asked=site.requests.size();
            instrumentation.runOnMainSync(() -> instrumentation.callActivityOnStart(activity)); SystemClock.sleep(800); check(site.requests.size()==asked && account.state().signedIn() && find("service.delete.confirmOnSite")!=null,"coming back from the browser leaves the page as it was");
            tap("service.delete.confirmOnSite"); until("deleted",() -> account.state().deleted && find("service.deleted")!=null); check(!note().signedIn && account.state().error==null,"and nothing is left here"); account.close(); reset();
        }
    }
    private static View find0(View root,String tag) { return root.findViewWithTag(tag); }
    void scroll() { scroll(Integer.MAX_VALUE/4); }
    void top() { scroll(0); }
    private void scroll(int y) { instrumentation.runOnMainSync(() -> { View view=find0(activity.getWindow().getDecorView()); if(view!=null) view.scrollTo(0,y); }); instrumentation.waitForIdleSync(); }
    private static View find0(View root) { if(root instanceof android.widget.ScrollView) return root; if(root instanceof ViewGroup) for(int i=0;i<((ViewGroup)root).getChildCount();i++) { View found=find0(((ViewGroup)root).getChildAt(i)); if(found!=null) return found; } return null; }
}
