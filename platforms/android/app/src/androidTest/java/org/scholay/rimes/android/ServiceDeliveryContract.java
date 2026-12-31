package org.scholay.rimes.android;

import android.app.Instrumentation;
import android.content.Context;
import android.content.ContextWrapper;
import android.content.SharedPreferences;
import android.inputmethodservice.InputMethodService;
import android.os.Binder;
import android.os.Handler;
import android.os.Looper;
import android.os.Message;
import android.os.Process;
import android.os.SystemClock;
import android.text.InputType;
import android.view.View;
import android.view.ViewGroup;
import android.view.inputmethod.BaseInputConnection;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputBinding;
import java.lang.reflect.Field;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.TimeUnit;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.Future;
import java.util.concurrent.atomic.AtomicInteger;
import java.util.concurrent.atomic.AtomicReference;
import org.scholay.rimes.core.BufferSession;
import org.scholay.rimes.core.ChordGesture;
import org.scholay.rimes.core.ChordLayout;
import org.scholay.rimes.core.KeyboardLayout;
import org.scholay.rimes.core.PluginSession;
import org.scholay.rimes.core.RimeEngine;
import org.scholay.rimes.core.InputEpoch;

/**
 * Calls the real service delivery methods with a local, synchronously rejecting connection.
 * A remote editor's false return can be obscured by InputConnection IPC, so this deliberately
 * tests below IPC. No service onCreate, native engine, network, real IME binding or app data.
 * Reflection accesses only app state/entries and the public API's protected context attachment;
 * the framework connection is installed through InputMethodImpl.bindInput, never hidden fields.
 */
final class ServiceDeliveryContract {
    private static final String SOURCE="你好😀";
    private static final String OUTPUT="Hello 😀\nA complete generated block.";
    private final Context context;
    private int checks;

    private ServiceDeliveryContract(Context context) { this.context=context; }

    /** Call on the instrumentation thread. Each fixture/connection runs on the actual main Looper. */
    static int run(Instrumentation instrumentation) {
        if(Looper.myLooper()==Looper.getMainLooper()) throw new IllegalStateException("ServiceDeliveryContract must run off main");
        AtomicReference<Throwable> failure=new AtomicReference<>();
        ServiceDeliveryContract contract=new ServiceDeliveryContract(instrumentation.getTargetContext());
        instrumentation.runOnMainSync(() -> {
            try {
                contract.rejectThenRetry(false,false);
                contract.rejectThenRetry(false,true);
                contract.rejectThenRetry(true,true);
                for(boolean plugin:new boolean[]{false,true}) {
                    contract.lostFrameworkBinding(plugin,false);
                    contract.lostFrameworkBinding(plugin,true);
                    contract.retireDuringCommit(plugin);
                }
                contract.translationDirectionPolicy();
                contract.disabledMockPolicy();
                contract.translationSurvivesMockPolicy();
                contract.remoteConfigurationPolicy();
                contract.pluginAuthorizationPolicy();
                contract.clearReadyAndRetained();
                for(String guard:new String[]{"disabled","not-permitted","private","connection","no-target"}) contract.clearDenied(guard);
                contract.nineKeyCompositionProjection();
                contract.editorClassPolicy();
                contract.repeatDeleteAuthorization();
                contract.ordinaryShiftDelivery();
                contract.ownLayout();
                contract.chosenLayoutLeavesOwn();
                contract.unreadableFilesAreKept();
                contract.continuationsFollowTheText();
                contract.privateFieldsLeaveNoTrace();
                contract.ownChordMap();
                contract.pluginChoices();
            } catch(Throwable error) { failure.set(error); }
        });
        if(failure.get()!=null) throw new AssertionError("Service delivery contract failed",failure.get());
        try {
            contract.idleDeleteKeepsPluginButtons(instrumentation);
            contract.entriesChooseWhere(instrumentation);
            contract.keysBesideTheTools(instrumentation);
            contract.checks+=CapsuleNotesContract.run(instrumentation);
            contract.runningMockPolicy(instrumentation);
            contract.atomicSettingsPair(instrumentation);
            contract.deferredSettingsPair(instrumentation);
            contract.clearQueuedEngineWork(instrumentation);
            contract.marksConfirmTheCandidate(instrumentation);
            contract.latePicturesKeepTheNextPet(instrumentation);
            contract.clearPostedEngineResult(instrumentation);
            contract.clearRunningPlugin(instrumentation);
            contract.pendingDeleteRemainsOrdered(instrumentation);
            contract.importedSessionBoundary(instrumentation,false);
            contract.importedSessionBoundary(instrumentation,true);
            for(boolean reset:new boolean[]{false,true})
                for(boolean nine:new boolean[]{false,true}) contract.importedLayoutFallback(instrumentation,reset,nine);
        } catch(Throwable error) { throw new AssertionError("Service settings contract failed",error); }
        return contract.checks;
    }

    private void check(boolean condition,String label) {
        checks++; if(!condition) throw new AssertionError(label);
    }

    private void importedSessionBoundary(Instrumentation instrumentation,boolean privateMode) throws Exception {
        AtomicReference<Fixture> reference=new AtomicReference<>();
        RecordingEngine engine=new RecordingEngine("");engine.allowInitialize=privateMode;
        java.io.File temporary=java.nio.file.Files.createTempDirectory(context.getCacheDir().toPath(),"import-private-fixture").toFile();
        try {
            onMain(instrumentation,() -> {
                Fixture fixture=new Fixture(false);reference.set(fixture);
                set(fixture.service,"engine",engine);set(fixture.service,"ready",true);set(fixture.service,"session",1L);
                set(fixture.service,"importedEngineActive",true);
                set(fixture.service,"importedScheme",new RimeSchemeStore.Selection("fixture","demo","Demo",temporary));
                set(fixture.service,"builtinResources",new java.io.File(temporary,"builtin"));
                set(fixture.service,"builtinUser",new java.io.File(temporary,"builtin-user"));
                if(privateMode) set(fixture.service,"privateImportedUser",temporary);
                invoke(fixture.service,"endTarget",new Class<?>[0]);
            });
            engineIdle(instrumentation);
            check(engine.destroyed.get()==1 && engine.creates.get()==0,"field end destroys only its owned session");
            check(engine.initializations.get()==(privateMode?1:0),"ordinary field end keeps dictionaries loaded; private field closes its environment");
            check(temporary.exists()!=privateMode,"only private temporary data is removed at the field boundary");
        } finally {
            onMain(instrumentation,() -> {if(reference.get()!=null) reference.get().close();});
            engineIdle(instrumentation);
            org.scholay.rimes.core.RimeSchemeArchive.remove(temporary);
        }
    }

    private void importedLayoutFallback(Instrumentation instrumentation,boolean reset,boolean nine) throws Exception {
        AtomicReference<Fixture> reference=new AtomicReference<>();
        RecordingEngine engine=new RecordingEngine("");engine.allowInitialize=true;
        String original=nine?"demo_t9":"demo",optional=nine?"demo":"demo_t9";
        engine.rejectedSchema=optional;
        java.io.File resources=java.nio.file.Files.createTempDirectory(context.getCacheDir().toPath(),"import-layout-fixture").toFile();
        try {
            java.io.File build=new java.io.File(resources,"build");java.nio.file.Files.createDirectories(build.toPath());
            for(String id:new String[]{"demo","demo_t9"}) {
                String yaml="schema:\n  schema_id: "+id+"\nengine:\n  translators: [script_translator]\ntranslator:\n  dictionary: words\nspeller:\n  alphabet: abcdefghijklmnopqrstuvwxyz23456789\n  delimiter: \"'\"\n  algebra:\n    - erase/^xx$/\n";
                if(id.endsWith("_t9")) yaml+="    - xlit/abcdefghijklmnopqrstuvwxyz/22233344455566677778889999/\n";
                java.nio.file.Files.write(new java.io.File(build,id+".schema.yaml").toPath(),yaml.getBytes(java.nio.charset.StandardCharsets.UTF_8));
            }
            onMain(instrumentation,() -> {
                Fixture fixture=new Fixture(false);reference.set(fixture);
                RimeSchemeStore.Selection imported=new RimeSchemeStore.Selection("fixture",original,"Demo",resources);
                imported.layouts=org.scholay.rimes.core.ImportedKeyboardLayouts.read(resources,original);
                set(fixture.service,"importedScheme",imported);
                set(fixture.service,"engine",engine);set(fixture.service,"ready",true);set(fixture.service,"session",1L);
                set(fixture.service,"layout",nine?"qwerty":"nineKey");
                if(reset) invoke(fixture.service,"resetEngine",new Class<?>[0]);
                else invoke(fixture.service,"settleAndSwitch",new Class<?>[]{Runnable.class},(Runnable)() -> {});
            });
            engineIdle(instrumentation);
            onMain(instrumentation,() -> {
                Fixture fixture=reference.get();
                check(engine.selections.get()==2 && original.equals(engine.selected),"unavailable optional variant returns to the activated schema");
                check(!(Boolean)get(fixture.service,"failed") && (Boolean)get(fixture.service,"ready"),"fallback preserves a usable engine");
                check((Boolean)invoke(fixture.service,"nineKeyEngine",new Class<?>[0])==nine,"visible layout follows the schema that actually loaded");
                engine.rejectedSchema=null;
                invoke(fixture.service,"chooseLayout",new Class<?>[]{String.class},nine?"qwerty":"nineKey");
            });
            engineIdle(instrumentation);
            onMain(instrumentation,() -> {
                Fixture fixture=reference.get();
                check(engine.selections.get()==3 && optional.equals(engine.selected),"tapping the saved but unloaded layout retries its optional schema");
                check((Boolean)invoke(fixture.service,"nineKeyEngine",new Class<?>[0])!=nine,"successful retry updates the visible layout");
            });
        } finally {
            onMain(instrumentation,() -> {if(reference.get()!=null) reference.get().close();});
            engineIdle(instrumentation);
            org.scholay.rimes.core.RimeSchemeArchive.remove(resources);
        }
    }

    private void rejectThenRetry(boolean plugin,boolean all) throws Exception {
        try(Fixture fixture=new Fixture(plugin)) {
            String wanted=plugin?OUTPUT:SOURCE;
            List<Integer> before=fixture.expectations();
            fixture.connection.accept=false;
            fixture.send(all);
            check(fixture.connection.attempts==1,"rejected commit is actually attempted");
            check(fixture.connection.accepted.isEmpty(),"rejected commit does not mutate fake host");
            check(wanted.equals(fixture.connection.lastAttempt),"rejected commit contains exact ordinary/generated text");
            check(SOURCE.equals(fixture.buffer.text()),"rejection retains full source");
            check(fixture.selection()==7 && fixture.selectionStart()==7,"rejection keeps both selection positions");
            check(before.equals(fixture.expectations()),"rejection does not add or remove expected selections");
            if(plugin) {
                check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.READY,"rejected plugin output remains READY");
                check(OUTPUT.equals(fixture.plugins.prepare(fixture.buffer).text),"rejected plugin output remains complete and retryable");
            }
            fixture.connection.accept=true;
            fixture.send(all);
            check(fixture.connection.attempts==2,"retry makes exactly one further commit attempt");
            check(fixture.connection.accepted.size()==1 && wanted.equals(fixture.connection.accepted.get(0)),"retry commits exact text once");
            check(fixture.buffer.text().isEmpty() && fixture.buffer.blockCount()==0,"accepted complete block consumes source once");
            check(fixture.selection()==7+wanted.length() && fixture.selectionStart()==7+wanted.length(),"accepted commit advances by UTF16 units");
            List<Integer> after=new ArrayList<>(before); after.add(7+wanted.length());
            check(after.equals(fixture.expectations()),"accepted commit registers only its actual expected selection");
            if(plugin) {
                check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.IDLE,"accepted plugin result becomes idle");
                check(fixture.plugins.prepare(fixture.buffer)==null,"accepted plugin result is no longer sendable");
            }
            fixture.send(all);
            check(fixture.connection.attempts==2 && fixture.connection.accepted.size()==1,"repeated Send cannot duplicate consumed output");
            check(after.equals(fixture.expectations()),"empty repeated Send cannot manufacture another selection expectation");
        }
    }

    private void lostFrameworkBinding(boolean plugin,boolean duringCommit) throws Exception {
        try(Fixture fixture=new Fixture(plugin)) {
            Connection next=new Connection(context);
            List<Integer> before=fixture.expectations();
            if(duringCommit) fixture.connection.beforeReturn=() -> fixture.bind(next);
            else fixture.bind(next);
            fixture.connection.accept=true;
            fixture.send(true);
            check(fixture.connection.attempts==(duringCommit?1:0),"old delivery requires the current framework binding");
            check(next.attempts==0,"old delivery never calls the new connection");
            check(SOURCE.equals(fixture.buffer.text()),"lost authorization does not consume captured source");
            check(fixture.selection()==7 && fixture.selectionStart()==7,"lost authorization does not advance selection");
            check(before.equals(fixture.expectations()),"lost authorization leaves expected selections unchanged");
            if(plugin) check(OUTPUT.equals(fixture.plugins.snapshot(fixture.buffer).output),"authorization loss does not acknowledge old plugin result");
        }
    }

    private void retireDuringCommit(boolean plugin) throws Exception {
        try(Fixture fixture=new Fixture(plugin)) {
            Connection next=new Connection(context);
            fixture.connection.accept=true;
            fixture.connection.beforeReturn=() -> {
                // Use the service's real retirement callback, then install a fresh synthetic target.
                fixture.service.onUnbindInput();
                fixture.bind(next);
                set(fixture.service,"target",next);
                fixture.buffer.beginTarget(true); fixture.buffer.setEnabled(true);
                fixture.buffer.appendCommittedBlock("新目标😀");
                set(fixture.service,"selection",19); set(fixture.service,"selectionStart",19);
                fixture.expected().add(17);
            };
            fixture.send(true);
            check(fixture.connection.attempts==1 && fixture.connection.accepted.size()==1,"old connection may accept before retirement returns");
            check(next.attempts==0,"commit-time retirement never forwards output to new target");
            check("新目标😀".equals(fixture.buffer.text()),"old acknowledgement cannot consume the new target draft");
            check(fixture.selection()==19 && fixture.selectionStart()==19,"old commit cannot overwrite new target selection");
            check(fixture.expectations().size()==1 && fixture.expectations().get(0)==17,"old commit cannot add an expectation to new target");
            check(fixture.plugins.snapshot(fixture.buffer).plugin==null && fixture.plugins.snapshot(fixture.buffer).output.isEmpty(),"retirement clears plugin selection and output");
        }
    }

    private void translationDirectionPolicy() throws Exception {
        try(Fixture fixture=new Fixture(true)) {
            PluginSession.Request old=fixture.preparedRequest;
            long serial=fixture.plugins.snapshot(fixture.buffer).requestSerial;
            fixture.settings.setTranslationDirection("auto");
            check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.READY
                    && fixture.plugins.snapshot(fixture.buffer).requestSerial==serial,"unchanged direction preserves a completed translation");
            fixture.settings.setTranslationDirection("en-zh");
            check("en-zh".equals(get(fixture.service,"translationDirection")),"external direction notification updates service policy");
            check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.IDLE
                    && fixture.plugins.snapshot(fixture.buffer).output.isEmpty(),"external direction change invalidates old output");
            check(SOURCE.equals(fixture.buffer.text()) && fixture.connection.attempts==0,"direction change retains source without host delivery");
            check(!fixture.plugins.update(old,fixture.buffer,OUTPUT,true)
                    && !fixture.plugins.fail(old,fixture.buffer,"late failure"),"old direction request rejects late success and failure");
            fixture.settings.setTranslationDirection("auto");
            check(!fixture.plugins.update(old,fixture.buffer,OUTPUT,true)
                    && fixture.plugins.prepare(fixture.buffer)==null,"returning to old direction cannot revive its request");
            fixture.send(true);
            check(fixture.connection.attempts==0 && SOURCE.equals(fixture.buffer.text()),"invalidated translation is unsendable");
        }
        try(Fixture fixture=new Fixture(false)) {
            fixture.prepare("ask",OUTPUT);
            fixture.settings.setTranslationDirection("zh-en");
            check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.READY
                    && OUTPUT.equals(fixture.plugins.snapshot(fixture.buffer).output),"translation direction does not discard unrelated AI output");
        }
    }

    private void disabledMockPolicy() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            PluginSession.Request old=fixture.prepare("ask",OUTPUT);
            fixture.settings.setAiMockEnabled(false);
            check(!(Boolean)get(fixture.service,"aiMockEnabled"),"external Mock setting reaches service");
            check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.IDLE
                    && fixture.plugins.snapshot(fixture.buffer).output.isEmpty(),"disabling Mock invalidates completed AI output");
            check(SOURCE.equals(fixture.buffer.text()) && fixture.connection.attempts==0,"disabling Mock preserves source and host");
            invoke(fixture.service,"runPlugin",new Class<?>[0]);
            fixture.send(false);
            check(get(fixture.service,"pluginJob")==null && fixture.connection.attempts==0
                    && fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.IDLE,"disabled Mock rejects Run and Send");
            // Exercise the insertion gate independently from request invalidation.
            PluginSession.Request injected=fixture.prepare("ask",OUTPUT);
            fixture.send(true);
            check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.READY
                    && fixture.connection.attempts==0 && SOURCE.equals(fixture.buffer.text()),"disabled Mock rejects even a current completed result");
            fixture.settings.setAiMockEnabled(true);
            check(!fixture.plugins.update(old,fixture.buffer,OUTPUT,true)
                    && !fixture.plugins.update(injected,fixture.buffer,OUTPUT,true)
                    && fixture.plugins.prepare(fixture.buffer)==null,"re-enabling Mock never revives pre-policy results");
        }
    }

    private static final String OWN_KEY="synthetic-own-key";
    /** 犀术AI in the Buffer: the keyboard's thread never waits for it, whatever the service does. */
    static int builtInAi(Instrumentation instrumentation,PracticeSite site,String note) throws Exception {
        ServiceDeliveryContract contract=new ServiceDeliveryContract(instrumentation.getTargetContext()); AtomicReference<Fixture> made=new AtomicReference<>();
        contract.onMain(instrumentation,() -> { Fixture fixture=contract.new Fixture(false); made.set(fixture); fixture.preferences.edit().putString(BuiltInAi.KEY,note).apply(); new OpenAiSettings(fixture.preferences).save("https://127.0.0.1:1/v1","own-model",OWN_KEY,true,true); new BuiltInAi(fixture.preferences).choose(true); fixture.settings.setAiMockEnabled(false); set(fixture.service,"activePlugin","ask"); fixture.plugins.select("ask"); });
        try { contract.builtInAi(instrumentation,site,made.get()); contract.ownTranslation(instrumentation,site,made.get()); contract.halfway(instrumentation,site,made.get(),note); return contract.checks; }
        finally { contract.onMain(instrumentation,() -> made.get().close()); }
    }
    private void builtInAi(Instrumentation instrumentation,PracticeSite site,Fixture fixture) throws Exception {
        onMain(instrumentation,() -> { check(((OpenAiSettings.Snapshot)get(fixture.service,"cometProfile")).builtIn,"the keyboard follows the account: "+fixture.preferences.getString(BuiltInAi.KEY,"nothing")); run(fixture); });
        waitFor(instrumentation,fixture,PluginSession.Status.READY);
        onMain(instrumentation,() -> {
            check("第一句，第二句。".equals(fixture.plugins.snapshot(fixture.buffer).output) && get(fixture.service,"builtInJob")==null,"the answer is in the Buffer"); check(fixture.connection.attempts==0,"and goes nowhere by itself");
            check((Boolean)invoke(fixture.service,"aiWrote",new Class<?>[]{PluginSession.Snapshot.class},fixture.plugins.snapshot(fixture.buffer)),"marked as written by AI"); });
        check(site.headers.contains("Authorization: Bearer practice-access"),"the question is asked for the account");
        for(String sent:site.headers) check(!sent.contains(OWN_KEY),"the user's own key goes nowhere else: header"); for(org.json.JSONObject sent:site.questions) check(!sent.toString().contains(OWN_KEY),"the user's own key goes nowhere else: question");
        // The service does not answer at all.
        java.util.concurrent.CountDownLatch hold=new java.util.concurrent.CountDownLatch(1); site.hold=hold;
        onMain(instrumentation,() -> { long start=SystemClock.elapsedRealtime(); run(fixture); check(SystemClock.elapsedRealtime()-start<250,"asking does not wait"); fixture.connection.accept=true; });
        check(EngineWorker.QUEUE.submit(() -> true).get(2,TimeUnit.SECONDS),"typing goes on meanwhile");
        onMain(instrumentation,() -> { check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.RUNNING && get(fixture.service,"builtInJob")!=null,"still asking"); long start=SystemClock.elapsedRealtime(); invoke(fixture.service,"cancelPlugin",new Class<?>[0]); check(SystemClock.elapsedRealtime()-start<250 && get(fixture.service,"builtInJob")==null,"calling it off does not wait"); });
        site.hold=null; hold.countDown();
        site.refusal="ai_daily_limit"; onMain(instrumentation,() -> { fixture.plugins.invalidate(); run(fixture); }); waitFor(instrumentation,fixture,PluginSession.Status.ERROR);
        onMain(instrumentation,() -> check(fixture.plugins.snapshot(fixture.buffer).output.isEmpty() && fixture.plugins.snapshot(fixture.buffer).message.matches("(?s).*[\\u4e00-\\u9fff].*"),"a refusal is worded and shows no answer")); site.refusal=null;
    }
    /** The user's own service goes on translating while 犀术AI does the rest. */
    private void ownTranslation(Instrumentation instrumentation,PracticeSite site,Fixture fixture) throws Exception {
        int asked=site.questions.size();
        onMain(instrumentation,() -> {
            choose(fixture,"translate"); check(((String)invoke(fixture.service,"pluginStatus",new Class<?>[]{PluginSession.Snapshot.class},fixture.plugins.snapshot(fixture.buffer))).contains("own-model"),"translating is left to the user's own service"); run(fixture);
            check(get(fixture.service,"pluginJob")!=null && get(fixture.service,"builtInJob")==null,"and asked of it"); });
        waitFor(instrumentation,fixture,PluginSession.Status.ERROR); check(site.questions.size()==asked,"犀术AI gets nothing to translate"); onMain(instrumentation,() -> choose(fixture,"ask"));
    }
    private static void choose(Fixture fixture,String plugin) throws Exception { fixture.plugins.invalidate(); set(fixture.service,"activePlugin",plugin); fixture.plugins.select(plugin); }
    private void halfway(Instrumentation instrumentation,PracticeSite site,Fixture fixture,String note) throws Exception {
        java.util.concurrent.CountDownLatch refused=new java.util.concurrent.CountDownLatch(1); site.holdAnswer=refused; site.refusalHalfway="ai_request_rejected"; onMain(instrumentation,() -> run(fixture)); firstPiece(instrumentation,fixture); refused.countDown(); waitFor(instrumentation,fixture,PluginSession.Status.ERROR);
        onMain(instrumentation,() -> check(fixture.plugins.snapshot(fixture.buffer).output.isEmpty() && fixture.plugins.snapshot(fixture.buffer).message.matches("(?s).*[\\u4e00-\\u9fff].*"),"a refusal halfway is worded and takes back what was shown")); site.refusalHalfway=null; site.holdAnswer=null;
        // The account is gone: nothing is asked any more.
        int asked=site.questions.size(); onMain(instrumentation,() -> { new OpenAiSettings(fixture.preferences).clear(); fixture.preferences.edit().remove(BuiltInAi.KEY).apply(); check(!((OpenAiSettings.Snapshot)get(fixture.service,"cometProfile")).enabled,"signing out reaches the keyboard"); run(fixture); }); SystemClock.sleep(200); check(site.questions.size()==asked,"and nothing is sent");
        // Another field while the answer is still coming.
        java.util.concurrent.CountDownLatch late=new java.util.concurrent.CountDownLatch(1); site.holdAnswer=late; Connection next=new Connection(context); int before=fixture.connection.attempts;
        onMain(instrumentation,() -> { fixture.preferences.edit().putString(BuiltInAi.KEY,note).apply(); choose(fixture,"ask"); run(fixture); }); firstPiece(instrumentation,fixture);
        onMain(instrumentation,() -> { invoke(fixture.service,"endTarget",new Class<?>[0]); check(get(fixture.service,"builtInJob")==null,"leaving the field calls the question off"); fixture.bind(next); set(fixture.service,"target",next); fixture.buffer.beginTarget(true); fixture.buffer.setEnabled(true); fixture.buffer.appendCommittedBlock(SOURCE); choose(fixture,"ask"); });
        late.countDown(); SystemClock.sleep(500); onMain(instrumentation,() -> check(fixture.plugins.snapshot(fixture.buffer).output.isEmpty() && fixture.plugins.snapshot(fixture.buffer).status!=PluginSession.Status.READY && next.attempts==0 && fixture.connection.attempts==before,"nothing of the answer reaches the next field")); site.holdAnswer=null;
    }
    private void firstPiece(Instrumentation instrumentation,Fixture fixture) throws Exception {
        long end=SystemClock.elapsedRealtime()+20000; AtomicReference<String> shown=new AtomicReference<>("");
        while(!shown.get().equals("第一句，")) { if(SystemClock.elapsedRealtime()>end) throw new AssertionError("the first piece never came"); SystemClock.sleep(20); onMain(instrumentation,() -> shown.set(fixture.plugins.snapshot(fixture.buffer).output)); }
    }
    private static void run(Fixture fixture) throws Exception { invoke(fixture.service,"runPlugin",new Class<?>[0]); }
    private void waitFor(Instrumentation instrumentation,Fixture fixture,PluginSession.Status status) throws Exception {
        long end=SystemClock.elapsedRealtime()+20000; AtomicReference<PluginSession.Status> now=new AtomicReference<>();
        do { onMain(instrumentation,() -> now.set(fixture.plugins.snapshot(fixture.buffer).status)); if(now.get()==status) return; SystemClock.sleep(20); } while(SystemClock.elapsedRealtime()<end);
        throw new AssertionError("the plug-in never became "+status+", it is "+now.get());
    }

    private void translationSurvivesMockPolicy() throws Exception {
        try(Fixture fixture=new Fixture(true)) {
            fixture.settings.setAiMockEnabled(false);
            check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.READY
                    && SOURCE.equals(fixture.buffer.text()),"Mock switch preserves offline translation and source");
            fixture.connection.accept=true; fixture.send(true);
            check(fixture.connection.accepted.size()==1 && OUTPUT.equals(fixture.connection.accepted.get(0))
                    && fixture.buffer.text().isEmpty(),"translation remains sendable while AI Mock is disabled");
        }
    }

    private interface MainAction { void run() throws Exception; }
    private void onMain(Instrumentation instrumentation,MainAction action) throws Exception {
        AtomicReference<Throwable> failure=new AtomicReference<>();
        instrumentation.runOnMainSync(() -> { try { action.run(); } catch(Throwable error) { failure.set(error); } });
        Throwable error=failure.get();
        if(error instanceof Error) throw (Error)error;
        if(error instanceof Exception) throw (Exception)error;
    }
    private void engineIdle(Instrumentation instrumentation) throws Exception {
        EngineWorker.QUEUE.submit(() -> {}).get(10,TimeUnit.SECONDS);
        instrumentation.waitForIdleSync();
    }

    /** Hold the real service's posted worker callbacks, then replay them after an off/on cycle. */
    private void runningMockPolicy(Instrumentation instrumentation) throws Exception {
        AtomicReference<Fixture> reference=new AtomicReference<>();
        onMain(instrumentation,() -> {
            Fixture fixture=new Fixture(false); reference.set(fixture);
            fixture.holding=new HoldingHandler(); set(fixture.service,"main",fixture.holding);
            set(fixture.service,"activePlugin","ask"); fixture.plugins.select("ask");
            invoke(fixture.service,"runPlugin",new Class<?>[0]);
            check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.RUNNING
                    && get(fixture.service,"pluginJob")!=null,"real Mock worker starts under enabled policy");
        });
        try {
            AtomicInteger held=new AtomicInteger(); long deadline=SystemClock.elapsedRealtime()+15000;
            do {
                onMain(instrumentation,() -> held.set(reference.get().holding.callbacks.size()));
                if(held.get()>0) break;
                SystemClock.sleep(20);
            } while(SystemClock.elapsedRealtime()<deadline);
            check(held.get()>0,"real worker posted an observable callback within 15s");
            onMain(instrumentation,() -> {
                Fixture fixture=reference.get();
                BufferPluginExecutor.Job old=(BufferPluginExecutor.Job)get(fixture.service,"pluginJob");
                fixture.settings.setAiMockEnabled(false);
                Field token=old.getClass().getDeclaredField("cancellation"); token.setAccessible(true);
                check(((PluginCancellation)token.get(old)).isCancelled() && get(fixture.service,"pluginJob")==null,"disabling Mock cancels and detaches the actual Job");
                invoke(fixture.service,"runPlugin",new Class<?>[0]); fixture.send(true);
                check(fixture.connection.attempts==0 && fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.IDLE,"disabled running Mock cannot restart or send");
                fixture.settings.setAiMockEnabled(true);
                fixture.holding.replay();
                check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.IDLE
                        && fixture.plugins.snapshot(fixture.buffer).output.isEmpty(),"already-posted callbacks cannot revive request after off/on");
                check(SOURCE.equals(fixture.buffer.text()) && fixture.connection.attempts==0,"cancelled callback replay retains source and host");
            });
        } finally { onMain(instrumentation,() -> { if(reference.get()!=null) reference.get().close(); }); }
    }

    private void atomicSettingsPair(Instrumentation instrumentation) throws Exception {
        AtomicReference<Fixture> reference=new AtomicReference<>(); RecordingEngine engine=new RecordingEngine("nihk");
        onMain(instrumentation,() -> {
            Fixture fixture=new Fixture(false); reference.set(fixture);
            fixture.preferences.edit().putString(KeyboardSettings.KEY_SCHEMA,"rimes_wubi").apply();
            set(fixture.service,"engine",engine); set(fixture.service,"session",1L); set(fixture.service,"ready",true);
            set(fixture.service,"snapshot",engine.current);
            for(String flag:new String[]{"numeric","symbols","emoji","uppercase","english"}) set(fixture.service,flag,true);
            fixture.settings.setLayout("nineKey");
            check("rimes_pinyin".equals(get(fixture.service,"schema")) && "nineKey".equals(get(fixture.service,"layout")),"per-key notifications apply the final schema/layout pair");
            check((Integer)get(fixture.service,"pending")==1,"one atomic pair dispatches one old-code settlement");
            for(String flag:new String[]{"numeric","symbols","emoji","uppercase","english"}) check(!(Boolean)get(fixture.service,flag),"external nine-key change resets "+flag);
        });
        try {
            engineIdle(instrumentation);
            onMain(instrumentation,() -> {
                Fixture fixture=reference.get();
                check(engine.clears.get()==1 && engine.snapshots.get()==1 && engine.selections.get()==1,"atomic notifications clear/read/switch engine exactly once");
                check("rimes_pinyin9".equals(engine.selected),"final pair selects the nine-key Pinyin engine");
                check((SOURCE+"nihk").equals(fixture.buffer.text()) && fixture.connection.attempts==0,"old raw code settles once into existing Buffer");
                check((Integer)get(fixture.service,"pending")==0,"single settlement finishes without stale pending count");
            });
        } finally { onMain(instrumentation,() -> { if(reference.get()!=null) reference.get().close(); }); }
    }

    private void deferredSettingsPair(Instrumentation instrumentation) throws Exception {
        AtomicReference<Fixture> reference=new AtomicReference<>(); RecordingEngine engine=new RecordingEngine("");
        onMain(instrumentation,() -> {
            Fixture fixture=new Fixture(false); reference.set(fixture);
            char[] full=new char[BufferSession.MAX_CHARACTERS]; java.util.Arrays.fill(full,'x');
            fixture.buffer.clear(); fixture.buffer.appendCommittedBlock(new String(full));
            // The service itself creates an undeliverable literal and retains it at the capacity bound.
            invoke(fixture.service,"type",new Class<?>[]{String.class},"!");
            check(!((String)get(fixture.service,"retained")).isEmpty(),"capacity failure creates real retained delivery");
            set(fixture.service,"engine",engine); set(fixture.service,"session",1L); set(fixture.service,"ready",true);
            set(fixture.service,"snapshot",engine.current);
            fixture.settings.setLayout("nineKey");
            check("qwerty".equals(get(fixture.service,"layout")) && get(fixture.service,"deferredSettingsPair")!=null,"settings pair defers while old delivery cannot be consumed");
            check(engine.clears.get()==0 && (Integer)get(fixture.service,"pending")==0,"deferred mode does not prematurely settle or switch engine");
            fixture.buffer.deleteLastBlock();
            invoke(fixture.service,"retryRetained",new Class<?>[0]);
            check("nineKey".equals(get(fixture.service,"layout")) && get(fixture.service,"deferredSettingsPair")==null,"successful retained retry applies saved settings pair");
        });
        try {
            engineIdle(instrumentation);
            onMain(instrumentation,() -> {
                Fixture fixture=reference.get();
                check("!".equals(fixture.buffer.text()) && fixture.connection.attempts==0,"retry preserves old literal without sending it to the host");
                check(engine.clears.get()==0 && engine.snapshots.get()==1 && engine.selections.get()==1,"deferred atomic pair switches once after successful retry");
            });
        } finally { onMain(instrumentation,() -> { if(reference.get()!=null) reference.get().close(); }); }
    }

    /** Clear is a discard transaction, including a real capacity-failed service delivery. */
    private void clearReadyAndRetained() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            char[] full=new char[BufferSession.MAX_CHARACTERS]; java.util.Arrays.fill(full,'x');
            fixture.buffer.clear(); fixture.buffer.appendCommittedBlock(new String(full));
            invoke(fixture.service,"type",new Class<?>[]{String.class},"旧😀");
            check(!((String)get(fixture.service,"retained")).isEmpty() && !fixture.retained().isEmpty(),"capacity failure retains an actual service result before clear");
            PluginSession.Request old=fixture.prepare("translate",OUTPUT);
            set(fixture.service,"snapshot",new RimeEngine.Snapshot(true,"ni","ni",2,"",new String[]{"你"},new String[]{"ni"},0,0,true));
            set(fixture.service,"pending",3); set(fixture.service,"punctuationOpen",true);
            InputEpoch.Ticket ticket=fixture.epoch().issue(); List<Integer> expected=fixture.expectations();
            fixture.clear();
            check(fixture.buffer.isEnabled() && fixture.buffer.isPermitted(),"clear preserves enabled and permitted Buffer mode");
            check("translate".equals(get(fixture.service,"activePlugin")) && "translate".equals(fixture.plugins.snapshot(fixture.buffer).plugin),"clear preserves selected plugin in service and core");
            check(fixture.buffer.text().isEmpty() && fixture.buffer.blockCount()==0,"clear removes every confirmed source block");
            check(get(fixture.service,"snapshot")==RimeEngine.Snapshot.EMPTY && (Integer)get(fixture.service,"pending")==0,"clear removes composition and outstanding pending count");
            check(fixture.retained().isEmpty() && ((String)get(fixture.service,"retained")).isEmpty(),"clear discards retained results rather than retrying freed capacity");
            check(!(Boolean)get(fixture.service,"punctuationOpen"),"clear dismisses composition-only choices");
            check(!fixture.epoch().current(ticket),"clear revokes pre-clear engine and plugin tickets");
            check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.IDLE && fixture.plugins.prepare(fixture.buffer)==null
                    && get(fixture.service,"pluginResultAuthorization")==null,"clear revokes ready output and its delivery grant");
            check(!fixture.plugins.update(old,fixture.buffer,OUTPUT,true) && !fixture.plugins.fail(old,fixture.buffer,"late"),"cleared request rejects late success and failure");
            invoke(fixture.service,"retryRetained",new Class<?>[0]); invoke(fixture.service,"delete",new Class<?>[0]); fixture.clear();
            check(fixture.buffer.text().isEmpty() && fixture.retained().isEmpty(),"retry, Delete and repeated clear cannot refill discarded source");
            check(fixture.connection.attempts==0 && fixture.connection.deletions==0 && fixture.connection.compositions==0,"Buffer clear and empty Buffer Delete never alter host text");
            check(fixture.selection()==7 && fixture.selectionStart()==7 && expected.equals(fixture.expectations()),"clear never advances host selection or expected selections");
            fixture.buffer.appendCommittedBlock("新😀"); invoke(fixture.service,"retryRetained",new Class<?>[0]);
            check("新😀".equals(fixture.buffer.text()),"discarded retained results cannot contaminate a later draft");
        }
    }

    private void clearDenied(String guard) throws Exception {
        try(Fixture fixture=new Fixture(true)) {
            if("disabled".equals(guard)) fixture.buffer.setEnabled(false);
            else if("not-permitted".equals(guard)) fixture.buffer.beginTarget(false);
            else if("private".equals(guard)) set(fixture.service,"privateField",true);
            else if("connection".equals(guard)) fixture.bind(new Connection(context));
            else set(fixture.service,"target",null);
            set(fixture.service,"pending",2);
            RimeEngine.Snapshot before=new RimeEngine.Snapshot(true,"n","n",1,"",new String[0],new String[0],0,0,true);
            set(fixture.service,"snapshot",before);
            String source=fixture.buffer.text(); boolean enabled=fixture.buffer.isEnabled(),permitted=fixture.buffer.isPermitted();
            InputEpoch.Ticket ticket=fixture.epoch().issue(); List<Integer> expected=fixture.expectations();
            fixture.clear();
            check(source.equals(fixture.buffer.text()) && fixture.buffer.isEnabled()==enabled && fixture.buffer.isPermitted()==permitted,"denied "+guard+" clear leaves source and Buffer mode unchanged");
            check(get(fixture.service,"snapshot")==before && (Integer)get(fixture.service,"pending")==2 && fixture.epoch().current(ticket),"denied "+guard+" clear does not retire unrelated work");
            check("translate".equals(get(fixture.service,"activePlugin")) && expected.equals(fixture.expectations()) && fixture.selection()==7,"denied "+guard+" clear preserves plugin and selection state");
            check(fixture.connection.attempts==0 && fixture.connection.deletions==0 && fixture.connection.compositions==0,"denied "+guard+" clear makes no host calls");
        }
    }

    /** Native buttons are from the real input-view builder; this is a state gate, not frame evidence. */
    private void idleDeleteKeepsPluginButtons(Instrumentation instrumentation) throws Exception {
        AtomicReference<Fixture> reference=new AtomicReference<>(); RecordingEngine engine=new RecordingEngine("");
        try {
            onMain(instrumentation,() -> {
            Fixture fixture=new Fixture(true); reference.set(fixture);
            set(fixture.service,"engine",engine); set(fixture.service,"session",1L); set(fixture.service,"ready",true);
            fixture.service.onCreateInputView();
            KeyboardRibbon row=(KeyboardRibbon)get(fixture.service,"toolRibbon");
            check(row.ids().size()==7 && (Boolean)invoke(fixture.service,"canSelectPlugin",new Class<?>[0]),"idle real plugin shortcuts start available");
            for(int i=0;i<row.ids().size();i++) check(row.button(i).isEnabled(),"idle plugin "+i+" is enabled before deletion");
            invoke(fixture.service,"delete",new Class<?>[0]);
            check(fixture.buffer.text().isEmpty() && fixture.connection.attempts==0,"idle Buffer Delete removes its whole block without host commit");
            check((Integer)get(fixture.service,"pending")==0 && (Boolean)invoke(fixture.service,"canSelectPlugin",new Class<?>[0]),"idle Delete never enters pending or closes the plugin gate");
            for(int i=0;i<row.ids().size();i++) check(row.button(i).isEnabled(),"idle plugin "+i+" remains natively enabled after deletion");
            check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.IDLE,"idle source deletion revokes previously ready generated output");
            fixture.buffer.setEnabled(false); fixture.connection.beforeCursor="A😀";
            invoke(fixture.service,"delete",new Class<?>[0]);
            check(fixture.connection.deletions==1 && fixture.connection.deleteBefore==1 && fixture.connection.deleteAfter==0,"idle host Delete uses one codepoint through the direct path");
            check(fixture.selection()==5 && (Integer)get(fixture.service,"pending")==0,"idle host Delete accounts for supplementary UTF16 units without pending");
            });
            engineIdle(instrumentation);
            onMain(instrumentation,() -> {
            check(engine.snapshots.get()==0 && engine.keys.get()==0 && engine.clears.get()==0 && engine.creates.get()==0,"idle deletes do not call or reset the engine");
            set(reference.get().service,"ready",false);
            });
        } finally { onMain(instrumentation,() -> { if(reference.get()!=null) reference.get().close(); }); engineIdle(instrumentation); }
    }

    /** The Buffer's tools take a column from the keys: every key keeps its place in what is left, and types what it shows. */
    private void keysBesideTheTools(Instrumentation instrumentation) throws Exception {
        AtomicReference<Fixture> reference=new AtomicReference<>(); RecordingEngine engine=new RecordingEngine("");
        engine.plan('q',new RimeEngine.Snapshot(true,"q","q",1,"",new String[]{"去"},new String[]{"qu"},0,0,true));
        engine.plan('p',new RimeEngine.Snapshot(true,"qp","qp",2,"",new String[]{"其品"},new String[]{"qi pin"},0,0,true));
        try {
            onMain(instrumentation,() -> {
            Fixture fixture=new Fixture(false); reference.set(fixture); RimesInputMethodService service=fixture.service;
            set(service,"engine",engine); set(service,"session",1L); set(service,"ready",true);
            View root=service.onCreateInputView(); float density=context.getResources().getDisplayMetrics().density;
            ViewGroup keys=(ViewGroup)get(service,"keys"); View tools=root.findViewWithTag("keyboard.tools"),container=(View)keys.getParent();
            KeyboardEntryBar bar=(KeyboardEntryBar)get(service,"entries");
            check(KeyboardRibbon.columnDp(375)==40 && KeyboardRibbon.columnDp(376)==44 && KeyboardRibbon.columnDp(320)==40,"the column is 44 dp, and 40 dp on a keyboard of 375 dp or less");
            View toolButton=root.findViewWithTag("keyboard.buffer.tool");
            for(int dp:new int[]{393,360}) {
                int width=Math.round(dp*density); layout(root,width); View q=keyNamed(keys,"q");
                check(!shown(tools) && shown(toolButton) && keys.getLeft()==0 && keys.getWidth()==width-root.getPaddingLeft()-root.getPaddingRight() && Math.abs(q.getWidth()-keys.getWidth()/10f)<=1,"at "+dp+" dp the folded column leaves the keys their whole width");
            }
            keyNamed(keys,"q").performClick();
            });
            engineIdle(instrumentation);
            onMain(instrumentation,() -> {
            Fixture fixture=reference.get(); RimesInputMethodService service=fixture.service; View root=(View)get(service,"keyboard"); float density=context.getResources().getDisplayMetrics().density;
            ViewGroup keys=(ViewGroup)get(service,"keys"); View tools=root.findViewWithTag("keyboard.tools"),container=(View)keys.getParent();
            set(service,"snapshot",RimeEngine.Snapshot.EMPTY); set(service,"pending",0); invoke(service,"render",new Class<?>[0]);
            root.findViewWithTag("keyboard.buffer.tool").performClick();
            for(int dp:new int[]{393,360,320}) {
                int width=Math.round(dp*density); layout(root,width);
                check(shown(tools) && tools.getLeft()==0 && tools.getHeight()==container.getHeight() && keys.getLeft()==tools.getWidth()+Math.round(2*density),"at "+dp+" dp the column stands at the left, as high as the keys, and the keys begin beside it");
                check(keys.getLeft()+keys.getWidth()==container.getWidth() && container.getWidth()==width-root.getPaddingLeft()-root.getPaddingRight(),"at "+dp+" dp the keys end where they ended");
                View q=keyNamed(keys,"q"),p=keyNamed(keys,"p"),a=keyNamed(keys,"a");
                check(q.getLeft()==0 && Math.abs(p.getRight()-keys.getWidth())<=1 && Math.abs(q.getWidth()-keys.getWidth()/10f)<=1 && Math.abs(p.getWidth()-q.getWidth())<=1,"at "+dp+" dp ten letters share the narrower row evenly");
                check(a.getLeft()>q.getLeft() && a.getLeft()<q.getRight() && a.getTop()>=q.getBottom()-1,"at "+dp+" dp the second row keeps its offset");
                check(q.getWidth()>=Math.round(26*density),"at "+dp+" dp a letter is still "+q.getWidth()/density+" dp wide");
            }
            // The other layouts have the same room beside the column: numbers, symbols, nine keys, and the chord keys.
            View chords=(View)get(service,"chords"),footer=(View)get(service,"chordFooter");
            for(String mode:new String[]{"numbers","symbols","nineKey","orthogonal","splitOrthogonal","qwerty"}) {
                boolean chord=mode.contains("rthogonal"); set(service,"numeric",mode.equals("numbers") || mode.equals("symbols")); set(service,"symbols",mode.equals("symbols"));
                set(service,"layout",mode.equals("numbers") || mode.equals("symbols")?"qwerty":mode); invoke(service,"rebuildKeys",new Class<?>[0]); invoke(service,"render",new Class<?>[0]);
                for(int dp:new int[]{393,360,320}) {
                    int width=Math.round(dp*density); layout(root,width); View surface=chord?chords:keys; String where=mode+" at "+dp+" dp: ";
                    check(shown(tools) && shown(surface) && shown(chord?keys:chords)==false && tools.getLeft()==0 && tools.getHeight()==container.getHeight(),where+"the column stands beside this layout too, as high as it");
                    check(surface.getLeft()==tools.getWidth()+Math.round(2*density) && surface.getLeft()+surface.getWidth()==container.getWidth() && surface.getHeight()==container.getHeight(),where+"the keys begin beside the column and end where they ended");
                    if(chord) { check(shown(footer) && footer.getLeft()==container.getLeft() && footer.getWidth()==container.getWidth(),where+"the row under the chord keys keeps the whole width"); continue; }
                    check(!shown(footer),where+"no chord row under ordinary keys");
                    java.util.List<View> cells=new java.util.ArrayList<>(); for(int i=0;i<keys.getChildCount();i++) if(keys.getChildAt(i).getVisibility()==View.VISIBLE) cells.add(keys.getChildAt(i));
                    int least=Integer.MAX_VALUE,most=0,narrow=Integer.MAX_VALUE; boolean inside=true,apart=true;
                    for(View cell:cells) {
                        least=Math.min(least,cell.getLeft()); most=Math.max(most,cell.getRight()); narrow=Math.min(narrow,cell.getWidth()); inside&=cell.getLeft()>=0 && cell.getRight()<=keys.getWidth()+1 && cell.getTop()>=0 && cell.getBottom()<=keys.getHeight()+1;
                        for(View other:cells) if(other!=cell && other.getTop()<cell.getBottom()-1 && cell.getTop()<other.getBottom()-1 && other.getLeft()<cell.getRight()-1 && cell.getLeft()<other.getRight()-1) apart=false;
                    }
                    check(cells.size()>=12 && inside && apart,where+"every key lies inside the narrower area, and none over another");
                    check(least<=Math.round(2*density) && most>=keys.getWidth()-Math.round(2*density),where+"the rows use the whole width that is left");
                    check(narrow>=Math.round(22*density),where+"the narrowest key is still "+narrow/density+" dp wide");
                }
            }
            keyNamed(keys,"p").performClick();
            });
            engineIdle(instrumentation);
            onMain(instrumentation,() -> {
            Fixture fixture=reference.get(); RimesInputMethodService service=fixture.service; View root=(View)get(service,"keyboard"); ViewGroup keys=(ViewGroup)get(service,"keys");
            check(engine.processed.equals(java.util.Arrays.asList((int)'q',(int)'p')),"the keys type their own letters at their whole width and beside the column");
            set(service,"snapshot",RimeEngine.Snapshot.EMPTY); set(service,"pending",0); invoke(service,"render",new Class<?>[0]);
            KeyboardEntryBar bar=(KeyboardEntryBar)get(service,"entries"); bar.button(KeyboardEntryBar.Entry.BUFFER).performClick();
            float density=context.getResources().getDisplayMetrics().density; int width=Math.round(360*density); layout(root,width);
            check(!fixture.buffer.isEnabled() && keys.getLeft()==0 && keys.getWidth()==width-root.getPaddingLeft()-root.getPaddingRight() && Math.abs(keyNamed(keys,"q").getWidth()-keys.getWidth()/10f)<=1,"without the Buffer the keys have their whole width back");
            set(service,"ready",false);
            });
        } finally { onMain(instrumentation,() -> { if(reference.get()!=null) reference.get().close(); }); engineIdle(instrumentation); }
    }

    /** The idle row with the real input view: the switch of the Buffer and its tools, 键盘 and the settings in their ribbon. 胶囊 and 信箱 need a shown keyboard and are checked with the devices. */
    private void entriesChooseWhere(Instrumentation instrumentation) throws Exception {
        AtomicReference<Fixture> reference=new AtomicReference<>(); RecordingEngine engine=new RecordingEngine("");
        try {
            onMain(instrumentation,() -> {
            Fixture fixture=new Fixture(false); reference.set(fixture); RimesInputMethodService service=fixture.service;
            set(service,"engine",engine); set(service,"session",1L); set(service,"ready",true);
            View root=service.onCreateInputView(); KeyboardEntryBar bar=(KeyboardEntryBar)get(service,"entries");
            KeyButton keyboard=bar.button(KeyboardEntryBar.Entry.KEYBOARD),bufferEntry=bar.button(KeyboardEntryBar.Entry.BUFFER),capsule=bar.button(KeyboardEntryBar.Entry.CAPSULE),mailbox=bar.button(KeyboardEntryBar.Entry.MAILBOX);
            View pet=root.findViewWithTag("keyboard.pet.candidate"),settings=root.findViewWithTag("keyboard.settings"),plugin=root.findViewWithTag("keyboard.plugin"),keys=(View)get(service,"keys"),lower=(View)get(service,"bufferBottom");
            KeyboardRibbon tools=(KeyboardRibbon)root.findViewWithTag("keyboard.tools"); View gear=root.findViewWithTag("keyboard.tools.settings"),toolButton=root.findViewWithTag("keyboard.buffer.tool");
            check(root.findViewWithTag("keyboard.inbox")==null && root.findViewWithTag("keyboard.action.inbox")==null && root.findViewWithTag("keyboard.action.send")==null,"the old 信箱 button and the two actions of the pet's panel are gone");
            check(root.findViewWithTag("keyboard.buffer.tools")==null && get(service,"toolRibbon")==tools,"the list of tools has left the Buffer's lower row");
            // The fixture starts with an open Buffer that holds a sentence. The column of tools starts folded away.
            check(shown(bar) && bufferEntry.isSelected() && keyboard.isSelected() && !capsule.isSelected() && !mailbox.isSelected() && !shown(pet) && !shown(tools) && shown(toolButton) && shown(keys),"an open Buffer fills its switch, and the place is 键盘; its tools are folded away behind their button");
            check("缓冲区工具：缓冲区".contentEquals(toolButton.getContentDescription()) && !toolButton.isSelected() && !fixture.settings.bufferToolsOpen(),"the button names the plain Buffer");
            toolButton.performClick(); check(shown(tools) && !shown(toolButton) && shown(keys) && fixture.settings.bufferToolsOpen(),"a tap unfolds the column beside the keys, hides the button, and is kept");
            tool(root,"collapse").performClick(); check(!shown(tools) && shown(toolButton) && !fixture.settings.bufferToolsOpen() && "收起工具栏".contentEquals(tool(root,"collapse").getContentDescription()),"the chevron folds it away again, and that is kept");
            invoke(service,"countKey",new Class<?>[0]); invoke(service,"render",new Class<?>[0]); check(!shown(tools),"typing never unfolds it");
            toolButton.performClick(); invoke(service,"countKey",new Class<?>[0]); invoke(service,"render",new Class<?>[0]); check(shown(tools),"and never folds it");
            check(tools.ids().equals(java.util.Arrays.asList("collapse","","translate","ask","polish","poem","art")) && tool(root,"").isSelected() && !tool(root,"translate").isSelected(),"the column holds the chevron, 缓冲区 and the tools in their order; 缓冲区 is the one in use");
            check("缓冲区".contentEquals(tool(root,"").getContentDescription()) && "缓冲区插件：翻译".contentEquals(tool(root,"translate").getContentDescription()) && gear.getContentDescription().length()>0,"every item of the column has words for TalkBack");
            bufferEntry.performClick();
            check(!fixture.buffer.isEnabled() && keyboard.isSelected() && !bufferEntry.isSelected() && !shown(settings) && shown(keys) && !shown(tools) && !shown(toolButton),"the switch turns the Buffer off: plain typing, and neither the column nor its button");
            keyboard.performClick();
            check(shown(settings) && !shown(keys) && keyboard.isSelected() && (Boolean)get(service,"appearanceOpen"),"键盘 once more opens the keyboard's settings over the keys");
            check(shown(root.findViewWithTag("keyboard.settings.item.pets")) && root.findViewWithTag("keyboard.settings.item.pets").isSelected() && !root.findViewWithTag("keyboard.settings.item.stats").isEnabled(),"the ribbon starts with the pets; no figures without the Buffer");
            KeyboardAppearancePanel pages=(KeyboardAppearancePanel)get(service,"appearancePanel");
            for(String page:new String[]{KeyboardAppearancePanel.KEYS,KeyboardAppearancePanel.MORE,KeyboardAppearancePanel.PETS}) {
                View item=root.findViewWithTag("keyboard.settings.item."+page); item.performClick();
                check(page.equals(pages.page()) && item.isSelected() && shown(settings),"the ribbon shows the page "+page);
            }
            check(shown(bar) && capsule.isEnabled() && mailbox.isEnabled(),"the entries stay above an open panel");
            keyboard.performClick(); check(!shown(settings) && shown(keys) && keyboard.isSelected() && !fixture.buffer.isEnabled(),"the selected entry closes its panel");
            keyboard.performLongClick(); check(shown(settings),"holding 键盘 opens the settings too");
            bufferEntry.performClick(); check(shown(settings) && fixture.buffer.isEnabled() && bufferEntry.isSelected() && keyboard.isSelected() && !shown(tools) && get(service,"activePlugin")==null,"the switch turns the Buffer on above the settings, and changes nothing below");
            keyboard.performClick(); check(!shown(settings) && shown(keys) && fixture.buffer.isEnabled() && bufferEntry.isSelected(),"键盘 closes the settings and leaves the Buffer as it is");
            // The column switches tools, and the last one is remembered, also by a keyboard that starts anew.
            check(shown(tools) && !shown(plugin),"the column is there as soon as the Buffer is over the keys");
            tool(root,"translate").performClick(); check("translate".equals(get(service,"activePlugin")) && tool(root,"translate").isSelected() && !tool(root,"").isSelected() && shown(keys) && shown(tools),"a tap picks a tool, leaves the keys and leaves the column unfolded");
            check("translate".equals(fixture.settings.bufferTool()),"the tool is kept for a keyboard that starts anew");
            tool(root,"translate").performClick(); check("translate".equals(get(service,"activePlugin")),"the tool in use stays when tapped again");
            bufferEntry.performClick(); check(!fixture.buffer.isEnabled() && get(service,"activePlugin")==null && !shown(tools) && shown(keys),"the switch puts the tool away with the Buffer, and the column with it");
            bufferEntry.performClick(); check(fixture.buffer.isEnabled() && "translate".equals(get(service,"activePlugin")) && tool(root,"translate").isSelected(),"the Buffer opens with the tool it was last used with");
            tool(root,"").performClick(); check(get(service,"activePlugin")==null && fixture.buffer.isEnabled() && tool(root,"").isSelected() && fixture.settings.bufferTool()==null,"缓冲区 in the column returns to the plain Buffer, and that is remembered too");
            bufferEntry.performClick(); bufferEntry.performLongClick(); check(fixture.buffer.isEnabled() && get(service,"activePlugin")==null && shown(plugin) && shown(tools) && gear.isSelected() && keyboard.isSelected(),"holding the switch turns the Buffer on and opens its settings");
            bufferEntry.performLongClick(); check(fixture.buffer.isEnabled() && shown(plugin),"held again, it stays on, with its settings");
            gear.performClick(); check(!shown(plugin) && shown(keys) && fixture.buffer.isEnabled(),"the gear closes them");
            fixture.preferences.edit().putString(KeyboardSettings.KEY_BUFFER_TOOL,"gone").apply(); bufferEntry.performClick(); bufferEntry.performClick();
            check(fixture.buffer.isEnabled() && get(service,"activePlugin")==null,"a remembered tool that is no longer in the list is not brought back");
            // Holding a tool opens its settings beside the same column; the gear opens and closes them.
            tool(root,"poem").performLongClick();
            check(shown(plugin) && shown(tools) && !shown(keys) && "poem".equals(get(service,"activePlugin")) && bufferEntry.isSelected() && gear.isSelected(),"holding a tool opens its settings, under 缓冲区 and beside the column");
            check(tool(root,"poem").isSelected() && !tool(root,"translate").isSelected(),"the column marks the tool whose settings are shown");
            check(!shown(shortcutBarOf((View)get(service,"pluginPanel"))),"the settings do not show the tools a second time");
            tool(root,"art").performClick(); check("art".equals(get(service,"activePlugin")) && shown(plugin) && tool(root,"art").isSelected(),"the column changes the tool whose settings are shown");
            gear.performClick(); check(!shown(plugin) && shown(keys) && "art".equals(get(service,"activePlugin")) && !gear.isSelected(),"the gear closes the settings and keeps the tool");
            gear.performClick(); check(shown(plugin) && gear.isSelected(),"and opens them again");
            keyboard.performClick(); check(!shown(plugin) && !shown(settings) && shown(keys) && "art".equals(get(service,"activePlugin")) && fixture.buffer.isEnabled(),"键盘 closes the settings and keeps the tool and the Buffer");
            gear.performClick(); bufferEntry.performClick(); check(!fixture.buffer.isEnabled() && !shown(plugin) && shown(keys) && !shown(tools),"switched off, the Buffer takes its settings away with it");
            bufferEntry.performClick(); check(fixture.buffer.isEnabled() && "art".equals(get(service,"activePlugin")) && shown(tools) && shown(keys),"and comes back with its tool and the unfolded column");
            // Folded away, the button shows the tool; held, it opens the tool's settings with the column beside them.
            tool(root,"collapse").performClick(); check(!shown(tools) && shown(toolButton) && toolButton.isSelected() && "缓冲区工具：画画".contentEquals(toolButton.getContentDescription()) && "art".equals(get(service,"activePlugin")),"folded away, the button shows the tool in use");
            toolButton.performLongClick(); check(shown(plugin) && shown(tools) && !shown(toolButton) && !fixture.settings.bufferToolsOpen(),"holding the button opens the tool's settings; the column stands beside them without being unfolded for good");
            gear.performClick(); check(!shown(plugin) && !shown(tools) && shown(toolButton) && shown(keys),"closing them leaves the keys their whole width");
            toolButton.performClick();
            keyboard.performLongClick(); check(shown(settings) && keyboard.isSelected() && fixture.buffer.isEnabled(),"the keyboard's settings open over an open Buffer");
            check(!shown(lower) && !shown(tools),"an open panel takes the room of the Buffer's lower row and of the column");
            keyboard.performClick(); check(!shown(settings) && fixture.buffer.isEnabled() && bufferEntry.isSelected() && shown(lower) && shown(tools),"and leave it open, with both, when they close");
            // Candidates take the row over, as before.
            set(service,"activePlugin",null); fixture.buffer.setEnabled(false);
            set(service,"snapshot",new RimeEngine.Snapshot(true,"ni","ni",2,"",new String[]{"你"},new String[]{"ni"},0,0,true)); invoke(service,"render",new Class<?>[0]);
            check(!shown(bar) && shown(pet),"while composing the row belongs to the candidates and the pet");
            set(service,"snapshot",RimeEngine.Snapshot.EMPTY); invoke(service,"render",new Class<?>[0]); check(shown(bar) && !shown(pet) && keyboard.isSelected(),"and the entries return with the idle row");
            // A field that may have no Buffer keeps 键盘 and its settings.
            fixture.buffer.beginTarget(false); set(service,"privateField",true); invoke(service,"render",new Class<?>[0]);
            check(shown(bar) && keyboard.isEnabled() && keyboard.isSelected() && !bufferEntry.isEnabled() && !capsule.isEnabled() && !mailbox.isEnabled(),"a private field offers 键盘 alone");
            keyboard.performClick(); check(shown(settings),"and its settings"); keyboard.performClick(); check(!shown(settings) && !fixture.buffer.isEnabled(),"which close again");
            set(service,"privateField",false); set(service,"ready",false);
            });
            engineIdle(instrumentation);
        } finally { onMain(instrumentation,() -> { if(reference.get()!=null) reference.get().close(); }); engineIdle(instrumentation); }
    }
    private static View tool(View root,String id) { return root.findViewWithTag("keyboard.tools.item."+id); }
    private static View keyNamed(ViewGroup surface,String name) { for(int i=0;i<surface.getChildCount();i++) if(name.contentEquals(String.valueOf(surface.getChildAt(i).getContentDescription()))) return surface.getChildAt(i); throw new AssertionError("no key "+name); }
    private static void layout(View root,int width) { for(int i=0;i<2;i++) { root.measure(View.MeasureSpec.makeMeasureSpec(width,View.MeasureSpec.EXACTLY),View.MeasureSpec.makeMeasureSpec(0,View.MeasureSpec.UNSPECIFIED)); root.layout(0,0,width,root.getMeasuredHeight()); } }
    private static boolean shown(View view) { for(View v=view;v!=null;v=v.getParent() instanceof View?(View)v.getParent():null) if(v.getVisibility()!=View.VISIBLE) return false; return view!=null; }
    private static View shortcutBarOf(View view) {
        if(view instanceof PluginShortcutBar) return view;
        if(view instanceof ViewGroup) for(int i=0;i<((ViewGroup)view).getChildCount();i++) { View found=shortcutBarOf(((ViewGroup)view).getChildAt(i)); if(found!=null) return found; }
        return null;
    }
    private static List<String> labels(ViewGroup keys) { List<String> all=new ArrayList<>(); for(int i=0;i<keys.getChildCount();i++) if(keys.getChildAt(i) instanceof KeyButton) all.add(String.valueOf(keys.getChildAt(i).getContentDescription())); return all; }
    private void ownLayout() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            KeyboardLayoutStore store=new KeyboardLayoutStore(fixture.pluginContext); set(fixture.service,"layoutStore",store);
            org.scholay.rimes.core.CustomKeyboardLayout layout=org.scholay.rimes.core.CustomKeyboardLayout.templates().get(1); layout.id="mine"; layout.rows.get(0).get(0).text="p"; layout.rows.get(0).get(9).text="q";
            store.save(layout); check(store.active()==null && store.load().active==null,"a saved draft does not reach the keyboard");
            layout.rows.get(0).get(0).text=""; boolean refused=false; try { store.apply(layout); } catch(IllegalArgumentException expected) { refused=true; } check(refused && store.load().active==null,"an incomplete layout is refused");
            layout.rows.get(0).get(0).text="p"; layout.rows.add(1,new ArrayList<>(layout.rows.get(0).subList(5,10))); layout.rows.get(0).subList(5,10).clear(); store.apply(layout); check(store.active().rows.get(0).get(0).text.equals("p"),"the applied copy is read back");
            // The service follows its own preferences, before any key was drawn.
            fixture.settings.useCustomLayout("first"); set(fixture.service,"ready",true); fixture.service.onCreateInputView();
            KeyboardSurface keys=(KeyboardSurface)get(fixture.service,"keys"); List<String> shown=labels(keys);
            check(shown.size()==33 && shown.get(0).equals("p") && shown.get(9).equals("q"),"the own layout is shown when the keyboard is first built");
            View surface=(View)get(fixture.service,"surfaceContainer"); int tall=surface.getLayoutParams().height; float density=context.getResources().getDisplayMetrics().density; boolean wide=context.getResources().getConfiguration().orientation==android.content.res.Configuration.ORIENTATION_LANDSCAPE;
            check(tall==Math.round(store.active().height(wide)*density) && (wide || tall>Math.round(org.scholay.rimes.core.KeyboardLayout.height(wide)*density)),"the first drawing already has the height of the own layout");
            View switcher=keys.getChildAt(28); boolean before=fixture.buffer.isEnabled(); fixture.buffer.clear(); switcher.performClick(); check(fixture.buffer.isEnabled()!=before,"its Buffer key switches the Buffer");
            set(fixture.service,"numeric",true); invoke(fixture.service,"rebuildKeys",new Class<?>[0]); check(labels(keys).get(0).equals("1"),"numbers keep their own page"); invoke(fixture.service,"render",new Class<?>[0]); check(surface.getLayoutParams().height==Math.round(org.scholay.rimes.core.KeyboardLayout.height(wide)*density),"the number page takes its own height at once"); set(fixture.service,"numeric",false);
            fixture.settings.setLayout("qwerty"); invoke(fixture.service,"rebuildKeys",new Class<?>[0]); check(labels(keys).get(0).equals("q"),"choosing the standard keys leaves the own layout at once");
            invoke(fixture.service,"render",new Class<?>[0]); fixture.settings.useCustomLayout("second"); check(surface.getLayoutParams().height==tall,"applying a layout sets its height in the same drawing"); invoke(fixture.service,"rebuildKeys",new Class<?>[0]); check(labels(keys).get(0).equals("p"),"it can be applied again");
            store.remove("mine"); check(store.load().layouts.isEmpty() && store.load().active==null && store.active()==null,"deleting the layout in use leaves nothing behind");
        }
    }
    /** The keyboard's own switch, whose settings changes the listener does not hear. */
    private void chosenLayoutLeavesOwn() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            KeyboardLayoutStore store=new KeyboardLayoutStore(fixture.pluginContext); set(fixture.service,"layoutStore",store);
            org.scholay.rimes.core.CustomKeyboardLayout layout=org.scholay.rimes.core.CustomKeyboardLayout.templates().get(1); layout.id="mine"; layout.rows.get(0).get(0).text="p"; layout.rows.get(0).get(9).text="q"; store.apply(layout);
            fixture.settings.useCustomLayout("first"); set(fixture.service,"ready",true); fixture.service.onCreateInputView(); KeyboardSurface keys=(KeyboardSurface)get(fixture.service,"keys"); Class<?>[] name={String.class};
            check(labels(keys).get(0).equals("p") && "qwerty".equals(get(fixture.service,"layout")),"the own layout is in use on the 26-key page");
            invoke(fixture.service,"chooseLayout",name,"qwerty"); check(fixture.settings.customLayoutRevision()==null && labels(keys).get(0).equals("q"),"choosing 26 keys leaves the own layout at once");
            store.apply(layout); fixture.settings.useCustomLayout("again"); check(labels(keys).get(0).equals("p"),"the own layout returns when it is applied");
            invoke(fixture.service,"chooseLayout",name,"nineKey"); invoke(fixture.service,"chooseLayout",name,"qwerty"); check(labels(keys).get(0).equals("q"),"nine keys and then 26 keys show the standard keys");
        }
    }
    private static java.io.File[] kept(Context context,String name) { return context.getFilesDir().listFiles((folder,file) -> file.startsWith(name+".unreadable-")); }
    private static String read(java.io.File file) throws Exception { return new String(java.nio.file.Files.readAllBytes(file.toPath()),java.nio.charset.StandardCharsets.UTF_8); }
    private static void put(java.io.File file,String value) throws Exception { java.nio.file.Files.write(file.toPath(),value.getBytes(java.nio.charset.StandardCharsets.UTF_8)); }
    private void unreadableFilesAreKept() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            Context files=fixture.pluginContext; String layouts="keyboard-layouts-v1.json",chords="chord-profiles-v1.json"; java.io.File saved=new java.io.File(files.getFilesDir(),layouts),maps=new java.io.File(files.getFilesDir(),chords);
            KeyboardLayoutStore store=new KeyboardLayoutStore(files); org.scholay.rimes.core.CustomKeyboardLayout layout=org.scholay.rimes.core.CustomKeyboardLayout.templates().get(0); store.save(layout); store.save(layout);
            check(kept(files,layouts).length==0,"an ordinary save keeps no copies");
            put(saved,"{broken"); check(store.load().layouts.isEmpty() && read(saved).equals("{broken"),"reading changes nothing"); store.save(layout);
            check(kept(files,layouts).length==1 && read(kept(files,layouts)[0]).equals("{broken") && store.load().layouts.size()==1,"an unreadable layout file is kept beside the new one");
            store.save(layout); check(kept(files,layouts).length==1,"it is kept once"); kept(files,layouts)[0].delete();
            String partly=read(saved).replaceFirst("\\[","[{\"id\":7},"); put(saved,partly); store.save(layout); check(kept(files,layouts).length==1 && read(kept(files,layouts)[0]).equals(partly),"a layout that is left out is not lost");
            ChordProfileStore profiles=new ChordProfileStore(files); org.scholay.rimes.core.ChordDraft draft=new org.scholay.rimes.core.ChordDraft(); draft.name="小方案"; draft.left="asd"; draft.right="jkl"; draft.mappings.add(new org.scholay.rimes.core.ChordDraft.Mapping("dl","zhuang",false));
            put(maps,"[]"); profiles.save(draft); check(kept(files,chords).length==1 && read(kept(files,chords)[0]).equals("[]") && profiles.load().size()==1,"an unreadable map file is kept beside the new one");
            put(maps,read(maps).replaceFirst("\\[","[{\"id\":\"damaged\"},")); check(profiles.profile(draft.id).id.equals(draft.id),"the chosen map is found beside a damaged one");
            check(profiles.profile("damaged")==org.scholay.rimes.core.ChordProfile.builtIn() && profiles.profile("absent")==org.scholay.rimes.core.ChordProfile.builtIn(),"a damaged or absent map falls back to the built-in one");
        }
    }
    private void continuationsFollowTheText() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            Class<?>[] commit={String.class,boolean.class}; fixture.expected().clear(); fixture.expected().add(9); set(fixture.service,"selection",9); set(fixture.service,"selectionStart",9);
            invoke(fixture.service,"committed",commit,"你好",false); check("你好".equals(get(fixture.service,"lastCommitted")),"a word begins a chain");
            fixture.service.onUpdateSelection(7,7,9,9,-1,-1); check("你好".equals(get(fixture.service,"lastCommitted")),"the caret of the own commit keeps the chain");
            fixture.service.onUpdateSelection(9,9,2,2,-1,-1); check(get(fixture.service,"lastCommitted")==null && ((List<?>)get(fixture.service,"associations")).isEmpty(),"moving the caret ends the chain");
            set(fixture.service,"selection",-1); set(fixture.service,"selectionStart",-1); invoke(fixture.service,"committed",commit,"你好",false);
            fixture.service.onUpdateSelection(2,2,4,4,-1,-1); check("你好".equals(get(fixture.service,"lastCommitted")),"an own commit from an unknown caret keeps the chain");
        }
        try(Fixture fixture=new Fixture(false)) {
            invoke(fixture.service,"committed",new Class<?>[]{String.class,boolean.class},"你好",false); fixture.clear(); check(get(fixture.service,"lastCommitted")==null,"clearing the Buffer ends the chain");
        }
    }
    /** Marks that only own layouts and the symbol page offer confirm the word like the common ones. */
    private void marksConfirmTheCandidate(Instrumentation instrumentation) throws Exception {
        for(String mark:new String[]{"，","《","》","·","—","～"}) {
            AtomicReference<Fixture> reference=new AtomicReference<>(); RecordingEngine engine=new RecordingEngine("ni"); engine.current=new RimeEngine.Snapshot(true,"ni","ni",2,"",new String[]{"你"},new String[]{"ni"},0,0,true); engine.chosen="你";
            try {
                onMain(instrumentation,() -> {
                    Fixture fixture=new Fixture(false); reference.set(fixture); fixture.buffer.clear(); set(fixture.service,"engine",engine); set(fixture.service,"session",1L); set(fixture.service,"ready",true); set(fixture.service,"snapshot",engine.current);
                    List<org.scholay.rimes.core.KeyboardLayout.Key> keys=new ArrayList<>(); for(org.scholay.rimes.core.KeyboardLayout.Mode page:new org.scholay.rimes.core.KeyboardLayout.Mode[]{org.scholay.rimes.core.KeyboardLayout.Mode.NUMERIC,org.scholay.rimes.core.KeyboardLayout.Mode.SYMBOLS}) keys.addAll(org.scholay.rimes.core.KeyboardLayout.keys(392,false,page,true));
                    ((KeyboardSurface.Handler)get(fixture.service,"keyHandler")).press(keys.stream().filter(k -> k.text.equals(mark)).findFirst().get());
                });
                engineIdle(instrumentation); onMain(instrumentation,() -> check(reference.get().buffer.text().equals("你"+mark),"a mark confirms the candidate first: "+mark));
            } finally { onMain(instrumentation,() -> { if(reference.get()!=null) reference.get().close(); }); engineIdle(instrumentation); }
        }
    }
    /** Pictures of the previous pet that are read only after the next one was chosen. */
    private void latePicturesKeepTheNextPet(Instrumentation instrumentation) throws Exception {
        java.lang.reflect.Field field=PetClip.class.getDeclaredField("CACHE"); field.setAccessible(true); java.util.Map<?,?> cache=(java.util.Map<?,?>)field.get(null); synchronized(cache) { cache.clear(); }
        AtomicReference<PetDrawable> pet=new AtomicReference<>(); String next=java.util.Arrays.stream(KeyboardTheme.ALL).filter(theme -> !PetClip.moves(theme.id)).findFirst().get().id;
        onMain(instrumentation,() -> {
            KeyButton button=new KeyButton(context); pet.set(new PetDrawable(context));
            KeyboardPetButton.act(button,KeyboardTheme.named("rhino"),pet.get(),PetDrawable.State.IDLE); KeyboardPetButton.act(button,KeyboardTheme.named(next),pet.get(),PetDrawable.State.READY);
        });
        long end=android.os.SystemClock.uptimeMillis()+20000; boolean read=false; while(!read && android.os.SystemClock.uptimeMillis()<end) { synchronized(cache) { read=cache.containsKey("rhino"); } if(!read) Thread.sleep(20); }
        check(read,"the pictures of the previous pet arrive"); Thread.sleep(100); instrumentation.waitForIdleSync();
        onMain(instrumentation,() -> check(pet.get().shows(next) && !pet.get().ready() && pet.get().state()==PetDrawable.State.READY,"late pictures do not bring the previous pet back"));
    }
    private void pluginChoices() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            check(fixture.settings.petRotation().size()==KeyboardTheme.ALL.length,"every pet takes turns until someone chooses");
            for(KeyboardTheme theme:KeyboardTheme.ALL) if(!theme.id.equals("rhino") && !theme.id.equals("puppy")) fixture.settings.rotatePet(theme.id,false);
            check(KeyboardTheme.next("rhino",fixture.settings.petRotation()).id.equals("puppy") && KeyboardTheme.next("puppy",fixture.settings.petRotation()).id.equals("rhino") && KeyboardTheme.next("apple",fixture.settings.petRotation()).id.equals("rhino"),"only the chosen pets take turns");
            fixture.settings.rotatePet("puppy",false); check(!fixture.settings.rotatePet("rhino",false) && fixture.settings.petRotation().size()==1,"one pet always stays");
            PluginSession session=new PluginSession(); session.select("poem"); check(session.update(session.start(fixture.buffer),fixture.buffer,"诗",true),"a result arrives"); PluginSession.Snapshot written=session.snapshot(fixture.buffer);
            set(fixture.service,"activePlugin","poem"); check((Boolean)invoke(fixture.service,"aiWrote",new Class<?>[]{PluginSession.Snapshot.class},written),"what an AI plug-in wrote is marked");
            set(fixture.service,"activePlugin","translate"); check(!(Boolean)invoke(fixture.service,"aiWrote",new Class<?>[]{PluginSession.Snapshot.class},written),"the bundled dictionary is not an AI");
            for(KeyboardTheme theme:KeyboardTheme.ALL) for(String movement:PetClip.movements(theme.id)) check(PetClip.read(context,movement).pictures.size()>=7,"every moving pet is in the package");
        }
    }
    private void ownChordMap() throws Exception {
        org.scholay.rimes.core.ChordDraft draft=new org.scholay.rimes.core.ChordDraft(); draft.name="小方案"; draft.left="asd"; draft.right="jkl"; draft.mappings.add(new org.scholay.rimes.core.ChordDraft.Mapping("dl","zhuang",false));
        ChordProfileStore store=new ChordProfileStore(context); String mine=draft.id;
        try(Fixture fixture=new Fixture(false)) {
            store.save(draft); fixture.settings.setSchema("isaac2026"); set(fixture.service,"schema","isaac2026"); set(fixture.service,"layout","orthogonal"); fixture.service.onCreateInputView();
            ChordSurface surface=(ChordSurface)get(fixture.service,"chords"); check(surface.getChildCount()==30 && "rimes_ziranma".equals(invoke(fixture.service,"effectiveSchema",new Class<?>[0])),"the built-in chords use Natural Code");
            KeyButton erase=surface.utilityButton(ChordLayout.Action.DELETE);
            fixture.settings.useChordProfile(mine); check(surface.getChildCount()==8 && surface.profile().id.equals(mine),"choosing an own map changes the keys at once");
            check(surface.utilityButton(ChordLayout.Action.DELETE)!=erase,"the new delete key replaces the old one");
            check(((OfficialPluginStore)get(fixture.service,"officialPlugins")).enabled("chord")=="rimes_pinyin".equals(invoke(fixture.service,"effectiveSchema",new Class<?>[0])),"a full Pinyin map uses the Pinyin engine");
            fixture.service.onCreateInputView(); surface=(ChordSurface)get(fixture.service,"chords"); check(surface.getChildCount()==8,"a keyboard started with an own map shows it");
            store.remove(mine); fixture.settings.useChordProfile(mine); check(surface.profile()==org.scholay.rimes.core.ChordProfile.builtIn() && surface.getChildCount()==30,"a deleted map falls back to the built-in one");
        } finally { store.remove(mine); }
    }
    private void privateFieldsLeaveNoTrace() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            set(fixture.service,"ready",true); fixture.service.onCreateInputView();
            check((Boolean)invoke(fixture.service,"countsTyping",new Class<?>[0]),"typing is counted in an ordinary Buffer");
            set(fixture.service,"privateField",true); check(!(Boolean)invoke(fixture.service,"countsTyping",new Class<?>[0]),"typing is not counted in private fields");
            int changes=(Integer)get(fixture.service,"associationChanges"); invoke(fixture.service,"committed",new Class<?>[]{String.class,boolean.class},"你好",true); invoke(fixture.service,"committed",new Class<?>[]{String.class,boolean.class},"世界",true);
            check((Integer)get(fixture.service,"associationChanges")==changes,"private fields teach no word continuations");
        }
    }

    private void nineKeyCompositionProjection() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            fixture.buffer.setEnabled(false); set(fixture.service,"layout","nineKey"); set(fixture.service,"schema","rimes_pinyin");
            set(fixture.service,"ready",true);
            RimeEngine.Snapshot digits=new RimeEngine.Snapshot(true,"64426","64 426",5,"",new String[]{"你好"},new String[]{"ni hao"},0,0,true);
            set(fixture.service,"snapshot",digits);
            invoke(fixture.service,"updateComposition",new Class<?>[0]);
            check(fixture.connection.compositions==1 && "ni'hao".equals(fixture.connection.lastComposition),"real updateComposition presents the nine-key candidate reading");
            check(fixture.selection()==7+"ni'hao".length() && fixture.expectations().get(fixture.expectations().size()-1)==13,"nine-key composing selection follows displayed UTF16 length rather than five raw digits");
            check(get(fixture.service,"snapshot")==digits && "64426".equals(digits.raw) && "64 426".equals(digits.preedit),"presentation leaves immutable engine raw code and preedit unchanged");
            int expectations=fixture.expectations().size(); invoke(fixture.service,"updateComposition",new Class<?>[0]);
            check(fixture.connection.compositions==1 && fixture.expectations().size()==expectations,"identical nine-key presentation avoids duplicate host composing calls");
            fixture.buffer.setEnabled(true); invoke(fixture.service,"updateComposition",new Class<?>[0]);
            check(fixture.connection.compositions==1 && SOURCE.equals(fixture.buffer.text()),"Buffer composition neither touches host nor appends unconfirmed code");
            fixture.buffer.setEnabled(false); set(fixture.service,"directOnly",true); invoke(fixture.service,"updateComposition",new Class<?>[0]);
            check(fixture.connection.compositions==1,"direct and protected fields do not receive Chinese preedit");
            set(fixture.service,"directOnly",false); set(fixture.service,"hostComposing",false); set(fixture.service,"selection",7); set(fixture.service,"selectionStart",7);
            set(fixture.service,"snapshot",new RimeEngine.Snapshot(true,"x","😀",1,"",new String[0],new String[0],0,0,true));
            invoke(fixture.service,"updateComposition",new Class<?>[0]);
            check("😀".equals(fixture.connection.lastComposition) && fixture.selection()==9,"preedit fallback uses supplementary character UTF16 length");
            check(fixture.connection.attempts==0,"presentation alone never commits host text");
            set(fixture.service,"ready",false);
        }
    }

    /**
     * Hosts such as the Douyin live-room chat box publish TYPE_NULL for their own editor while
     * still accepting committed text. The language control must stay usable there; numeric and
     * password fields remain literal-only.
     */
    private void editorClassPolicy() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            check(policy(fixture,InputType.TYPE_CLASS_TEXT,false,false),"ordinary text editor keeps Chinese");
            check(policy(fixture,InputType.TYPE_NULL,false,true),"TYPE_NULL live-chat editor keeps Chinese");
            check(policy(fixture,InputType.TYPE_CLASS_NUMBER,true,true),"numeric editor stays literal");
            check(policy(fixture,InputType.TYPE_CLASS_PHONE,true,true),"phone editor stays literal");
            check(policy(fixture,InputType.TYPE_CLASS_DATETIME,true,true),"date/time editor stays literal");
            check(policy(fixture,InputType.TYPE_CLASS_NUMBER|InputType.TYPE_NUMBER_VARIATION_PASSWORD,true,true),"numeric password editor stays literal");
            check(policy(fixture,InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_PASSWORD,true,true),"password editor stays literal");
            check(policy(fixture,InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD,true,true),"visible password editor stays literal");
            check(policy(fixture,InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_WEB_PASSWORD,true,true),"web password editor stays literal");
        }
    }
    private boolean policy(Fixture fixture,int inputType,boolean direct,boolean privateField) throws Exception {
        EditorInfo info=new EditorInfo(); info.inputType=inputType;
        invoke(fixture.service,"configure",new Class<?>[]{EditorInfo.class},info);
        boolean actualDirect=(Boolean)get(fixture.service,"directOnly"),actualPrivate=(Boolean)get(fixture.service,"privateField");
        KeyboardSurface.Handler handler=(KeyboardSurface.Handler)get(fixture.service,"keyHandler");
        KeyboardLayout.Key language=null;
        for(KeyboardLayout.Key key:KeyboardLayout.keys(360,false,KeyboardLayout.Mode.QWERTY))
            if(key.action==KeyboardLayout.Action.LANGUAGE) language=key;
        check(language!=null && handler.enabled(language)==!actualDirect,"language toggle follows the editor class");
        return actualDirect==direct && actualPrivate==privateField;
    }

    /** The old operation is still queued when clear revokes its lease; it must not execute. */
    private void clearQueuedEngineWork(Instrumentation instrumentation) throws Exception {
        AtomicReference<Fixture> reference=new AtomicReference<>(); RecordingEngine engine=new RecordingEngine("");
        engine.plan('a',new RimeEngine.Snapshot(true,"","",0,"旧😀",new String[0],new String[0],0,0,true));
        CountDownLatch started=new CountDownLatch(1),release=new CountDownLatch(1);
        Future<?> barrier=EngineWorker.QUEUE.submit(() -> { started.countDown(); try { if(!release.await(10,TimeUnit.SECONDS)) throw new AssertionError("queue fixture release timed out"); } catch(InterruptedException error) { Thread.currentThread().interrupt(); throw new AssertionError(error); } });
        try {
            check(started.await(10,TimeUnit.SECONDS),"real serial worker reaches controlled queue barrier");
            onMain(instrumentation,() -> {
                Fixture fixture=new Fixture(false); reference.set(fixture);
                set(fixture.service,"engine",engine); set(fixture.service,"session",1L); set(fixture.service,"ready",true);
                invoke(fixture.service,"type",new Class<?>[]{String.class},"a");
                check((Integer)get(fixture.service,"pending")==1,"actual old key is queued before clear");
                fixture.clear();
                check((Integer)get(fixture.service,"pending")==0 && fixture.buffer.text().isEmpty(),"clear retires queued count and source immediately");
            });
            release.countDown(); barrier.get(10,TimeUnit.SECONDS); engineIdle(instrumentation);
            onMain(instrumentation,() -> {
                Fixture fixture=reference.get();
                check(engine.keys.get()==0 && engine.snapshots.get()==0,"clear revokes queued engine work before it could process or learn the old key");
                check(engine.creates.get()==1 && engine.destroyed.get()==1 && engine.selections.get()==1,"clear resets the fake session on the actual serial worker exactly once");
                check(fixture.buffer.text().isEmpty() && fixture.connection.attempts==0 && fixture.retained().isEmpty(),"released old key cannot restore source, host text or retained output");
                check((Integer)get(fixture.service,"pending")==0 && get(fixture.service,"snapshot")==RimeEngine.Snapshot.EMPTY,"stale work cannot recreate pending or composition");
            });
        } finally { release.countDown(); onMain(instrumentation,() -> { if(reference.get()!=null) reference.get().close(); }); engineIdle(instrumentation); }
    }

    /** An engine commit has executed, but its production main callback is delayed until after clear. */
    private void clearPostedEngineResult(Instrumentation instrumentation) throws Exception {
        AtomicReference<Fixture> reference=new AtomicReference<>(); RecordingEngine engine=new RecordingEngine("");
        engine.plan('a',new RimeEngine.Snapshot(true,"","",0,"旧😀",new String[0],new String[0],0,0,true));
        onMain(instrumentation,() -> {
            Fixture fixture=new Fixture(false); reference.set(fixture); fixture.holding=new HoldingHandler(); set(fixture.service,"main",fixture.holding);
            set(fixture.service,"engine",engine); set(fixture.service,"session",1L); set(fixture.service,"ready",true);
            invoke(fixture.service,"type",new Class<?>[]{String.class},"a");
        });
        try {
            engineIdle(instrumentation);
            onMain(instrumentation,() -> {
                Fixture fixture=reference.get();
                check(engine.keys.get()==1 && !fixture.holding.callbacks.isEmpty() && (Integer)get(fixture.service,"pending")==1,"old engine result really executes and posts before clear");
                fixture.clear(); fixture.buffer.appendCommittedBlock("新😀"); fixture.holding.replay();
                check("新😀".equals(fixture.buffer.text()) && fixture.retained().isEmpty(),"already-posted old commit cannot append to or retain against the fresh draft");
                check((Integer)get(fixture.service,"pending")==0 && get(fixture.service,"snapshot")==RimeEngine.Snapshot.EMPTY,"stale posted callback cannot underflow pending or restore candidates");
                check(fixture.connection.attempts==0 && fixture.selection()==7,"clear and stale engine callback leave host untouched");
            });
            engineIdle(instrumentation);
        } finally { onMain(instrumentation,() -> { if(reference.get()!=null) reference.get().close(); }); engineIdle(instrumentation); }
    }

    private void clearRunningPlugin(Instrumentation instrumentation) throws Exception {
        AtomicReference<Fixture> reference=new AtomicReference<>();
        onMain(instrumentation,() -> {
            Fixture fixture=new Fixture(false); reference.set(fixture); fixture.holding=new HoldingHandler(); set(fixture.service,"main",fixture.holding);
            set(fixture.service,"activePlugin","ask"); fixture.plugins.select("ask"); invoke(fixture.service,"runPlugin",new Class<?>[0]);
            check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.RUNNING && get(fixture.service,"pluginJob")!=null,"real local Mock starts before source clear");
        });
        try {
            AtomicInteger held=new AtomicInteger(); long deadline=SystemClock.elapsedRealtime()+15000;
            do { onMain(instrumentation,() -> held.set(reference.get().holding.callbacks.size())); if(held.get()>0) break; SystemClock.sleep(20); } while(SystemClock.elapsedRealtime()<deadline);
            check(held.get()>0,"real Mock posts a service callback before clear within the bound");
            onMain(instrumentation,() -> {
                Fixture fixture=reference.get(); BufferPluginExecutor.Job job=(BufferPluginExecutor.Job)get(fixture.service,"pluginJob");
                fixture.clear(); Field token=job.getClass().getDeclaredField("cancellation"); token.setAccessible(true);
                check(((PluginCancellation)token.get(job)).isCancelled() && get(fixture.service,"pluginJob")==null,"clear cancels and detaches the actual running Job");
                check(fixture.buffer.isEnabled() && "ask".equals(get(fixture.service,"activePlugin")),"clear keeps Buffer and selected AI mode");
                fixture.buffer.appendCommittedBlock("下一稿😀"); fixture.holding.replay();
                check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.IDLE && fixture.plugins.snapshot(fixture.buffer).output.isEmpty(),"late real plugin callbacks cannot restore cleared output");
                fixture.send(true);
                check("下一稿😀".equals(fixture.buffer.text()) && fixture.connection.attempts==0,"old plugin send cannot consume or commit a later source draft");
            });
        } finally { onMain(instrumentation,() -> { if(reference.get()!=null) reference.get().close(); }); }
    }

    private void pendingDeleteRemainsOrdered(Instrumentation instrumentation) throws Exception {
        AtomicReference<Fixture> reference=new AtomicReference<>(); RecordingEngine engine=new RecordingEngine("");
        engine.plan('n',new RimeEngine.Snapshot(true,"n","n",1,"",new String[]{"你"},new String[]{"ni"},0,0,true)); engine.plan(0xff08,RimeEngine.Snapshot.EMPTY);
        CountDownLatch started=new CountDownLatch(1),release=new CountDownLatch(1);
        Future<?> barrier=EngineWorker.QUEUE.submit(() -> {
            started.countDown();
            try { if(!release.await(10,TimeUnit.SECONDS)) throw new AssertionError("ordered delete worker release timed out"); }
            catch(InterruptedException error) { Thread.currentThread().interrupt(); throw new AssertionError(error); }
        });
        try {
            check(started.await(10,TimeUnit.SECONDS),"ordered delete fixture actually blocks the serial worker");
            onMain(instrumentation,() -> {
                Fixture fixture=new Fixture(false); reference.set(fixture);
                set(fixture.service,"engine",engine); set(fixture.service,"session",1L); set(fixture.service,"ready",true);
                check((Boolean)invoke(fixture.service,"canRepeatDelete",new Class<?>[0]),"idle live target permits a held delete");
                invoke(fixture.service,"type",new Class<?>[]{String.class},"n");
                check((Integer)get(fixture.service,"pending")==1 && !((RimeEngine.Snapshot)get(fixture.service,"snapshot")).composing(),"preceding key is pending while main snapshot is still idle");
                check(!(Boolean)invoke(fixture.service,"canRepeatDelete",new Class<?>[0]),"real service suppresses held repeats while a preceding key is pending");
                invoke(fixture.service,"delete",new Class<?>[0]);
                check((Integer)get(fixture.service,"pending")==2 && SOURCE.equals(fixture.buffer.text()),"ordinary pending Delete still queues behind unseen composition instead of deleting the Buffer");
            });
            SystemClock.sleep(DeleteRepeatTouch.REPEAT_MILLIS*4);
            onMain(instrumentation,() -> {
                Fixture fixture=reference.get();
                check(engine.processed.isEmpty() && (Integer)get(fixture.service,"pending")==2,
                        "controlled blockage leaves exactly the preceding key and one ordinary Delete queued");
                check(!(Boolean)invoke(fixture.service,"canRepeatDelete",new Class<?>[0]),"repeat availability remains false across actual timer intervals while blocked");
            });
            release.countDown(); barrier.get(10,TimeUnit.SECONDS);
            engineIdle(instrumentation);
            onMain(instrumentation,() -> {
                Fixture fixture=reference.get();
                check(engine.processed.size()==2 && engine.processed.get(0)=='n' && engine.processed.get(1)==0xff08,"real serial worker processes the composing key before Backspace");
                check(SOURCE.equals(fixture.buffer.text()) && fixture.connection.attempts==0 && fixture.connection.deletions==0,"queued Backspace edits composition without consuming confirmed source or host");
                check((Integer)get(fixture.service,"pending")==0 && !((RimeEngine.Snapshot)get(fixture.service,"snapshot")).composing(),"ordered completion returns to idle without stale pending state");
                check((Boolean)invoke(fixture.service,"canRepeatDelete",new Class<?>[0]),"completion reopens held-delete availability without changing ordinary order");
            });
        } finally { release.countDown(); onMain(instrumentation,() -> { if(reference.get()!=null) reference.get().close(); }); engineIdle(instrumentation); }
    }

    private void repeatDeleteAuthorization() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            check((Boolean)invoke(fixture.service,"canRepeatDelete",new Class<?>[0]),"valid idle target permits repeat generation");
            char[] full=new char[BufferSession.MAX_CHARACTERS]; java.util.Arrays.fill(full,'x');
            fixture.buffer.clear(); fixture.buffer.appendCommittedBlock(new String(full));
            invoke(fixture.service,"type",new Class<?>[]{String.class},"保留😀");
            check(!fixture.retained().isEmpty() && !(Boolean)invoke(fixture.service,"canRepeatDelete",new Class<?>[0]),
                    "an actual capacity-retained result pauses repeats instead of repeatedly retrying delivery");
            invoke(fixture.service,"delete",new Class<?>[0]);
            check("保留😀".equals(fixture.buffer.text()) && fixture.retained().isEmpty()
                    && (Boolean)invoke(fixture.service,"canRepeatDelete",new Class<?>[0]),
                    "ordinary Delete still frees a block and retries the retained result once");
            set(fixture.service,"target",null);
            check(!(Boolean)invoke(fixture.service,"canRepeatDelete",new Class<?>[0]),"missing target forbids repeat generation");
            set(fixture.service,"target",fixture.connection); fixture.bind(new Connection(context));
            check(!(Boolean)invoke(fixture.service,"canRepeatDelete",new Class<?>[0]),"framework binding mismatch forbids repeat generation");
            check(fixture.connection.attempts==0,"availability checks never insert into a retired connection");
        }
    }

    private void ordinaryShiftDelivery() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            fixture.buffer.clear();
            KeyboardSurface.Handler handler=(KeyboardSurface.Handler)get(fixture.service,"keyHandler");
            java.util.List<org.scholay.rimes.core.KeyboardLayout.Key> keys=org.scholay.rimes.core.KeyboardLayout.keys(
                    392,false,org.scholay.rimes.core.KeyboardLayout.Mode.QWERTY);
            org.scholay.rimes.core.KeyboardLayout.Key shift=keys.stream().filter(k -> k.action==org.scholay.rimes.core.KeyboardLayout.Action.SHIFT).findFirst().get();
            java.util.function.Consumer<String> type=text -> handler.press(keys.stream().filter(k -> k.text.equals(text)).findFirst().get());
            handler.press(shift); type.accept("a"); type.accept("b");
            check("Ab".equals(fixture.buffer.text()),"one-shot Shift delivers only the next uppercase letter");
            check(!handler.selected(shift) && !handler.shiftLocked(),"one-shot state clears after delivery");
            handler.press(shift); handler.press(shift); type.accept("c"); type.accept("d");
            check("AbCD".equals(fixture.buffer.text()) && handler.shiftLocked(),"double-tap locks real service output");
            handler.press(shift); type.accept("e"); handler.holdShift(); type.accept("f"); type.accept("g");
            check("AbCDeFG".equals(fixture.buffer.text()),"tap unlocks and hold locks service output");
            invoke(fixture.service,"toggleLanguage",new Class<?>[0]);
            check(!handler.selected(shift) && !handler.shiftLocked(),"language change clears capital lock");
        }
    }

    private final class Fixture implements AutoCloseable {
        final RimesInputMethodService service=new RimesInputMethodService();
        final InputMethodService.InputMethodImpl input;
        final BufferSession buffer;
        final PluginSession plugins;
        final MemoryPreferences preferences=new MemoryPreferences();
        final KeyboardSettings settings=new KeyboardSettings(preferences);
        final PluginTestContext pluginContext;
        final OfficialPluginStore officialPlugins;
        final BufferPluginExecutor executor;
        final Connection connection=new Connection(context);
        PluginSession.Request preparedRequest;
        HoldingHandler holding;
        Fixture(boolean plugin) throws Exception {
            pluginContext=new PluginTestContext(context,true);
            officialPlugins=new OfficialPluginStore(pluginContext); executor=new BufferPluginExecutor(pluginContext);
            set(service,"officialPlugins",officialPlugins);
            Method attach=ContextWrapper.class.getDeclaredMethod("attachBaseContext",Context.class);
            attach.setAccessible(true); attach.invoke(service,context);
            input=(InputMethodService.InputMethodImpl)service.onCreateInputMethodInterface();
            bind(connection);
            check(service.getCurrentInputConnection()==connection,"public framework bind installs the exact fake connection");
            set(service,"target",connection); set(service,"selection",7); set(service,"selectionStart",7);
            set(service,"preferences",preferences); set(service,"settings",settings); set(service,"assistants",new AssistantSettings(preferences)); set(service,"pluginExecutor",executor);
            set(service,"schemeStore",new RimeSchemeStore(new java.io.File(pluginContext.getFilesDir(),"scheme-library")));
            set(service,"cometSettings",new OpenAiSettings(preferences));
            preferences.registerOnSharedPreferenceChangeListener((SharedPreferences.OnSharedPreferenceChangeListener)get(service,"preferenceListener"));
            invoke(service,"restoreSettings",new Class<?>[0]);
            // No UI is created. A real idle ChordSurface satisfies the ordinary send policy gate.
            set(service,"chords",new ChordSurface(context,new ChordSurface.Handler() {
                public void onChord(String code) {}
                public void onKey(String text) {}
                public void onPreview(ChordGesture.Preview preview) {}
                public void onControl(ChordLayout.Action action) {}
                public String label(ChordLayout.Action action) { return ""; }
                public String description(ChordLayout.Action action) { return ""; }
            }));
            buffer=(BufferSession)get(service,"buffer"); plugins=(PluginSession)get(service,"pluginSession");
            buffer.beginTarget(true); buffer.setEnabled(true); buffer.appendCommittedBlock(SOURCE);
            expected().add(3);
            if(plugin) preparedRequest=prepare("translate",OUTPUT);
        }
        PluginSession.Request prepare(String plugin,String output) throws Exception {
            set(service,"activePlugin",plugin); plugins.select(plugin);
            set(service,"pluginResultAuthorization",officialPlugins.grant(plugin));
            PluginSession.Request request=plugins.start(buffer);
            check(request!=null && plugins.update(request,buffer,output,true),"real model prepares a completed captured-source result");
            return request;
        }
        void bind(Connection target) { input.bindInput(new InputBinding(target,new Binder(),Process.myUid(),Process.myPid())); }
        void send(boolean all) throws Exception { invoke(service,"insertNow",new Class<?>[]{boolean.class},all); }
        void clear() throws Exception { invoke(service,"clearBuffer",new Class<?>[0]); }
        InputEpoch epoch() throws Exception { return (InputEpoch)get(service,"epoch"); }
        @SuppressWarnings("unchecked") ArrayDeque<?> retained() throws Exception { return (ArrayDeque<?>)get(service,"retainedResults"); }
        int selection() throws Exception { return (Integer)get(service,"selection"); }
        int selectionStart() throws Exception { return (Integer)get(service,"selectionStart"); }
        @SuppressWarnings("unchecked") ArrayDeque<Integer> expected() throws Exception { return (ArrayDeque<Integer>)get(service,"expectedSelections"); }
        List<Integer> expectations() throws Exception { return new ArrayList<>(expected()); }
        @Override public void close() throws Exception {
            executor.close(); preferences.unregisterOnSharedPreferenceChangeListener((SharedPreferences.OnSharedPreferenceChangeListener)get(service,"preferenceListener"));
            ((Handler)get(service,"main")).removeCallbacksAndMessages(null);
            if(holding!=null) holding.callbacks.clear();
            input.unbindInput(); pluginContext.close();
        }
    }
    private void pluginAuthorizationPolicy() throws Exception {
        try(Fixture fixture=new Fixture(true)) {
            OfficialPluginStore.Entry entry=fixture.officialPlugins.entry("translate");
            fixture.officialPlugins.setEnabled(entry,false);
            fixture.officialPlugins.setEnabled(entry,true);
            fixture.send(true);
            check(fixture.connection.attempts==0,"disable and reenable cannot deliver a completed result under the old grant");
            check(SOURCE.equals(fixture.buffer.text()),"plugin revocation preserves Buffer source");
            fixture.prepare("translate",OUTPUT); fixture.send(true);
            check(fixture.connection.attempts==1,"fresh generation under current grant reaches the host");
        }
    }
    private void remoteConfigurationPolicy() throws Exception {
        try(Fixture fixture=new Fixture(false)) {
            fixture.settings.setAiMockEnabled(false);
            fixture.preferences.edit().putString(OpenAiSettings.KEY,"{\"enabled\":true,\"translation\":true,\"model\":\"deepseek-v4-flash\"}").apply();
            PluginSession.Request old=fixture.prepare("ask",OUTPUT);
            check((Boolean)invoke(fixture.service,"pluginAllowed",new Class<?>[0]),"online AI works independently of demo toggle");
            fixture.preferences.edit().putString(OpenAiSettings.KEY,"{\"enabled\":true,\"translation\":true,\"model\":\"changed-model\"}").apply();
            check(fixture.plugins.snapshot(fixture.buffer).status==PluginSession.Status.IDLE,"provider setting change revokes completed output");
            check(!fixture.plugins.update(old,fixture.buffer,OUTPUT,true),"old provider callback cannot restore revoked result");
            check(SOURCE.equals(fixture.buffer.text()),"provider setting change retains source");
            fixture.prepare("ask",OUTPUT);
            fixture.preferences.edit().remove(OpenAiSettings.KEY).apply();
            fixture.send(true);
            check(fixture.connection.attempts==0,"disable blocks stale online delivery");
            check(!(Boolean)invoke(fixture.service,"pluginAllowed",new Class<?>[0]),"disabled remote and mock deny AI");
        }
    }

    /** Main-Looper messages are genuinely dispatched, but their app callbacks await explicit replay. */
    private static final class HoldingHandler extends Handler {
        final ArrayDeque<Runnable> callbacks=new ArrayDeque<>();
        HoldingHandler() { super(Looper.getMainLooper()); }
        @Override public void dispatchMessage(Message message) {
            Runnable callback=message.getCallback();
            if(callback==null) super.dispatchMessage(message); else callbacks.add(callback);
        }
        void replay() { while(!callbacks.isEmpty()) callbacks.remove().run(); }
    }

    private static final class RecordingEngine implements RimeEngine {
        final AtomicInteger snapshots=new AtomicInteger(),clears=new AtomicInteger(),selections=new AtomicInteger();
        final AtomicInteger creates=new AtomicInteger(),destroyed=new AtomicInteger(),keys=new AtomicInteger();
        final AtomicInteger initializations=new AtomicInteger();
        boolean allowInitialize;
        final List<Integer> processed=new ArrayList<>();
        final ArrayDeque<Integer> plannedKeys=new ArrayDeque<>();
        final ArrayDeque<Snapshot> plannedResults=new ArrayDeque<>();
        volatile Snapshot current;
        volatile String selected="";
        String rejectedSchema,chosen;
        RecordingEngine(String raw) { current=new Snapshot(true,raw,raw,raw.length(),"",new String[0],new String[0],0,0,true); }
        synchronized void plan(int key,Snapshot result) { plannedKeys.add(key); plannedResults.add(result); }
        private void offMain() { if(Looper.myLooper()==Looper.getMainLooper()) throw new AssertionError("engine policy operation ran on main"); }
        public void initialize(String system,String user) {
            offMain();initializations.incrementAndGet();
            if(!allowInitialize) throw new AssertionError("fixture cannot initialize a native engine");
        }
        // Explicitly synthetic session IDs let the real service reset its worker state; no JNI is loaded.
        public long createSession() { offMain(); current=Snapshot.EMPTY; return 100+creates.incrementAndGet(); }
        public void destroySession(long session) { offMain(); destroyed.incrementAndGet(); }
        public boolean selectSchema(long session,String schema) { offMain(); selections.incrementAndGet(); if(schema.equals(rejectedSchema)) return false; selected=schema; return true; }
        public synchronized Snapshot processKey(long session,int key) {
            offMain();
            if(plannedKeys.isEmpty() || plannedKeys.remove()!=key) throw new AssertionError("fixture received an unplanned engine key");
            keys.incrementAndGet(); processed.add(key); current=plannedResults.remove(); return current;
        }
        public Snapshot selectCandidate(long session,int index) { offMain(); if(chosen==null) throw new AssertionError("fixture cannot invent candidates"); current=Snapshot.EMPTY; return new Snapshot(true,"","",0,chosen,new String[0],new String[0],0,0,true); }
        public Snapshot snapshot(long session) { offMain(); snapshots.incrementAndGet(); return current; }
        public void clearComposition(long session) { offMain(); clears.incrementAndGet(); current=Snapshot.EMPTY; }
    }

    /** Isolated atomic storage; uses the production Settings model and production service listener. */
    private static final class MemoryPreferences implements SharedPreferences {
        private final Map<String,Object> values=new HashMap<>();
        private final Set<OnSharedPreferenceChangeListener> listeners=new LinkedHashSet<>();
        public Map<String,?> getAll() { return new HashMap<>(values); }
        public String getString(String key,String fallback) { return (String)values.getOrDefault(key,fallback); }
        @SuppressWarnings("unchecked") public Set<String> getStringSet(String key,Set<String> fallback) { return (Set<String>)values.getOrDefault(key,fallback); }
        public int getInt(String key,int fallback) { return (Integer)values.getOrDefault(key,fallback); }
        public long getLong(String key,long fallback) { return (Long)values.getOrDefault(key,fallback); }
        public float getFloat(String key,float fallback) { return (Float)values.getOrDefault(key,fallback); }
        public boolean getBoolean(String key,boolean fallback) { return (Boolean)values.getOrDefault(key,fallback); }
        public boolean contains(String key) { return values.containsKey(key); }
        public void registerOnSharedPreferenceChangeListener(OnSharedPreferenceChangeListener listener) { listeners.add(listener); }
        public void unregisterOnSharedPreferenceChangeListener(OnSharedPreferenceChangeListener listener) { listeners.remove(listener); }
        public Editor edit() { return new Editor() {
            private final Map<String,Object> pending=new LinkedHashMap<>();
            private boolean clear;
            public Editor putString(String key,String value) { pending.put(key,value); return this; }
            public Editor putStringSet(String key,Set<String> value) { pending.put(key,value==null?null:new LinkedHashSet<>(value)); return this; }
            public Editor putInt(String key,int value) { pending.put(key,value); return this; }
            public Editor putLong(String key,long value) { pending.put(key,value); return this; }
            public Editor putFloat(String key,float value) { pending.put(key,value); return this; }
            public Editor putBoolean(String key,boolean value) { pending.put(key,value); return this; }
            public Editor remove(String key) { pending.put(key,null); return this; }
            public Editor clear() { clear=true; return this; }
            public boolean commit() { apply(); return true; }
            public void apply() {
                if(Looper.myLooper()!=Looper.getMainLooper()) throw new AssertionError("fixture preferences must notify on main");
                Set<String> changed=new LinkedHashSet<>();
                if(clear) { changed.addAll(values.keySet()); values.clear(); }
                for(Map.Entry<String,Object> entry:pending.entrySet()) {
                    String key=entry.getKey(); Object value=entry.getValue();
                    if(!java.util.Objects.equals(values.get(key),value)) changed.add(key);
                    if(value==null) values.remove(key); else values.put(key,value);
                }
                // Publish all mutations before individual notifications, matching SharedPreferences.
                for(String key:changed) for(OnSharedPreferenceChangeListener listener:new ArrayList<>(listeners)) listener.onSharedPreferenceChanged(MemoryPreferences.this,key);
            }
        }; }
    }

    private interface BeforeReturn { void run() throws Exception; }
    private static final class Connection extends BaseInputConnection {
        boolean accept;
        int attempts;
        int deletions,deleteBefore,deleteAfter,compositions;
        String beforeCursor="",lastComposition="";
        String lastAttempt="";
        final List<String> accepted=new ArrayList<>();
        BeforeReturn beforeReturn;
        Connection(Context context) { super(new View(context),true); }
        @Override public CharSequence getSelectedText(int flags) { return null; }
        @Override public CharSequence getTextBeforeCursor(int length,int flags) { return beforeCursor.substring(Math.max(0,beforeCursor.length()-length)); }
        @Override public boolean deleteSurroundingTextInCodePoints(int before,int after) {
            if(Looper.myLooper()!=Looper.getMainLooper()) throw new AssertionError("service delete left the main owner");
            deletions++; deleteBefore=before; deleteAfter=after; return true;
        }
        @Override public boolean setComposingText(CharSequence text,int cursor) {
            if(Looper.myLooper()!=Looper.getMainLooper()) throw new AssertionError("service composition left the main owner");
            if(cursor!=1) throw new AssertionError("service composition changed cursor semantics");
            compositions++; lastComposition=text.toString(); return true;
        }
        @Override public boolean commitText(CharSequence text,int newCursorPosition) {
            if(Looper.myLooper()!=Looper.getMainLooper()) throw new AssertionError("service commit left the main owner");
            attempts++; lastAttempt=text.toString();
            if(newCursorPosition!=1) throw new AssertionError("service commit changed cursor semantics");
            if(accept) accepted.add(lastAttempt);
            if(beforeReturn!=null) {
                BeforeReturn action=beforeReturn; beforeReturn=null;
                try { action.run(); }
                catch(Exception error) { throw new AssertionError("commit-time target transition failed",error); }
            }
            return accept;
        }
    }

    private static Object get(Object instance,String name) throws Exception {
        Field field=RimesInputMethodService.class.getDeclaredField(name); field.setAccessible(true); return field.get(instance);
    }
    private static void set(Object instance,String name,Object value) throws Exception {
        Field field=RimesInputMethodService.class.getDeclaredField(name); field.setAccessible(true); field.set(instance,value);
    }
    private static Object invoke(Object instance,String name,Class<?>[] types,Object... values) throws Exception {
        Method method=RimesInputMethodService.class.getDeclaredMethod(name,types); method.setAccessible(true);
        try { return method.invoke(instance,values); }
        catch(InvocationTargetException error) {
            Throwable cause=error.getCause();
            if(cause instanceof Error) throw (Error)cause;
            if(cause instanceof Exception) throw (Exception)cause;
            throw error;
        }
    }
}
