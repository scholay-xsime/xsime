package org.scholay.rimes.android;

import android.content.SharedPreferences;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.res.Configuration;
import android.inputmethodservice.InputMethodService;
import android.os.Build;
import android.os.Handler;
import android.os.Looper;
import android.text.InputType;
import android.view.View;
import android.view.WindowInsets;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.InputConnection;
import android.view.inputmethod.InputMethodManager;
import android.widget.Button;
import android.widget.FrameLayout;
import android.view.Gravity;
import android.widget.HorizontalScrollView;
import android.widget.LinearLayout;
import android.widget.TextView;
import android.widget.Toast;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import org.scholay.rimes.core.BufferSession;
import org.scholay.rimes.core.ExplicitClipboardImport;
import org.scholay.rimes.core.TextClipboardHistory;
import org.scholay.rimes.core.InputEpoch;
import org.scholay.rimes.core.ImportedKeyboardLayouts;
import org.scholay.rimes.core.PluginSession;
import org.scholay.rimes.core.RimeEngine;
import org.scholay.rimes.core.KeyboardLayout;
import org.scholay.rimes.core.NineKeyPinyin;
import org.scholay.rimes.core.PunctuationLayout;
import org.scholay.rimes.core.ChordGesture;
import org.scholay.rimes.core.ChordLayout;

/** All host mutations use the exact live InputConnection; engine results carry an editor lease. */
public final class RimesInputMethodService extends InputMethodService {
    private final BufferSession buffer=new BufferSession();
    private final InputEpoch epoch=new InputEpoch();
    private final Handler main=new Handler(Looper.getMainLooper());
    // Engine work normally finishes within a frame. Controls only look busy when it does not,
    // so each key no longer blinks the toolbar and an accented Return key off and on (#322).
    // Handlers still refuse to act while pending!=0; this changes appearance only.
    private static final long BUSY_APPEARANCE_DELAY_MS=150;
    private boolean busyAppearance;
    private final Runnable showBusyAppearance=() -> { if(!this.destroyed && this.pending!=0) { busyAppearance=true; render(); } };
    private final ArrayDeque<Integer> expectedSelections=new ArrayDeque<>();
    private InputConnection target;
    private SharedPreferences preferences;
    private KeyboardSettings settings;
    private OpenAiSettings cometSettings;
    private OpenAiSettings.Snapshot cometProfile=OpenAiSettings.disabled();
    private String translationDirection="auto";
    private boolean aiMockEnabled=true,learningEnabled=true,changingSettingsPair;
    private KeyboardSettings.Snapshot deferredSettingsPair;
    private final SharedPreferences.OnSharedPreferenceChangeListener preferenceListener=this::preferenceChanged;
    private KeyboardRoot keyboard;
    private LinearLayout bufferRow, candidateRow, spellingStrip, chordFooter;
    private HorizontalScrollView spellingRow;
    private BufferRail bufferRail,pluginOutput;
    private BufferSendTouch bufferSendTouch;
    private final PluginSession pluginSession=new PluginSession();
    private BufferPluginExecutor pluginExecutor;
    private OfficialPluginStore officialPlugins;
    private SharedPreferences officialPluginPreferences;
    private final SharedPreferences.OnSharedPreferenceChangeListener officialPluginListener=(prefs,key) -> main.post(() -> {
        if(this.destroyed) return;
        cancelChord(); invalidatePlugin();
        if(this.activePlugin!=null && !pluginInstalled(this.activePlugin)) { this.activePlugin=null; pluginSession.clear(); this.pluginSettingsOpen=false; }
        resetEngine(); render();
    });
    private BufferPluginExecutor.Job pluginJob;
    private org.scholay.xsime.service.ServiceCore.Cancellation builtInJob;
    private Runnable translationPending;
    private BufferSession.Capture translationSource;
    private String translationSourceDirection;
    private ChordSurface chords;
    private TextView metrics;
    private final List<KeyButton> spellingButtons=new ArrayList<>();
    private final List<KeyButton> chordControls=new ArrayList<>();
    private String chordPreview="",hostPreedit="";
    private KeyboardSurface keys;
    private KeyboardAppearancePanel appearancePanel;
    private TextClipboardPanel clipboardPanel;
    private TextClipboardStore clipboardStore;
    private final TextClipboardHistory clipboardHistory=new TextClipboardHistory();
    private boolean clipboardOpen;
    /** The user's own devices: the plane key sends to their computers, and 信箱 holds what came from them. */
    private KeyboardDevices devices;
    private KeyboardDevices devices() { if(devices==null) devices=new KeyboardDevices(this); return devices; }
    private KeyboardDevicePanel devicePanel;
    private enum DeviceList { NONE,INBOX,COMPUTERS }
    private DeviceList deviceList=DeviceList.NONE;
    private InputEpoch.Ticket deviceTicket;
    private InputConnection deviceTarget;
    private final java.util.Set<String> freshTexts=new java.util.HashSet<>();
    /** Where the user is: the idle candidate row offers 键盘, 缓冲区, 胶囊 and 信箱, and each panel has its ribbon. */
    private KeyboardEntryBar entries;
    private KeyboardRibbon keyboardRibbon,capsuleRibbon,mailboxRibbon;
    /** 胶囊 › 笔记. The list is read when 胶囊 opens and after each change, and forgotten when it closes. */
    private CapsuleNotes notes; private CapsuleNotesPanel notesPanel; private List<CapsuleNotes.Note> noteList=java.util.Collections.emptyList();
    private String capsulePage="clipboard";
    /** The note whose text was loaded into the Buffer to be changed, until it is saved back or the Buffer is given up. */
    private String editingNote; private KeyButton noteBack;
    /** The Buffer's tools, in a column beside the keys for as long as 缓冲区 is where the user is. */
    private KeyboardRibbon toolRibbon;
    private KeyButton toolsGear,toolButton,statsItem;
    /** The user unfolded the column; folded away, the keys have the whole width and a button in the Buffer's lower row shows the tool. */
    private boolean toolsOpen;
    private String shownTool;
    /** What the column of tools takes from the width of the keys, in pixels. */
    private int toolColumn;
    private String ribbonTools;
    private boolean sending,sentMark;
    /** What is on its way to a computer. */
    private static final class Outgoing {
        final BufferSession.Capture source;
        /** The field was left while the Buffer still held it. */
        boolean left;
        Outgoing(BufferSession.Capture source) { this.source=source; }
    }
    private Outgoing outgoing;
    /** The first of the refused texts, while it stands in this field's Buffer. */
    private BufferSession.Capture returned;
    private long refreshedAt;
    private final Runnable endSentMark=() -> { sentMark=false; render(); };
    private final Runnable refreshDevices=this::refreshDevices;
    private final UserAccount.Listener deviceListener=new UserAccount.Listener() {
        @Override public void accountChanged() {}
        @Override public void devicesChanged() { if(isInputViewShown()) render(); }
        @Override public void inboxChanged() { if(!isInputViewShown()) return; seeTexts(); render(); }
    };
    /** What usually follows the last committed word; shown only while nothing is being composed. */
    private List<String> associations=java.util.Collections.emptyList();
    private List<String> renderedAssociations; private String lastCommitted;
    private org.scholay.rimes.core.Associations.Index associationIndex=org.scholay.rimes.core.Associations.Index.EMPTY;
    private org.scholay.rimes.core.Associations.History associationHistory;
    private String associationRevision=""; private boolean associationsEnabled=true; private int associationChanges;
    private KeyButton dismissAssociations;
    /** Figures of this keyboard session; numbers only, gone when the keyboard closes. */
    private final org.scholay.rimes.core.TypingStats typing=new org.scholay.rimes.core.TypingStats();
    private TypingStatsPanel statsPanel; private boolean statsOpen;
    private final Runnable statsTick=this::refreshStats;
    private InputEpoch.Ticket clipboardTicket;
    private InputConnection clipboardTarget;
    private BufferPluginPanel pluginPanel;
    private SpaceKeyTouch footerSpaceTouch;
    private int spaceCandidate=-1, deferredSpaceIndex=-1;
    private InputConnection deferredSpaceTarget;
    private InputEpoch.Ticket deferredSpaceTicket;
    private String deferredSpaceRaw="";
    private String spaceRaw="";
    private InputConnection spaceTarget;
    private InputEpoch.Ticket spaceTicket;
    private String activePlugin;
    private AssistantSettings assistants;
    private String pluginResultAuthorization;
    private boolean pluginSettingsOpen, renderedPluginMode;
    private LinearLayout bufferTop,bufferBottom;
    private KeyButton pluginRunButton;
    private FrameLayout surfaceContainer;
    private KeyButton themeButton,layoutButton;
    private final List<KeyButton> chromeButtons=new ArrayList<>();
    private KeyboardTheme theme=KeyboardTheme.ALL[0];
    private String layout="qwerty";
    private boolean symbols,emoji,appearanceOpen,punctuationOpen;
    /** No key has been typed since the number page opened from letters. */
    private boolean numberPageFresh;
    private NineKeyPinyin spellings=new NineKeyPinyin(java.util.Collections.emptyList());
    private List<String> spellingChoices=java.util.Collections.emptyList();
    private static final int CANDIDATE_SLOTS=Math.max(9,PunctuationLayout.NINE_SYMBOLS.size());
    private TextView preedit;
    private HorizontalScrollView candidateScroll;
    private CandidateMatrixView candidateMatrix;
    private KeyButton expandCandidates;
    private boolean matrixExpanded,matrixLoading,matrixLastPage;
    private long matrixGeneration;
    private RimeEngine.Snapshot matrixAnchor=RimeEngine.Snapshot.EMPTY;
    private List<org.scholay.rimes.core.CandidateMatrix.Item> matrixItems=java.util.Collections.emptyList();
    private ChordPreview chordReadout;
    private ChordGesture.Preview heldPreview;
    private String renderedRaw="";
    private int renderedPage=-1;
    private String customLayoutRevision;
    private KeyboardLayoutStore layoutStore;
    private Button bufferButton, retryButton, previous, next, insertNext;
    private final List<Button> candidates=new ArrayList<>();
    private boolean uppercase, numeric, directOnly, privateField, english, ready, failed, destroyed;
    private final org.scholay.rimes.core.ShiftState ordinaryShift=new org.scholay.rimes.core.ShiftState();
    private boolean hostComposing;
    private int pending, selection=-1, selectionStart=-1, composingStart=-1;
    private String schema="rimes_pinyin", retained="";
    private final ArrayDeque<Result> retainedResults=new ArrayDeque<>();
    private RimeEngine.Snapshot snapshot=RimeEngine.Snapshot.EMPTY;
    // Worker-owned state. Access only inside EngineWorker.QUEUE.
    private RimeEngine engine;
    private java.io.File builtinResources,builtinUser,privateImportedUser;
    private boolean importedEngineActive; // EngineWorker only
    private RimeSchemeStore.Selection importedScheme;
    private RimeSchemeStore schemeStore;
    private volatile ImportedRuntimeLayout importedRuntimeLayout;
    private static final class ImportedRuntimeLayout {
        final RimeSchemeStore.Selection selection;
        final String schema;
        ImportedRuntimeLayout(RimeSchemeStore.Selection selection,String schema) {this.selection=selection;this.schema=schema;}
        boolean matches(RimeSchemeStore.Selection other) {
            return other!=null && selection.packageID.equals(other.packageID) && selection.schemaID.equals(other.schemaID);
        }
    }
    private long session;
    private static final String[] SCHEMAS={"rimes_pinyin","rimes_ziranma","rimes_wubi","lingxi_wubi","isaac2026"};
    private static final String[] NAMES={"拼音","自然码","五笔","犀术五笔","isaac2026"};

    @Override public void onCreate() {
        super.onCreate();
        officialPlugins=new OfficialPluginStore(this);
        officialPluginPreferences=getSharedPreferences(OfficialPluginStore.PREFERENCES,MODE_PRIVATE);
        officialPluginPreferences.registerOnSharedPreferenceChangeListener(officialPluginListener);
        preferences=getSharedPreferences(KeyboardSettings.PREFERENCES_NAME,MODE_PRIVATE);
        settings=new KeyboardSettings(preferences);
        assistants=new AssistantSettings(preferences);
        cometSettings=new OpenAiSettings(this);
        preferences.registerOnSharedPreferenceChangeListener(preferenceListener);
        restoreSettings();
        pluginExecutor=new BufferPluginExecutor(getApplicationContext());
        clipboardStore=new TextClipboardStore(getApplicationContext());
        devices().account().observe(deviceListener); devices().account().lookAtInbox();
        initialize();
    }
    private void initialize() {
        failed=false; ready=false; render();
        EngineWorker.QUEUE.execute(() -> {
            try {
                java.io.File resources=EngineResources.prepare(getApplicationContext());
                org.json.JSONArray syllables=new org.json.JSONArray(new String(java.nio.file.Files.readAllBytes(new java.io.File(resources,"nine-key-syllables.json").toPath()),java.nio.charset.StandardCharsets.UTF_8));
                List<String> syllableList=new ArrayList<>();
                for(int i=0;i<syllables.length();i++) syllableList.add(syllables.getString(i));
                NineKeyPinyin spelling=new NineKeyPinyin(syllableList);
                if(engine==null) engine=new NativeRimeEngine();
                builtinResources=resources;builtinUser=EngineResources.userDirectory(getApplicationContext());
                engine.initialize(resources.getAbsolutePath(),builtinUser.getAbsolutePath());
                loadAssociations(resources);
                main.post(() -> { if(!destroyed) { spellings=spelling; ready=true; resetEngine(); render(); } });
            } catch(Exception | LinkageError error) {
                android.util.Log.e("RIMES","Engine initialization failed",error);
                main.post(() -> { if(!destroyed) { failed=true; ready=false; render(); } });
            }
        });
    }
    @Override public void onStartInput(EditorInfo info,boolean restarting) {
        super.onStartInput(info,restarting);
        endTarget();
        target=getCurrentInputConnection();
        configure(info);
    }
    private void configure(EditorInfo info) {
        restoreSettings();
        int kind=info.inputType&InputType.TYPE_MASK_CLASS;
        numeric=kind==InputType.TYPE_CLASS_NUMBER || kind==InputType.TYPE_CLASS_PHONE || kind==InputType.TYPE_CLASS_DATETIME;
        // Custom editors commonly publish TYPE_NULL instead of TYPE_CLASS_TEXT (the Douyin
        // live-room chat box does) while still accepting ordinary committed text. Only numeric
        // and password fields need the literal route; an unknown class stays Chinese-capable
        // but keeps the private, off-learning resources below.
        directOnly=numeric || isPassword(info);
        privateField=!allowsBuffer(info);
        resetShift(); symbols=false; emoji=false; appearanceOpen=false; punctuationOpen=false; numberPageFresh=false;
        selection=info.initialSelEnd; selectionStart=info.initialSelStart;
        buffer.beginTarget(target!=null && allowsBuffer(info));
        resetEngine(); rebuildKeys(); render();
    }
    @Override public void onStartInputView(EditorInfo info,boolean restarting) {
        super.onStartInputView(info,restarting);
        if(keys!=null) { keys.applyPreferences(settings); loadCustomLayout(); }
        if(target==null) { target=getCurrentInputConnection(); configure(info); }
        if(ready && target!=null && !privateField) {
            final InputEpoch.Ticket ticket=epoch.issue();
            final String selected=effectiveSchema();
            final RimeSchemeStore.Selection imported=importedScheme;
            EngineWorker.QUEUE.execute(() -> {
                if(destroyed || !epoch.current(ticket) || session==0) return;
                ImportedRuntimeLayout loaded=importedRuntimeLayout;
                String current=imported!=null && loaded!=null && loaded.matches(imported)?loaded.schema:selected;
                applySchemePreferences(imported,current);
            });
        }
        // Later than the keys, and never something they wait for.
        main.removeCallbacks(refreshDevices); if(!privateField && !directOnly) main.postDelayed(refreshDevices,400);
        putBack();
        render();
    }
    private String effectiveSchema() {
        if(importedScheme!=null) return importedScheme.layouts==null?importedScheme.schemaID:importedScheme.layouts.schema(layout);
        return ("isaac2026".equals(schema)?chordProfile.fullPinyin && chordsResolve()?"rimes_pinyin":"rimes_ziranma":nineKeyEngine()?"rimes_pinyin9":schema)+(privateField || !learningEnabled ? "_private" : "");
    }
    // Called on the serial engine worker. Publish the loaded layout before queued keys run.
    private void selectRuntimeSchema(RimeSchemeStore.Selection imported,String selected,InputEpoch.Ticket ticket) {
        if(session==0) throw new IllegalStateException("Cannot create input session");
        String loaded=ImportedKeyboardLayouts.selectSchema(selected,imported==null?selected:imported.schemaID,
                candidate -> engine.selectSchema(session,candidate));
        applySchemePreferences(imported,loaded);
        ImportedRuntimeLayout result=imported==null?null:new ImportedRuntimeLayout(imported,loaded);
        importedRuntimeLayout=result;
        if(imported!=null) main.post(() -> {
            if(!destroyed && epoch.current(ticket) && importedRuntimeLayout==result && result.matches(importedScheme)) render();
        });
    }
    private void applySchemePreferences(RimeSchemeStore.Selection imported,String loaded) {
        if(session==0 || !(engine instanceof NativeRimeEngine) || privateField) return;
        String scope=(imported==null?"builtin":imported.packageID)+":"+(imported==null?loaded.replaceFirst("_private$",""):loaded);
        NativeRimeEngine.applyInputOptionsNative(session,loaded,settings.inputOptions(scope).toString());
    }
    private void resetEngine() {
        closeCandidateMatrix();
        if(!ready) return;
        final String selected=effectiveSchema();
        final boolean active=target!=null;
        final RimeSchemeStore.Selection imported=importedScheme;
        final boolean ephemeral=privateField || !learningEnabled;
        final InputEpoch.Ticket ticket=epoch.issue();
        EngineWorker.QUEUE.execute(() -> {
            try {
                if(session!=0) engine.destroySession(session);
                session=0;
                // A field boundary ends the session, not the imported runtime.
                // Private databases must be closed before their temporary tree is removed.
                if(!active && privateImportedUser==null) return;
                java.io.File resources=builtinResources,user=builtinUser,nextPrivate=null;
                if(active && imported!=null) {
                    resources=imported.resources;
                    user=ephemeral?new java.io.File(getCacheDir(),"rime-private/"+java.util.UUID.randomUUID()):
                        new java.io.File(getNoBackupFilesDir(),"rime-imported-user/"+imported.packageID);
                    java.nio.file.Files.createDirectories(user.toPath());
                    if(ephemeral) nextPrivate=user;
                }
                // Built-in sessions keep the environment initialized by initialize().
                // Only crossing an imported-package boundary changes engine paths.
                if((active && imported!=null) || importedEngineActive)
                    engine.initialize(resources.getAbsolutePath(),user.getAbsolutePath());
                importedEngineActive=active && imported!=null;
                // Finalizing the previous environment closes its database handles first.
                if(privateImportedUser!=null) org.scholay.rimes.core.RimeSchemeArchive.remove(privateImportedUser);
                privateImportedUser=nextPrivate;
                session=active ? engine.createSession() : 0;
                if(active) selectRuntimeSchema(imported,selected,ticket);
            } catch(Exception | LinkageError failure) {
                android.util.Log.e("RIMES","Cannot activate input scheme",failure);
                main.post(() -> { if(epoch.current(ticket)) engineFailure(); });
            }
        });
    }
    private void engineFailure() { if(!destroyed) { failed=true; ready=false; render(); } }
    @Override public boolean onEvaluateFullscreenMode() { return false; }
    @Override public void onFinishInputView(boolean finishingInput) { endTarget(); super.onFinishInputView(finishingInput); }
    @Override public void onFinishInput() { endTarget(); super.onFinishInput(); }
    @Override public void onUnbindInput() { endTarget(); super.onUnbindInput(); }
    @Override public void onDestroy() {
        preferences.unregisterOnSharedPreferenceChangeListener(preferenceListener);
        officialPluginPreferences.unregisterOnSharedPreferenceChangeListener(officialPluginListener);
        devices().account().forget(deviceListener); main.removeCallbacks(endSentMark);
        endTarget(); destroyed=true; pluginExecutor.close(); super.onDestroy();
    }
    private void restoreSettings() {
        if(schemeStore==null) schemeStore=new RimeSchemeStore(this);
        importedScheme=schemeStore.active();
        KeyboardSettings.Snapshot saved=settings.snapshot();
        cometProfile=cometSettings.snapshot();
        schema=saved.schema; layout=saved.layout; theme=KeyboardTheme.named(saved.theme);
        translationDirection=saved.translationDirection; aiMockEnabled=saved.aiMockEnabled; learningEnabled=saved.learning; associationsEnabled=settings.associations();
        String chords=settings.chordRevision(); if(!java.util.Objects.equals(chords,chordRevision)) { chordRevision=chords; chordProfile=new ChordProfileStore(this).profile(settings.chordProfile()); attachChordProfile(); }
    }
    private void changeSettingsPair(Runnable write) {
        changingSettingsPair=true;
        try { write.run(); KeyboardSettings.Snapshot saved=settings.snapshot(); schema=saved.schema; layout=saved.layout; }
        finally { changingSettingsPair=false; }
        // The listener was silent, so an own layout that this choice left is dropped here.
        loadCustomLayout();
    }
    private void applySettingsPair(KeyboardSettings.Snapshot saved) {
        if(saved.schema.equals(schema) && saved.layout.equals(layout)) { deferredSettingsPair=null; return; }
        // A failed host insertion must be retried with its original route before switching modes.
        if(!retained.isEmpty()) { deferredSettingsPair=saved; return; }
        deferredSettingsPair=null;
        boolean layoutChanged=!layout.equals(saved.layout);
        Runnable change=() -> {
            schema=saved.schema; layout=saved.layout;
            if(layoutChanged) { numeric=false; symbols=false; emoji=false; resetShift(); if(chordLayout() || layout.equals("nineKey")) english=false; }
        };
        if(ownsTarget()) settleAndSwitch(change); else { cancelChord(); change.run(); render(); }
    }
    private boolean chordLayout() { return layout.equals("orthogonal") || layout.equals("splitOrthogonal"); }
    private boolean chordsResolve() { return importedScheme==null && "isaac2026".equals(schema) && officialPlugins!=null && officialPlugins.enabled("chord"); }
    private boolean chordVisible() { return ready && chordLayout() && !directOnly && !numeric && !emoji; }
    private org.scholay.rimes.core.ChordProfile chordProfile=org.scholay.rimes.core.ChordProfile.builtIn();
    private String chordRevision;
    private void loadChordProfile() {
        String revision=settings.chordRevision(); if(java.util.Objects.equals(revision,chordRevision)) return;
        Runnable change=() -> { chordRevision=revision; chordProfile=new ChordProfileStore(this).profile(settings.chordProfile()); attachChordProfile(); };
        // The encoding may change the engine scheme, so unfinished code settles first.
        if(ownsTarget() && ready) settleAndSwitch(change); else { change.run(); render(); }
    }
    private void attachChordProfile() {
        if(chords==null) return; chords.profile(chordProfile);
        DeleteRepeatTouch chordDelete=new DeleteRepeatTouch(chords.utilityButton(ChordLayout.Action.DELETE),chords::canRepeatDelete,heldClear);
        chords.setUtilityRetirementListener(chordDelete::cancel);
    }
    private void cancelChord() {
        deferredSpaceIndex=-1; deferredSpaceTicket=null; deferredSpaceTarget=null;
        if(footerSpaceTouch!=null) footerSpaceTouch.cancel();
        if(bufferSendTouch!=null) bufferSendTouch.cancel();
        if(keyboard!=null) keyboard.cancelPendingInputEvents();
        heldPreview=null; chordPreview=""; if(chords!=null) chords.cancel();
    }
    private void chooseSchema(String selected) {
        if(importedScheme!=null) {
            try {new RimeSchemeStore(this).activate(null,null);}catch(Exception failure){return;}
            dispatch(() -> literal(""));importedScheme=null;
            changeSettingsPair(() -> settings.setSchema(selected));resetEngine();rebuildKeys();render();return;
        }
        settleAndSwitch(() -> { changeSettingsPair(() -> settings.setSchema(selected)); });
    }
    private boolean nineKeyEngine() {
        if(importedScheme==null) return layout.equals("nineKey") && schema.equals("rimes_pinyin");
        if(importedScheme.layouts==null) return false;
        ImportedRuntimeLayout loaded=importedRuntimeLayout;
        return loaded!=null && loaded.matches(importedScheme)
                ? loaded.schema.equals(importedScheme.layouts.nineKey) : importedScheme.layouts.usesNineKey(layout);
    }
    private boolean nineKeyVisible() { return ready && nineKeyEngine() && !directOnly && !english && !numeric && !emoji && !uppercase; }
    /** Chinese input shows Chinese marks on the number and symbol pages. */
    private boolean chinesePages() { return !english && !directOnly; }
    private void preferenceChanged(SharedPreferences changed,String key) {
        if(destroyed || changingSettingsPair) return;
        KeyboardSettings.Snapshot saved=settings.snapshot();
        if(AssistantSettings.KEY.equals(key)) { invalidatePlugin(); pluginResultAuthorization=null; if(AssistantSettings.isPreset(activePlugin) && assistants.snapshot().preset(activePlugin)==null) { activePlugin=null; pluginSession.clear(); } render(); return; }
        if(OpenAiSettings.KEY.equals(key)) {
            cometProfile=cometSettings.snapshot(); invalidatePlugin(); render(); return;
        }
        if(BuiltInAi.KEY.equals(key)) {
            OpenAiSettings.Snapshot next=cometSettings.snapshot(); boolean same=next.builtIn==cometProfile.builtIn; cometProfile=next;
            // What went wrong stays to be read; an answer or a question belongs to the service that was in use.
            if(!same && pluginSession.snapshot(buffer).status!=PluginSession.Status.ERROR) invalidatePlugin(); render(); return;
        }
        if(KeyboardSettings.KEY_ASSOCIATIONS.equals(key)) { associationsEnabled=settings.associations(); breakAssociations(); render(); return; }
        if(KeyboardSettings.KEY_ASSOCIATION_RESET.equals(key)) {
            associationHistory=new org.scholay.rimes.core.Associations.History(); associationRevision=settings.associationRevision(); associationChanges=0; breakAssociations(); render(); return;
        }
        if(KeyboardSettings.KEY_KEY_STYLE.equals(key)) { if(keys!=null) keys.applyPreferences(settings); render(); return; }
        if(KeyboardSettings.KEY_CHORD_PROFILE.equals(key)) { loadChordProfile(); return; }
        if(KeyboardSettings.KEY_CUSTOM_LAYOUT.equals(key)) { loadCustomLayout(); render(); return; }
        if(KeyboardSettings.KEY_THEME.equals(key)) { theme=KeyboardTheme.named(saved.theme); render(); return; }
        if(KeyboardSettings.KEY_SCHEMA.equals(key) || KeyboardSettings.KEY_LAYOUT.equals(key)) {
            // Both per-key notifications see the same atomic pair. Settle the old code only once.
            applySettingsPair(saved);
            return;
        }
        if(KeyboardSettings.KEY_TRANSLATION_DIRECTION.equals(key)) {
            if(!saved.translationDirection.equals(translationDirection)) {
                translationDirection=saved.translationDirection;
                if("translate".equals(activePlugin)) invalidatePlugin();
                render();
            }
            return;
        }
        if(KeyboardSettings.KEY_AI_MOCK_ENABLED.equals(key)) {
            if(saved.aiMockEnabled!=aiMockEnabled) {
                aiMockEnabled=saved.aiMockEnabled;
                if(activePlugin!=null && !"translate".equals(activePlugin)) invalidatePlugin();
                render();
            }
            return;
        }
        if(!KeyboardSettings.KEY_LEARNING.equals(key) || saved.learning==learningEnabled) return;
        learningEnabled=saved.learning;
        if(!ready || !ownsTarget() || privateField) return;
        if(importedScheme!=null) {dispatch(() -> literal(""));resetEngine();return;}
        final String selected=effectiveSchema();
        // Serialize policy changes before subsequent keys. Existing confirmed blocks stay intact;
        // unfinished code settles exactly like a schema switch, without selecting/learning a word.
        dispatch(() -> {
            Result settled=literal("");
            if(session!=0 && !engine.selectSchema(session,selected)) throw new IllegalStateException("Cannot change learning mode");
            applySchemePreferences(null,selected);
            return settled;
        },true);
    }
    private void endTarget() {
        closeClipboard(); closeDevices(); main.removeCallbacks(refreshDevices); closeStats(); typing.reset(); breakAssociations(); saveAssociations();
        deferredSettingsPair=null;
        cancelPlugin(); pluginSession.clear();
        // Clear the old composition before revoking its connection, never through the new target.
        if(target!=null && target==getCurrentInputConnection() && hostComposing) { target.setComposingText("",1); target.finishComposingText(); }
        cancelChord(); appearanceOpen=false; pluginSettingsOpen=false; activePlugin=null; punctuationOpen=false; editingNote=null;
        hostPreedit=""; target=null; hostComposing=false; composingStart=-1; selection=-1; selectionStart=-1;
        epoch.revoke(); pending=0; expectedSelections.clear(); snapshot=RimeEngine.Snapshot.EMPTY; retained=""; retainedResults.clear();
        if(outgoing!=null && buffer.beginsWith(outgoing.source)) outgoing.left=true;
        settleReturned(); returned=null; buffer.finishTarget(); if(metrics!=null) { metrics.setText(""); metrics.setContentDescription(null); } if(bufferRail!=null) bufferRail.clearProjection(); if(pluginOutput!=null) pluginOutput.clearProjection(); resetEngine(); render();
    }
    static boolean isPassword(EditorInfo info) {
        int kind=info.inputType&InputType.TYPE_MASK_CLASS, variation=info.inputType&InputType.TYPE_MASK_VARIATION;
        return kind==InputType.TYPE_CLASS_NUMBER && variation==InputType.TYPE_NUMBER_VARIATION_PASSWORD
                || kind==InputType.TYPE_CLASS_TEXT && (variation==InputType.TYPE_TEXT_VARIATION_PASSWORD
                || variation==InputType.TYPE_TEXT_VARIATION_VISIBLE_PASSWORD || variation==InputType.TYPE_TEXT_VARIATION_WEB_PASSWORD);
    }
    static boolean allowsBuffer(EditorInfo info) {
        return (info.inputType&InputType.TYPE_MASK_CLASS)==InputType.TYPE_CLASS_TEXT && !isPassword(info)
                && (info.imeOptions&EditorInfo.IME_FLAG_NO_PERSONALIZED_LEARNING)==0;
    }
    private boolean ownsTarget() { return !destroyed && target!=null && target==getCurrentInputConnection(); }

    private interface Operation { Result run(); }
    private static final class Result {
        final RimeEngine.Snapshot state;
        final String text;
        final boolean block;
        final int action; // 0 text/snapshot, 1 host delete, 2 host Return
        Result(RimeEngine.Snapshot state,String text,boolean block,int action) { this.state=state; this.text=text; this.block=block; this.action=action; }
        static Result state(RimeEngine.Snapshot state) { return new Result(state,state.commit,true,0); }
    }
    private void dispatch(Operation operation) {
        dispatch(operation,false);
    }
    private void dispatch(Operation operation,boolean policyChange) {
        closeCandidateMatrix();
        if(!ownsTarget()) { endTarget(); return; }
        if(!policyChange && !retained.isEmpty()) { notice(R.string.delivery_pending); return; }
        InputEpoch.Ticket ticket=epoch.issue(); InputConnection connection=target;
        if(pending++==0) main.postDelayed(showBusyAppearance,BUSY_APPEARANCE_DELAY_MS);
        render();
        EngineWorker.QUEUE.execute(() -> {
            // Revocation also cancels queued engine work, before it could learn an old selection.
            if(!epoch.current(ticket)) return;
            Result result;
            try { result=operation.run(); }
            catch(RuntimeException error) {
                android.util.Log.e("RIMES","Engine operation failed",error);
                main.post(() -> { if(epoch.current(ticket)) { pending--; engineFailure(); } }); return;
            }
            main.post(() -> {
                if(!epoch.accept(ticket) || connection!=target || !ownsTarget()) return;
                pending--;
                if(!retainedResults.isEmpty() || !applyResult(result)) {
                    retainedResults.add(result); retained="pending"; notice(buffer.isEnabled()?R.string.buffer_limit:R.string.delivery_pending);
                }
                render(); confirmDeferredSpace();
            });
        });
    }
    private boolean applyResult(Result result) {
        if(buffer.isEnabled() && (!result.text.isEmpty() || result.state.composing() && !snapshot.composing())) invalidatePlugin();
        if(!result.text.isEmpty() && !deliver(result.text,result.block)) return false;
        snapshot=result.state;
        if(!result.text.isEmpty()) committed(result.block?result.text:"",result.state.composing());
        else if(result.state.composing()) associations=java.util.Collections.emptyList();
        else if(result.action!=0) breakAssociations();
        if(result.action==1) deleteHostOrBuffer();
        if(result.action==2) returnHostOrBuffer();
        updateComposition(); return true;
    }
    // MARK: 联想, words that usually come next
    private boolean associates() { return associationsEnabled && !privateField && !directOnly && !english; }
    private void committed(String text,boolean composing) {
        if(!associates() || !org.scholay.rimes.core.Associations.chinese(text)) { breakAssociations(); return; }
        if(lastCommitted!=null && learningEnabled && associationHistory!=null && associationHistory.record(lastCommitted,text) && ++associationChanges>=10) saveAssociations();
        lastCommitted=text;
        associations=composing?java.util.Collections.emptyList():org.scholay.rimes.core.Associations.suggestions(text,associationIndex,learningEnabled?associationHistory:null);
    }
    /** Edits that do not continue the sentence (delete, return, another field) end the learning chain. */
    private void breakAssociations() { lastCommitted=null; associations=java.util.Collections.emptyList(); }
    private boolean associationsShown() { return !associations.isEmpty() && !snapshot.composing() && snapshot.candidates.isEmpty() && !punctuationOpen; }
    private void chooseAssociation(int index) {
        if(index>=associations.size() || !ownsTarget() || pending!=0 || !retained.isEmpty() || snapshot.composing()) return;
        String word=associations.get(index);
        Result result=new Result(RimeEngine.Snapshot.EMPTY,word,true,0);
        if(!applyResult(result)) { retainedResults.add(result); retained="pending"; notice(buffer.isEnabled()?R.string.buffer_limit:R.string.delivery_pending); }
        render();
    }
    private void loadAssociations(java.io.File resources) { // EngineWorker only
        final String revision=settings.associationRevision(); final org.scholay.rimes.core.Associations.Index index=resources==null?null:AssociationStore.index(resources);
        final org.scholay.rimes.core.Associations.History history=AssociationStore.load(this);
        main.post(() -> { if(destroyed || !revision.equals(settings.associationRevision())) return; if(index!=null) associationIndex=index; associationHistory=history; associationRevision=revision; associationChanges=0; });
    }
    private void saveAssociations() {
        if(associationChanges==0 || associationHistory==null) return;
        associationChanges=0; final String value=associationHistory.save(),revision=associationRevision;
        EngineWorker.QUEUE.execute(() -> { if(revision.equals(settings.associationRevision())) AssociationStore.save(this,value); });
    }
    private RimeEngine.Snapshot state() { return session==0 ? RimeEngine.Snapshot.EMPTY : engine.snapshot(session); }
    private Result literal(String text) {
        RimeEngine.Snapshot before=state();
        if(before.composing()) engine.clearComposition(session);
        return new Result(RimeEngine.Snapshot.EMPTY,before.raw+text,false,0);
    }
    private void type(String text) {
        if(!ownsTarget()) return;
        invalidatePlugin();
        if(!ready) {
            if(!retained.isEmpty()) { notice(R.string.delivery_pending); return; }
            Result result=new Result(RimeEngine.Snapshot.EMPTY,text,false,0);
            if(!applyResult(result)) { retainedResults.add(result); retained="pending"; notice(buffer.isEnabled()?R.string.buffer_limit:R.string.delivery_pending); }
            render(); return;
        }
        final boolean chinese=!directOnly && !english && !numeric && !emoji;
        dispatch(() -> {
            if(!chinese || session==0 || text.codePointAt(0)>127 || Character.isUpperCase(text.codePointAt(0))) return literal(text);
            RimeEngine.Snapshot before=state();
            if(before.raw.length()>=128 && !" ".equals(text)) return Result.state(before);
            if(" ".equals(text) && before.composing() && !before.candidates.isEmpty())
                return Result.state(engine.selectCandidate(session,before.pageStart));
            RimeEngine.Snapshot after=engine.processKey(session,text.codePointAt(0));
            if(!after.handled && after.commit.isEmpty()) return new Result(after,text,false,0);
            return Result.state(after);
        });
    }
    /** Confirm the current candidates before a punctuation mark or a literal swipe number. */
    private void punctuate(String mark) {
        if(!ready) { type(mark); return; }
        if(!ownsTarget()) return;
        invalidatePlugin();
        dispatch(() -> {
            RimeEngine.Snapshot after=state();
            if(!after.composing()) return new Result(RimeEngine.Snapshot.EMPTY,mark,false,0);
            StringBuilder committed=new StringBuilder();
            for(int step=0;step<32 && after.composing() && !after.candidates.isEmpty();step++) {
                after=engine.selectCandidate(session,after.pageStart); committed.append(after.commit);
            }
            // Code without a candidate settles as raw code, like Return.
            if(after.composing()) { committed.append(after.raw); engine.clearComposition(session); after=RimeEngine.Snapshot.EMPTY; }
            return new Result(after,committed.append(mark).toString(),true,0);
        });
    }
    private boolean deliver(String text,boolean block) {
        if(!ownsTarget()) return false;
        if(buffer.isEnabled()) {
            boolean accepted=block ? buffer.appendCommittedBlock(text) : buffer.appendLiteral(text);
            if(accepted && countsTyping()) typing.commit(text,seconds());
            return accepted;
        }
        int start=hostComposing ? composingStart : Math.min(selectionStart,selection);
        expect(start<0 ? -1 : start+text.length());
        boolean accepted=target.commitText(text,1);
        if(accepted) { hostComposing=false; composingStart=-1; }
        return accepted;
    }
    private void updateComposition() {
        if(!ownsTarget() || buffer.isEnabled() || directOnly) return;
        if(snapshot.composing()) {
            String displayed=compositionText();
            if(hostComposing && hostPreedit.equals(displayed)) return;
            if(!hostComposing) composingStart=Math.min(selectionStart,selection);
            expect(composingStart<0 ? -1 : composingStart+displayed.length());
            hostComposing=target.setComposingText(displayed,1);
            hostPreedit=hostComposing?displayed:"";
        } else if(hostComposing && retained.isEmpty()) {
            expect(composingStart); target.setComposingText("",1); target.finishComposingText();
            hostComposing=false; composingStart=-1;
        }
    }
    private String compositionText() {
        return importedScheme==null && nineKeyVisible() ? NineKeyPinyin.displayPreedit(snapshot.raw,snapshot.preedit,
                snapshot.comments.isEmpty()?null:snapshot.comments.get(0)) : snapshot.preedit;
    }
    private void expect(int end) { if(end>=0) { expectedSelections.add(end); selection=end; selectionStart=end; while(expectedSelections.size()>64) expectedSelections.remove(); } }
    @Override public void onUpdateSelection(int oldStart,int oldEnd,int newStart,int newEnd,int candidatesStart,int candidatesEnd) {
        super.onUpdateSelection(oldStart,oldEnd,newStart,newEnd,candidatesStart,candidatesEnd);
        if(target==null) return;
        if(newStart==newEnd && expectedSelections.contains(newEnd)) {
            while(!expectedSelections.isEmpty() && expectedSelections.remove()!=newEnd) { /* retire coalesced updates */ }
            return;
        }
        if(newStart==oldStart && newEnd==oldEnd) return;
        if(hostComposing && newStart==newEnd && newEnd==candidatesEnd) return;
        // Another place in the text continues another sentence. An unknown caret has not moved.
        if(selection>=0 && (newStart!=selectionStart || newEnd!=selection)) breakAssociations();
        // A host/user selection change revokes pending work, including keys still in the worker queue.
        cancelPlugin(); pluginSession.clear();
        cancelChord(); epoch.revoke(); pending=0; expectedSelections.clear(); snapshot=RimeEngine.Snapshot.EMPTY; retained=""; retainedResults.clear();
        if(hostComposing) { target.setComposingText("",1); target.finishComposingText(); }
        hostComposing=false; composingStart=-1; selection=newEnd; selectionStart=newStart;
        activePlugin=null; pluginSettingsOpen=false; buffer.beginTarget(buffer.isPermitted()); if(bufferRail!=null) bufferRail.clearProjection(); if(pluginOutput!=null) pluginOutput.clearProjection(); resetEngine(); render();
    }
    private void insert(boolean all) {
        if(chords!=null && chords.isChordActive()) return;
        if(pending!=0 || snapshot.composing()) return;
        insertNow(all);
        retryRetained(); render();
    }
    // Typing is counted where the figures are shown: in the default Buffer, never in private fields.
    private boolean countsTyping() { return buffer.isEnabled() && activePlugin==null && !privateField && !directOnly; }
    private static double seconds() { return android.os.SystemClock.uptimeMillis()/1000d; }
    private void countKey() { associations=java.util.Collections.emptyList(); if(countsTyping()) typing.key(seconds()); }
    private void refreshStats() {
        main.removeCallbacks(statsTick);
        if(metrics==null || !countsTyping()) return;
        double now=seconds(); String line=typing.line(now,true); setText(metrics,line);
        metrics.setContentDescription(line+"，点按查看打字统计");
        if(typing.moving(now) && isInputViewShown()) main.postDelayed(statsTick,500);
    }
    private void openStats() {
        if(!ownsTarget() || !countsTyping() || pending!=0 || snapshot.composing()) return;
        org.scholay.rimes.core.TypingStats.Figures figures=typing.figures();
        if(figures==null) { notice(R.string.typing_stats_empty); return; }
        try { cancelChord(); statsPanel.open(figures); statsOpen=true; appearanceOpen=false; pluginSettingsOpen=false; closeClipboard(); closeDevices(); render(); }
        catch(java.io.IOException | RuntimeException error) { notice(R.string.typing_stats_failed); }
    }
    private void closeStats() { statsOpen=false; if(statsPanel!=null) statsPanel.clear(); }
    /** The chosen text goes to the text field itself, once, and the next statistics start from zero. */
    private void insertStats(String value) {
        InputConnection connection=target;
        if(!statsOpen || !ownsTarget() || privateField || pending!=0) return;
        CharSequence before=connection.getTextBeforeCursor(2,0); String text=(before==null || before.length()==0?"":before.toString().endsWith("\n")?"\n":"\n\n")+value;
        int end=selection<0?-1:Math.min(selection,selectionStart<0?selection:selectionStart)+text.length();
        if(connection.commitText(text,1) && connection==target && ownsTarget()) { expect(end); typing.reset(); }
        closeStats(); render();
    }
    private void insertNow(boolean all) {
        // Plugin output is one complete block, tied to the exact captured source and target.
        if(activePlugin!=null) { insertPluginResult(); return; }
        BufferSession.Delivery delivery=buffer.prepare(all);
        InputConnection connection=target;
        if(!ownsTarget() || !buffer.isCurrent(delivery)) return;
        int end=selection<0 ? -1 : selection+delivery.text.length();
        if(connection.commitText(delivery.text,1) && connection==target && ownsTarget()) { expect(end); buffer.acknowledge(delivery); closeDrainedBuffer(); }
        render();
    }
    private void retryRetained() {
        while(!retainedResults.isEmpty()) {
            Result result=retainedResults.peek();
            if(!applyResult(result)) break;
            retainedResults.remove();
        }
        retained=retainedResults.isEmpty()?"":"pending";
        if(retained.isEmpty()) { updateComposition(); if(deferredSettingsPair!=null) applySettingsPair(deferredSettingsPair); }
        render();
    }
    private boolean canRepeatDelete() { return ownsTarget() && pending==0 && retained.isEmpty(); }
    private void delete() {
        invalidatePlugin(); breakAssociations();
        if(!retained.isEmpty()) { if(buffer.isEnabled()) { buffer.deleteLastBlock(); retryRetained(); } return; }
        // The idle snapshot is authoritative only after all preceding engine operations finish.
        // Plain deletion needs no engine round-trip or transiently disabled plugin shortcuts.
        if(!ready || pending==0 && !snapshot.composing()) { deleteHostOrBuffer(); render(); return; }
        final boolean nine=importedScheme==null && nineKeyVisible();
        dispatch(() -> state().composing() ? (nine?replaceNineKey(NineKeyPinyin.backspace(state().raw)):Result.state(engine.processKey(session,0xff08)))
                : new Result(RimeEngine.Snapshot.EMPTY,"",false,1));
    }
    /** Nine-key 1: while composing it separates syllables, otherwise its symbols open in the candidate row. */
    private void nineKeyOne(boolean wasOpen) {
        if(!ownsTarget()) return;
        if(pending!=0 || snapshot.composing()) {
            dispatch(() -> { RimeEngine.Snapshot now=state();
                return Result.state(now.composing() && !now.raw.endsWith("'")?engine.processKey(session,'\''):now); });
            return;
        }
        punctuationOpen=!wasOpen; candidateScroll.scrollTo(0,0); render();
    }
    /** Drops the unfinished word only; confirmed text stays where it is. */
    private void clearComposition() {
        if(!ownsTarget() || !ready || pending==0 && !snapshot.composing()) return;
        invalidatePlugin();
        dispatch(() -> { engine.clearComposition(session); return Result.state(RimeEngine.Snapshot.EMPTY); });
    }
    /** Held delete, slid left and released: the whole Buffer when it is on, otherwise the unfinished word. */
    private final DeleteRepeatTouch.ClearGesture heldClear=new DeleteRepeatTouch.ClearGesture() {
        private boolean draft() { return buffer.isEnabled() && buffer.isPermitted() && !privateField; }
        @Override public boolean available() {
            return ownsTarget() && (snapshot.composing() || draft() && (buffer.blockCount()>0 || !retained.isEmpty()));
        }
        @Override public void clear() { if(draft()) clearBuffer(); else clearComposition(); }
    };
    private void clearBuffer() {
        if(!ownsTarget() || !buffer.isEnabled() || !buffer.isPermitted() || privateField) return;
        cancelChord(); invalidatePlugin(); breakAssociations(); pluginResultAuthorization=null;
        // Clear is an explicit discard, never a delivery retry after freeing capacity.
        // Retire work already queued or posted before resetting the worker's session.
        epoch.revoke(); pending=0; snapshot=RimeEngine.Snapshot.EMPTY;
        retained=""; retainedResults.clear(); buffer.clear();
        punctuationOpen=false;
        spellingChoices=java.util.Collections.emptyList();
        if(bufferRail!=null) bufferRail.clearProjection();
        if(pluginOutput!=null) pluginOutput.clearProjection();
        if(deferredSettingsPair!=null) { deferredSettingsPair=null; restoreSettings(); }
        resetEngine(); render();
    }
    private boolean canPasteClipboard() { return panelFree() && buffer.isEnabled(); }
    /** Whether a panel may act on this field now, with the Buffer or without it. */
    private boolean panelFree() {
        return ownsTarget() && buffer.isPermitted()
                && !privateField && !directOnly && pending==0 && !snapshot.composing()
                && retained.isEmpty() && (chords==null || !chords.isChordActive());
    }
    /** Puts a text of a panel into the app, once, on the tap that asked for it. Nothing goes through the Buffer. */
    private boolean commitToHost(String text) {
        InputConnection connection=target; if(!panelFree() || text.isEmpty()) return false;
        int start=hostComposing?composingStart:Math.min(selectionStart,selection); expect(start<0?-1:start+text.length());
        boolean accepted=connection.commitText(text,1); if(accepted) { hostComposing=false; composingStart=-1; }
        return accepted;
    }
    private void pasteClipboard() {
        if(!isInputViewShown() || !canPasteClipboard()) return;
        InputEpoch.Ticket ticket=epoch.issue(); InputConnection connection=target;
        String plugin=activePlugin;
        try {
            ExplicitClipboardImport.Outcome outcome=ExplicitClipboardImport.read(buffer,
                    () -> isInputViewShown() && canPasteClipboard() && epoch.current(ticket) && target==connection && java.util.Objects.equals(plugin,activePlugin),
                    () -> {
                        ClipboardManager clipboard=getSystemService(ClipboardManager.class);
                        ClipData clip=clipboard==null?null:clipboard.getPrimaryClip();
                        // Text only. Do not coerce a URI, open files, or inspect an image.
                        return clip==null || clip.getItemCount()==0?null:clip.getItemAt(0).getText();
                    });
            if(outcome==ExplicitClipboardImport.Outcome.IMPORTED) {
                cancelChord(); invalidatePlugin(); pluginResultAuthorization=null;
                appearanceOpen=false; pluginSettingsOpen=false;
                notice(R.string.clipboard_pasted);
            } else if(outcome==ExplicitClipboardImport.Outcome.EMPTY) notice(R.string.clipboard_empty);
            else if(outcome==ExplicitClipboardImport.Outcome.TOO_LARGE) notice(R.string.buffer_limit);
            render();
        } catch(SecurityException denied) { notice(R.string.clipboard_unavailable); }
    }
    private void openClipboard() {
        if(!isInputViewShown() || !canSelectPlugin() || privateField || directOnly) return;
        cancelChord();
        if(pluginSession.snapshot(buffer).status==PluginSession.Status.RUNNING) invalidatePlugin();
        closeDevices(); closeStats(); clipboardTicket=epoch.issue(); clipboardTarget=target; clipboardOpen=true;
        appearanceOpen=false; pluginSettingsOpen=false;
        clipboardHistory.clear(); clipboardHistory.restore(clipboardStore.load()); noteList=notes().load(); render();
    }
    private void closeClipboard() {
        clipboardOpen=false; clipboardTicket=null; clipboardTarget=null; clipboardHistory.clear(); noteList=java.util.Collections.emptyList();
        if(clipboardPanel!=null) clipboardPanel.redact(); if(notesPanel!=null) notesPanel.redact();
    }
    private boolean clipboardCurrent() {
        return clipboardOpen && clipboardTicket!=null && epoch.current(clipboardTicket)
                && clipboardTarget==target && panelFree();
    }
    private void collectClipboard() {
        if(!isInputViewShown() || !clipboardCurrent()) return;
        InputEpoch.Ticket ticket=clipboardTicket;
        try {
            ClipboardManager clipboard=getSystemService(ClipboardManager.class);
            ClipData clip=clipboard==null?null:clipboard.getPrimaryClip();
            CharSequence value=clip==null || clip.getItemCount()==0?null:clip.getItemAt(0).getText();
            if(ticket!=clipboardTicket || !isInputViewShown() || !clipboardCurrent()) return;
            if(value==null || value.length()==0) { notice(R.string.clipboard_empty); return; }
            if(value.length()>TextClipboardHistory.MAX_ENTRY_BYTES) { notice(R.string.clipboard_too_large); return; }
            String text=value.toString();
            List<TextClipboardHistory.Entry> original=clipboardHistory.entries();
            if(!clipboardHistory.collect(text)) { notice(R.string.clipboard_too_large); return; }
            saveClipboard(original);
        } catch(SecurityException denied) { notice(R.string.clipboard_unavailable); }
    }
    /** A tap on an entry: into the Buffer while it is on, into the app while it is off. */
    private void selectClipboard(String id) { useClipboard(id,buffer.isEnabled()); }
    /** The other one of the two, from the menu of a held entry. */
    private void otherClipboard(String id) { useClipboard(id,!buffer.isEnabled()); }
    private void useClipboard(String id,boolean toBuffer) {
        if(!isInputViewShown() || !clipboardCurrent()) return;
        for(TextClipboardHistory.Entry entry:clipboardHistory.entries()) if(entry.id.equals(id)) {
            if(!toBuffer) { if(commitToHost(entry.text)) closeClipboard(); else notice(R.string.item_commit_failed); render(); return; }
            if(!buffer.isEnabled()) { toggleBuffer(); if(!buffer.isEnabled() || !clipboardCurrent()) return; }
            ExplicitClipboardImport.Outcome outcome=ExplicitClipboardImport.read(buffer,this::clipboardCurrent,() -> entry.text);
            if(outcome==ExplicitClipboardImport.Outcome.IMPORTED) { invalidatePlugin(); closeClipboard(); notice(R.string.clipboard_pasted); }
            else if(outcome==ExplicitClipboardImport.Outcome.TOO_LARGE) notice(R.string.buffer_limit);
            render(); return;
        }
    }
    private void deleteClipboard(String id) {
        if(!isInputViewShown() || !clipboardCurrent()) return;
        List<TextClipboardHistory.Entry> original=clipboardHistory.entries(); clipboardHistory.remove(id); saveClipboard(original);
    }
    private void clearClipboardHistory() {
        if(!isInputViewShown() || !clipboardCurrent()) return;
        List<TextClipboardHistory.Entry> original=clipboardHistory.entries(); clipboardHistory.clear(); saveClipboard(original);
    }
    private void saveClipboard(List<TextClipboardHistory.Entry> original) {
        try { clipboardStore.save(clipboardHistory.entries()); }
        catch(java.io.IOException failure) { clipboardHistory.restore(original); notice(R.string.clipboard_unavailable); }
        render();
    }
    // The user's own devices. A text that came never goes into the app by itself, and no key waits for one that leaves.

    /** One round with the service, for somebody who is signed in. */
    private void refreshDevices() {
        if(!isInputViewShown() || privateField || directOnly) return; long now=android.os.SystemClock.elapsedRealtime();
        if(refreshedAt!=0 && now-refreshedAt<5_000) return;
        refreshedAt=now; if(devices().signedIn()) devices().account().refreshDevices(); else devices().account().lookAtInbox();
    }
    private void openDevices(DeviceList list) {
        if(!isInputViewShown() || !canSelectPlugin() || privateField || directOnly) return;
        cancelChord(); closeClipboard(); closeDevices(); closeStats();
        if(list==DeviceList.INBOX && pluginSession.snapshot(buffer).status==PluginSession.Status.RUNNING) invalidatePlugin();
        deviceTicket=epoch.issue(); deviceTarget=target; deviceList=list; appearanceOpen=false; pluginSettingsOpen=false;
        if(list==DeviceList.INBOX) { seeTexts(); refreshedAt=0; refreshDevices(); }
        else { KeyboardDevices.Sending now=devices().sending(); if(now.ready() && now.computers.isEmpty()) { refreshedAt=0; refreshDevices(); } }
        render();
    }
    private void closeDevices() { deviceList=DeviceList.NONE; deviceTicket=null; deviceTarget=null; freshTexts.clear(); if(devicePanel!=null) devicePanel.redact(); }
    private boolean devicesCurrent() { return deviceList!=DeviceList.NONE && deviceTicket!=null && epoch.current(deviceTicket) && deviceTarget==target && panelFree(); }
    /** Whatever the open list shows has been seen. The dots stay until it is closed. */
    private void seeTexts() {
        if(deviceList!=DeviceList.INBOX) return; List<DeviceInbox.Item> shown=new ArrayList<>();
        for(DeviceInbox.Item item:devices().account().inbox().items()) if(item.fresh) { shown.add(item); freshTexts.add(item.id); }
        if(!shown.isEmpty()) devices().account().markSeen(shown);
    }
    /** A tap on a text that came: into the Buffer while it is on, into the app while it is off. Opening the list has marked it read. */
    private void selectText(DeviceInbox.Item item) { useText(item,buffer.isEnabled()); }
    private void otherText(DeviceInbox.Item item) { useText(item,!buffer.isEnabled()); }
    private void useText(DeviceInbox.Item item,boolean toBuffer) {
        if(!isInputViewShown() || !devicesCurrent()) return;
        if(devices().account().inbox().find(item.id)==null) { notice("这条已经删除了。"); return; }
        String text=devices().account().inbox().text(item); if(text==null) { notice("这条读不出来。"); return; }
        if(!toBuffer) { if(commitToHost(text)) closeDevices(); else notice(R.string.item_commit_failed); render(); return; }
        if(!buffer.isEnabled()) { toggleBuffer(); if(!buffer.isEnabled() || !devicesCurrent()) return; }
        ExplicitClipboardImport.Outcome outcome=ExplicitClipboardImport.read(buffer,this::devicesCurrent,() -> text);
        if(outcome==ExplicitClipboardImport.Outcome.IMPORTED) { invalidatePlugin(); closeDevices(); notice("已加入缓冲区，确认后再上屏"); }
        else if(outcome==ExplicitClipboardImport.Outcome.TOO_LARGE) notice(text.length()>BufferSession.MAX_CHARACTERS?"这段有 "+text.codePointCount(0,text.length())+" 字，缓冲区放不下。可以在 App 的“插件 → 信箱”里打开，复制全文。":getString(R.string.buffer_limit));
        render();
    }
    private void deleteText(DeviceInbox.Item item) { if(isInputViewShown() && devicesCurrent()) devices().account().delete(java.util.Collections.singletonList(item),done -> { if(!done) notice("删除未完成，请重试"); }); }

    /** The plane key: all of the Buffer to the user's computer. Without one to send to it inserts, as before. */
    private void planeTapped() {
        KeyboardDevices.Sending now=devices().sending(); if(!now.ready()) { insert(false); return; }
        if(sending) return;
        if(now.computers.isEmpty()) { notice(KeyboardDevices.READING); refreshedAt=0; refreshDevices(); }
        else if(now.direct==null) openDevices(DeviceList.COMPUTERS); else sendTo(now.direct);
    }
    private void planeHeld() {
        KeyboardDevices.Sending now=devices().sending(); if(!now.ready()) insert(true); else if(now.computers.isEmpty()) planeTapped(); else openDevices(DeviceList.COMPUTERS);
    }
    private void sendTo(DeviceState.Device computer) {
        if(!isInputViewShown() || sending || !canPasteClipboard()) return;
        final boolean answer=activePlugin!=null; final PluginSession.Snapshot result=pluginSession.snapshot(buffer); final BufferSession.Capture source=buffer.capture();
        if(source==null || answer && result.status!=PluginSession.Status.READY) return;
        final String text=answer?result.output:source.text,plugin=activePlugin; if(text.isEmpty()) return;
        final UserAccount account=devices().account(); final boolean ai=answer?aiWrote(result):returned!=null && account.unsent.peek().ai && buffer.beginsWith(returned);
        if(returned!=null) { account.unsent.poll(); returned=null; }
        closeDevices(); cancelChord(); appearanceOpen=false; sending=true; final Outgoing mine=outgoing=new Outgoing(source);
        final Runnable slow=() -> { if(sending && isInputViewShown()) notice("正在发送到“"+computer.name+"”…"); }; main.postDelayed(slow,1_000);
        devices().send(text,ai?"AI 生成":"",computer.id,(outcome,message) -> {
            main.removeCallbacks(slow); sending=false; outgoing=null;
            if(outcome==UserAccount.Outcome.REFUSED && mine.left) account.unsent.add(new KeyboardDevices.Unsent(text,ai));
            if(destroyed) return;
            // The Buffer lets go of it only once it has been handed over, and keeps what was written behind it meanwhile. It stays open: another sentence often follows.
            if(outcome!=UserAccount.Outcome.REFUSED && java.util.Objects.equals(plugin,activePlugin) && (!answer || !buffer.isCurrent(source) || text.equals(pluginSession.snapshot(buffer).output)) && buffer.acknowledgeBeginning(source)) { invalidatePlugin(); if(!retained.isEmpty()) retryRetained(); }
            if(outcome==UserAccount.Outcome.SENT) { sentMark=true; if(insertNext!=null) insertNext.announceForAccessibility(message); main.removeCallbacks(endSentMark); main.postDelayed(endSentMark,1_200); }
            else notice(message);
            if(isInputViewShown()) putBack();
            render();
        });
        render();
    }
    /**
     * A text that was refused after its field had been left comes back into the Buffer of the next field that may
     * have one, if that is empty. It never goes into the app by itself, and stays until the user does something with it.
     */
    private void putBack() {
        settleReturned(); java.util.ArrayDeque<KeyboardDevices.Unsent> unsent=devices().account().unsent;
        if(returned!=null || unsent.isEmpty() || !ownsTarget() || !buffer.isPermitted() || privateField || directOnly || buffer.blockCount()!=0 || activePlugin!=null || pending!=0 || snapshot.composing() || !retained.isEmpty() || chords!=null && chords.isChordActive()) return;
        buffer.setEnabled(true); if(buffer.replaceImported(unsent.peek().text)) returned=buffer.capture(); else unsent.poll();
    }
    /** Once the user has used, changed or deleted it, it is an ordinary text in the Buffer. */
    private void settleReturned() { if(returned!=null && !buffer.isCurrent(returned)) { devices().account().unsent.poll(); returned=null; } }
    private void renderDevices() {
        KeyboardDevices.Sending now=devices().sending(); boolean ready=now.ready(); KeyButton plane=(KeyButton)insertNext;
        plane.icon(sentMark?KeyboardIcon.CHECK:KeyboardIcon.PAPER_PLANE); if(ready && sending) plane.setEnabled(false);
        plane.setContentDescription(!ready?getString(R.string.insert_next):now.direct==null?"发送到电脑":"发送到“"+now.direct.name+"”");
        mailboxRibbon.setVisibility(deviceList==DeviceList.NONE?View.GONE:View.VISIBLE); if(deviceList==DeviceList.NONE) return;
        mailboxRibbon.render(theme,deviceList==DeviceList.COMPUTERS?"computers":"inbox");
        if(deviceList==DeviceList.COMPUTERS) devicePanel.computers(now.computers,now.direct,ready?now.computers.isEmpty()?KeyboardDevices.READING:"":now.kind==KeyboardDevices.Sending.Kind.HIDDEN?KeyboardDevices.SIGN_IN_FIRST:now.reason,theme);
        else { String trouble=devices().trouble(); boolean empty=devices().account().inbox().items().isEmpty(); devicePanel.inbox(devices().account().inbox(),freshTexts,trouble!=null?trouble:empty?devices().empty():"",theme,buffer.isEnabled()); }
    }
    /** A computer picked on the page 电脑. Held from the plane key, the list is only there with something to send. */
    private CapsuleNotes notes() { if(notes==null) notes=new CapsuleNotes(this); return notes; }
    /** A page of 胶囊, from its ribbon. */
    private void showCapsule(String page) { capsulePage=page; if(clipboardOpen) render(); else openClipboard(); }
    /** 存进胶囊: keeps a text as a note. Says what happened; the text stays where it was. */
    private boolean keepNote(String title,String text) {
        if(!CapsuleNotes.valid(text)) { notice(R.string.capsule_buffer_empty); return false; }
        CapsuleNotes.Result result=notes().add(title,text,System.currentTimeMillis());
        notice(result==CapsuleNotes.Result.SAVED?R.string.capsule_kept:result==CapsuleNotes.Result.FULL?R.string.capsule_full:R.string.capsule_unavailable);
        if(clipboardOpen) noteList=notes().load();
        return result==CapsuleNotes.Result.SAVED;
    }
    /** The Buffer's text as it stands, kept as a note. Nothing leaves the Buffer. */
    private void keepBuffer() {
        if(!ownsTarget() || privateField || pending!=0 || snapshot.composing()) return;
        keepNote(null,buffer.isEnabled()?buffer.text():""); render();
    }
    private void keepClipboard(String id) {
        if(!clipboardCurrent()) return;
        for(TextClipboardHistory.Entry entry:clipboardHistory.entries()) if(entry.id.equals(id)) { keepNote(null,entry.text); render(); return; }
    }
    private void keepText(DeviceInbox.Item item) {
        if(!devicesCurrent()) return;
        String text=devices().account().inbox().text(item); if(text==null) { notice("这条读不出来。"); return; }
        DeviceInbox.Preview preview=devices().account().inbox().preview(item);
        keepNote(preview==null || preview.title.length()>CapsuleNotes.MAX_TITLE?null:preview.title,text); render();
    }
    private CapsuleNotes.Note note(String id) { for(CapsuleNotes.Note note:noteList) if(note.id.equals(id)) return note; return null; }
    /** A tap on a note: into the Buffer while it is on, into the app while it is off. */
    private void selectNote(String id) { useNote(id,buffer.isEnabled()); }
    private void otherNote(String id) { useNote(id,!buffer.isEnabled()); }
    private void useNote(String id,boolean toBuffer) {
        CapsuleNotes.Note note=note(id); if(!isInputViewShown() || !clipboardCurrent() || note==null) return;
        if(!toBuffer) { if(commitToHost(note.text)) closeClipboard(); else notice(R.string.item_commit_failed); render(); return; }
        if(!buffer.isEnabled()) { toggleBuffer(); if(!buffer.isEnabled() || !clipboardCurrent()) return; }
        ExplicitClipboardImport.Outcome outcome=ExplicitClipboardImport.read(buffer,this::clipboardCurrent,() -> note.text);
        if(outcome==ExplicitClipboardImport.Outcome.IMPORTED) { invalidatePlugin(); closeClipboard(); notice(R.string.clipboard_pasted); }
        else if(outcome==ExplicitClipboardImport.Outcome.TOO_LARGE) notice(R.string.buffer_limit);
        render();
    }
    /** 编辑: the note's text goes into an empty Buffer, where the keys change it; 存回笔记 in the Buffer's lower row writes it back. */
    private void editNote(String id) {
        CapsuleNotes.Note note=note(id); if(!isInputViewShown() || !clipboardCurrent() || note==null) return;
        if(buffer.isEnabled() && buffer.blockCount()!=0) { notice(R.string.capsule_edit_busy); return; }
        if(!buffer.isEnabled()) { toggleBuffer(); if(!buffer.isEnabled() || !clipboardCurrent()) return; }
        ExplicitClipboardImport.Outcome outcome=ExplicitClipboardImport.read(buffer,this::clipboardCurrent,() -> note.text);
        if(outcome==ExplicitClipboardImport.Outcome.IMPORTED) { invalidatePlugin(); closePanels(); editingNote=note.id; }
        else if(outcome==ExplicitClipboardImport.Outcome.TOO_LARGE) notice(R.string.buffer_limit);
        render();
    }
    /** 存回笔记: what the Buffer holds becomes the note's text, and the Buffer is emptied. Nothing goes into the app. */
    private void saveNoteBack() {
        if(editingNote==null || !ownsTarget() || !buffer.isEnabled() || pending!=0 || snapshot.composing()) return;
        String text=buffer.text(); if(!CapsuleNotes.valid(text)) { notice(R.string.capsule_buffer_empty); return; }
        CapsuleNotes.Result result=notes().update(editingNote,null,text,System.currentTimeMillis());
        if(result==CapsuleNotes.Result.SAVED) { editingNote=null; clearBuffer(); notice(R.string.capsule_saved_back); }
        else if(result==CapsuleNotes.Result.INVALID) { editingNote=null; notice(R.string.capsule_note_gone); }
        else notice(R.string.capsule_unavailable);
        render();
    }
    private void deleteNote(String id) {
        if(!clipboardCurrent()) return;
        if(notes().remove(id)!=CapsuleNotes.Result.SAVED) notice(R.string.capsule_unavailable);
        if(id.equals(editingNote)) editingNote=null; noteList=notes().load(); render();
    }
    private void sendFromList(DeviceState.Device computer) {
        // Without a Buffer there is nothing to send yet: it is turned on, with the keys, to write in.
        if(!buffer.isEnabled()) { closePanels(); toggleBuffer(); render(); return; }
        if(buffer.blockCount()==0) { notice("先在缓冲区里写好字，再发送。"); return; } if(!insertNext.isEnabled()) return;
        sendTo(computer);
    }
    private void deleteHostOrBuffer() {
        if(!ownsTarget()) return;
        if(buffer.isEnabled()) buffer.deleteLastBlock();
        else {
            CharSequence selected=target.getSelectedText(0);
            if(selected!=null && selected.length()>0) { expect(Math.min(selectionStart,selection)); target.commitText("",1); }
            else {
                CharSequence before=target.getTextBeforeCursor(2,0);
                int units=before!=null && before.length()>0 ? Character.charCount(Character.codePointBefore(before,before.length())) : 1;
                expect(selection>0 ? Math.max(0,selection-units) : 0); target.deleteSurroundingTextInCodePoints(1,0);
            }
        }
    }
    private void enter() {
        if(!ready) { returnHostOrBuffer(); return; }
        dispatch(() -> state().composing() ? literal("") : new Result(RimeEngine.Snapshot.EMPTY,"",false,2));
    }
    private void returnHostOrBuffer() {
        if(!ownsTarget()) return;
        if(buffer.isEnabled()) { if(activePlugin!=null) { if(pluginSession.snapshot(buffer).status==PluginSession.Status.READY) insertPluginResult(); else if(!"translate".equals(activePlugin)) runPlugin(); } else insertNow(false); }
        else if(!sendDefaultEditorAction(true)) deliver("\n",false);
    }
    private void settleAndSwitch(Runnable change) {
        cancelChord();
        if(!retained.isEmpty()) return;
        if(!ready) { change.run(); render(); return; }
        // Route settlement before applying the new mode; subsequent keys queue after it.
        dispatch(() -> literal(""));
        change.run();
        final String selected=effectiveSchema();
        final RimeSchemeStore.Selection imported=importedScheme;
        final InputEpoch.Ticket ticket=epoch.issue();
        EngineWorker.QUEUE.execute(() -> {
            if(!epoch.current(ticket)) return;
            try { if(session!=0) selectRuntimeSchema(imported,selected,ticket); }
            catch(Exception | LinkageError failure) {
                android.util.Log.e("RIMES","Cannot switch input scheme",failure);
                main.post(() -> { if(epoch.current(ticket)) engineFailure(); });
            }
        });
        render();
    }
    private void select(int index) {
        if(chords!=null && chords.isChordActive()) return;
        if(pending!=0 || !ready || index>=snapshot.candidates.size()) return;
        final int absolute=snapshot.pageStart+index;
        dispatch(() -> Result.state(engine.selectCandidate(session,absolute)));
    }
    private void page(boolean forward) {
        if(pending==0 && snapshot.composing()) dispatch(() -> Result.state(engine.processKey(session,forward?0xff56:0xff55)));
    }
    private void notice(int message) { notice(getString(message)); }
    private void notice(String message) { if(message!=null && !message.isEmpty()) Toast.makeText(this,message,message.length()>20?Toast.LENGTH_LONG:Toast.LENGTH_SHORT).show(); }

    private Result replaceNineKey(String raw) {
        engine.clearComposition(session);
        RimeEngine.Snapshot after=RimeEngine.Snapshot.EMPTY;
        for(int key:raw.codePoints().toArray()) after=engine.processKey(session,key);
        return Result.state(after);
    }
    private void chooseSpelling(int index) {
        if(pending!=0 || index>=spellingChoices.size()) return;
        String raw=spellings.select(spellingChoices.get(index),snapshot.raw);
        if(raw==null) return;
        dispatch(() -> replaceNineKey(raw));
    }
    private void chooseLayout(String selected) {
        if(settings.customLayoutRevision()==null && selected.equals(layout) && (!selected.equals("nineKey") || schema.equals("rimes_pinyin"))
                && (importedScheme==null || selected.equals(nineKeyEngine()?"nineKey":"qwerty"))) return;
        settleAndSwitch(() -> {
            changeSettingsPair(() -> settings.setLayout(selected)); numeric=false; symbols=false; emoji=false; resetShift();
            if(selected.equals("nineKey")) english=false;
            if(chordLayout()) english=false;
        });
    }
    private void typeChord(String code) {
        if(code.isEmpty() || !ownsTarget() || !ready) return;
        invalidatePlugin();
        final boolean chinese=!english && !directOnly && !uppercase;
        final String literalCode=uppercase?code.toUpperCase(Locale.ROOT):code;
        dispatch(() -> {
            if(!chinese) return literal(literalCode);
            RimeEngine.Snapshot after=state(); StringBuilder committed=new StringBuilder();
            if(after.raw.length()+code.length()>128) return Result.state(after);
            for(int key:code.codePoints().toArray()) {
                after=engine.processKey(session,key); committed.append(after.commit);
                if(!after.handled && after.commit.isEmpty()) committed.appendCodePoint(key);
            }
            return new Result(after,committed.toString(),true,0);
        });
    }
    private void toggleLanguage() {
        settleAndSwitch(() -> { english=!english; resetShift(); punctuationOpen=false; });
    }
    private void resetShift() { uppercase=false; ordinaryShift.reset(); }
    private void toggleOrdinaryShift(boolean hold) {
        settleAndSwitch(() -> {
            if(hold) ordinaryShift.hold(); else ordinaryShift.tap(android.os.SystemClock.uptimeMillis());
            uppercase=ordinaryShift.uppercase();
        });
    }
    private void toggleBuffer() {
        if(pending!=0 || snapshot.composing() || !retained.isEmpty()) return;
        cancelChord(); buffer.setEnabled(!buffer.isEnabled());
        if(!buffer.isEnabled()) { cancelPlugin(); pluginSession.clear(); activePlugin=null; pluginSettingsOpen=false; editingNote=null; }
        else {
            // It comes back with the tool it was last used with, kept across the keyboard's process; a tool that left the user's list is not brought back.
            String tool=settings.bufferTool();
            if(tool!=null && canSelectPlugin() && assistants.snapshot().entrance.contains(tool) && pluginInstalled(tool) && !(AssistantSettings.isPreset(tool) && assistants.snapshot().preset(tool)==null)) { activePlugin=tool; pluginSession.select(tool); }
        }
        render();
    }
    /** The layout in use is a checked copy of its own; editing a draft never changes the keyboard. */
    private void loadCustomLayout() {
        String revision=settings.customLayoutRevision();
        if(java.util.Objects.equals(revision,customLayoutRevision) || keys==null) return;
        customLayoutRevision=revision; if(layoutStore==null) layoutStore=new KeyboardLayoutStore(this);
        keys.custom(revision==null?null:layoutStore.load().active);
    }
    private void toggleNumbers() {
        settleAndSwitch(() -> { numeric=!numeric; numberPageFresh=numeric; symbols=false; emoji=false; punctuationOpen=false; });
    }
    private KeyboardLayout.Mode visibleMode() {
        return emoji?KeyboardLayout.Mode.EMOJI:numeric?(symbols?KeyboardLayout.Mode.SYMBOLS:KeyboardLayout.Mode.NUMERIC)
                :nineKeyVisible()?KeyboardLayout.Mode.NINE_KEY:KeyboardLayout.Mode.QWERTY;
    }
    private PetDrawable bufferPet,candidatePet;
    private PetDrawable.State petState() {
        if(activePlugin==null || !buffer.isEnabled()) return PetDrawable.State.IDLE; PluginSession.Snapshot state=pluginSession.snapshot(buffer);
        switch(state.status) { case RUNNING:return state.output.isEmpty()?PetDrawable.State.WAITING:PetDrawable.State.STREAMING; case READY:return PetDrawable.State.READY; case ERROR:return PetDrawable.State.FAILED; default:return PetDrawable.State.IDLE; }
    }
    /** An AI wrote what stands in the output line; the bundled dictionary did not. */
    private boolean aiWrote(PluginSession.Snapshot state) { return !state.output.isEmpty() && (!"translate".equals(activePlugin) || cometProfile.remote(activePlugin)); }
    private void cycleTheme() {
        cancelChord();
        settings.setTheme(KeyboardTheme.next(settings.getTheme(),settings.petRotation()).id);
    }
    private void toggleAppearance() {
        if(appearanceOpen || statsOpen) leavePanel(); else openKeyboardSettings();
    }
    private final SpaceKeyTouch.Listener spaceListener=new SpaceKeyTouch.Listener() {
        public void begin() {
            spaceTarget=target;spaceTicket=epoch.issue();spaceRaw=snapshot.raw;
            spaceCandidate=snapshot.composing()?Math.max(0,snapshot.highlighted):-1;
        }
        public void cancel() {
            spaceCandidate=-1;spaceTarget=null;spaceTicket=null;spaceRaw="";
            for(Button candidate:candidates) candidate.setSelected(false);
        }
        public void action(org.scholay.rimes.core.SpaceGesture.Kind kind,int delta) {
            if(spaceTicket==null || !epoch.current(spaceTicket) || spaceTarget!=target || !ownsTarget() || privateField) return;
            switch(kind) {
                case PICK:
                    if(pending==0 && snapshot.composing() && snapshot.raw.equals(spaceRaw) && !snapshot.candidates.isEmpty()) {
                        spaceCandidate=Math.max(0,Math.min(snapshot.candidates.size()-1,Math.max(0,spaceCandidate)+delta));
                        render(); if(spaceCandidate<candidates.size()) candidateScroll.scrollTo(Math.max(0,candidates.get(spaceCandidate).getLeft()-dp(24)),0);
                    }
                    break;
                case PAGE:
                    if(snapshot.composing() && snapshot.raw.equals(spaceRaw)) { spaceCandidate=0;page(delta>0); }
                    break;
                case CONFIRM:
                    if(spaceCandidate>=0 && snapshot.raw.equals(spaceRaw)) {
                        if(pending==0) select(spaceCandidate);
                        else { deferredSpaceIndex=spaceCandidate;deferredSpaceTarget=target;deferredSpaceTicket=spaceTicket;deferredSpaceRaw=spaceRaw; }
                    }
                    break;
                case CURSOR:
                    if(!buffer.isEnabled() && !snapshot.composing() && pending==0) {
                        InputConnection current=target;int key=delta<0?android.view.KeyEvent.KEYCODE_DPAD_LEFT:android.view.KeyEvent.KEYCODE_DPAD_RIGHT;
                        for(int i=0;i<Math.min(32,Math.abs(delta)) && current==target && ownsTarget();i++) {
                            current.sendKeyEvent(new android.view.KeyEvent(android.view.KeyEvent.ACTION_DOWN,key));
                            current.sendKeyEvent(new android.view.KeyEvent(android.view.KeyEvent.ACTION_UP,key));
                        }
                    }
                    break;
                case OPEN_BUFFER: case CLOSE_BUFFER:
                    if(pending!=0 || snapshot.composing() || !retained.isEmpty() || !buffer.isPermitted()) break;
                    boolean open=kind==org.scholay.rimes.core.SpaceGesture.Kind.OPEN_BUFFER;
                    cancelPlugin();pluginSession.clear();activePlugin=null;pluginSettingsOpen=false;buffer.setEnabled(open);render();break;
                case IMPORT_BUFFER: importFieldToBuffer();break;
                default:break;
            }
        }
    };
    private void confirmDeferredSpace() {
        if(deferredSpaceIndex<0 || pending!=0) return;
        int index=deferredSpaceIndex; deferredSpaceIndex=-1;
        if(deferredSpaceTicket!=null && epoch.current(deferredSpaceTicket) && deferredSpaceTarget==target && ownsTarget()
                && deferredSpaceRaw.equals(snapshot.raw) && retained.isEmpty() && snapshot.composing()) select(index);
        deferredSpaceTicket=null;deferredSpaceTarget=null;
    }
    private void importFieldToBuffer() {
        if(!ownsTarget() || privateField || directOnly || !buffer.isPermitted() || pending!=0 || snapshot.composing() || !retained.isEmpty()) return;
        InputConnection connection=target;InputEpoch.Ticket ticket=epoch.issue();
        android.view.inputmethod.ExtractedTextRequest request=new android.view.inputmethod.ExtractedTextRequest();
        request.hintMaxChars=BufferSession.MAX_CHARACTERS+1;request.hintMaxLines=1024;
        android.view.inputmethod.ExtractedText result=connection.getExtractedText(request,0);
        if(connection!=target || !epoch.current(ticket) || !ownsTarget() || privateField) return;
        if(result==null || result.text==null || result.startOffset!=0 || result.partialStartOffset>=0
                || result.text.length()==0 || result.text.length()>BufferSession.MAX_CHARACTERS) {
            Toast.makeText(this,"当前输入框不支持读取完整文字，或文字超过 16 KiB",Toast.LENGTH_SHORT).show();return;
        }
        String text=result.text.toString();
        // Validate on a temporary session so a rejected import leaves the old draft untouched.
        BufferSession preview=new BufferSession();preview.beginTarget(true);preview.setEnabled(true);
        if(!preview.replaceImported(text)) return;
        cancelPlugin();pluginSession.clear();activePlugin=null;pluginSettingsOpen=false;
        buffer.setEnabled(true);buffer.replaceImported(text);render();
    }

    private final KeyboardSurface.Handler keyHandler=new KeyboardSurface.Handler() {
        @Override public String label(KeyboardLayout.Key key) {
            switch(key.action) {
                case TEXT:
                    if(nineKeyVisible()) return new String[]{"@#","ABC","DEF","GHI","JKL","MNO","PQRS","TUV","WXYZ"}[Integer.parseInt(key.text)-1];
                    return uppercase && !numeric && !emoji?key.text.toUpperCase(Locale.ROOT):key.text;
                case SHIFT: return ordinaryShift.locked()?"⇪":"⇧";
                case DELETE: return "⌫";
                case RETURN: return returnLabel();
                case NUMBERS: return numeric || emoji?(nineKeyEngine() && !english && !directOnly?"拼音":"ABC"):"123";
                case SYMBOLS: return numeric && symbols?"123":nineKeyVisible()?"符号":"#+=";
                case LANGUAGE: return english || directOnly?"英":"中";
                case EMOJI: return emoji?"ABC":"☺";
                case BUFFER: return "缓冲区";
                case SPACE: return english || directOnly?"space":"空格";
                case RESET: return "重输";
                case PUNCTUATION: return key.text.isEmpty()?"":chinesePages()?(key.text.equals(",")?"，":"。"):key.text;
                default: throw new IllegalStateException();
            }
        }
        @Override public String description(KeyboardLayout.Key key) {
            switch(key.action) {
                case TEXT: return nineKeyVisible()?key.text.equals("1")?snapshot.composing()?"九键 1 分隔音节":"九键 1 符号":"九键 "+key.text+" "+label(key):!uppercase && !numeric && !emoji?key.text:label(key);
                case SHIFT: return "Shift";
                case DELETE: return getString(R.string.backspace);
                case RETURN: return getString(R.string.enter);
                case NUMBERS: return "数字与字母";
                case SYMBOLS: return "符号页";
                case LANGUAGE: return "中英切换";
                case EMOJI: return "表情";
                case BUFFER: return getString(buffer.isEnabled()?R.string.buffer_on:R.string.buffer_off);
                case SPACE: return getString(R.string.space);
                case RESET: return "重输，清除未完成的拼音";
                case PUNCTUATION: return key.text.isEmpty()?"中文标点":label(key);
                default: throw new IllegalStateException();
            }
        }
        @Override public boolean enabled(KeyboardLayout.Key key) {
            if(key.action==KeyboardLayout.Action.LANGUAGE) return !directOnly;
            if(key.action==KeyboardLayout.Action.BUFFER) return bufferButton.isEnabled();
            return true;
        }
        @Override public boolean selected(KeyboardLayout.Key key) {
            return key.action==KeyboardLayout.Action.SHIFT && uppercase || key.action==KeyboardLayout.Action.BUFFER && buffer.isEnabled()
                    || key.action==KeyboardLayout.Action.RETURN && returnSelected();
        }
        @Override public void onAlternate(String text) { countKey(); punctuate(text); }
        @Override public void onMark(String mark) { countKey(); punctuationOpen=false; punctuate(mark); }
        @Override public DeleteRepeatTouch.ClearGesture clearGesture() { return heldClear; }
        @Override public SpaceKeyTouch.Listener spaceGestures() { return spaceListener; }
        @Override public boolean shiftLocked() { return ordinaryShift.locked(); }
        @Override public void holdShift() { toggleOrdinaryShift(true); }
        @Override public boolean canRepeatDelete() { return RimesInputMethodService.this.canRepeatDelete(); }
        @Override public void press(KeyboardLayout.Key key) {
            boolean opened=punctuationOpen;
            switch(key.action) { case TEXT: case SPACE: case DELETE: case RETURN: case PUNCTUATION: countKey(); break; default: break; }
            if(punctuationOpen) { punctuationOpen=false; render(); }
            switch(key.action) {
                case TEXT:
                    if(nineKeyVisible() && key.text.equals("1")) { nineKeyOne(opened); break; }
                    String text=uppercase && !numeric && !emoji?key.text.toUpperCase(Locale.ROOT):key.text;
                    // A sentence mark typed first is a one-shot number-page visit.
                    boolean oneShot=numeric && numberPageFresh && chinesePages() && retained.isEmpty() && PunctuationLayout.returnsToLetters(text);
                    numberPageFresh=false;
                    // Own layouts carry marks of every kind; no full-width one is pinyin.
                    if(chinesePages() && text.codePointAt(0)>127) punctuate(text); else type(text);
                    if(!numeric && !emoji && ordinaryShift.consumeLetter(key.text)) { uppercase=false; render(); }
                    if(oneShot) { numeric=false; symbols=false; render(); }
                    break;
                case SHIFT: toggleOrdinaryShift(false); break;
                case DELETE: delete(); break;
                case RETURN: enter(); break;
                case NUMBERS:
                    if(emoji) settleAndSwitch(() -> { emoji=false; numeric=false; }); else toggleNumbers(); break;
                case SYMBOLS: settleAndSwitch(() -> { symbols=!symbols || !numeric; numberPageFresh|=!numeric; numeric=true; emoji=false; }); break;
                case LANGUAGE: toggleLanguage(); break;
                case EMOJI: settleAndSwitch(() -> { emoji=!emoji; numeric=false; }); break;
                case SPACE: type(" "); break;
                case RESET: clearComposition(); break;
                case BUFFER: toggleBuffer(); break;
                case PUNCTUATION: punctuate(label(key)); break;
                default: throw new IllegalStateException();
            }
        }
    };
    private boolean returnSelected() {
        if(snapshot.composing() || busyVisible()) return false;
        if(buffer.isEnabled()) return activePlugin==null?buffer.blockCount()>0:pluginSession.snapshot(buffer).status==PluginSession.Status.READY;
        EditorInfo info=getCurrentInputEditorInfo();
        if(info==null || (info.imeOptions&EditorInfo.IME_FLAG_NO_ENTER_ACTION)!=0) return false;
        switch(info.imeOptions&EditorInfo.IME_MASK_ACTION) {
            case EditorInfo.IME_ACTION_SEARCH:
            case EditorInfo.IME_ACTION_GO:
            case EditorInfo.IME_ACTION_SEND:
            case EditorInfo.IME_ACTION_NEXT:
            case EditorInfo.IME_ACTION_DONE: return true;
            default: return false;
        }
    }
    private String returnLabel() {
        if(snapshot.composing()) return "原码";
        if(buffer.isEnabled()) return activePlugin==null?"插入":pluginSession.snapshot(buffer).status==PluginSession.Status.READY?"发送":pluginSession.snapshot(buffer).status==PluginSession.Status.RUNNING?"处理中":"translate".equals(activePlugin)?"翻译":"执行";
        EditorInfo info=getCurrentInputEditorInfo();
        if(info==null || (info.imeOptions&EditorInfo.IME_FLAG_NO_ENTER_ACTION)!=0) return "换行";
        switch(info.imeOptions&EditorInfo.IME_MASK_ACTION) {
            case EditorInfo.IME_ACTION_SEARCH: return "搜索";
            case EditorInfo.IME_ACTION_GO: return "前往";
            case EditorInfo.IME_ACTION_SEND: return "发送";
            case EditorInfo.IME_ACTION_NEXT: return "下一项";
            case EditorInfo.IME_ACTION_DONE: return "完成";
            default: return "换行";
        }
    }
    @Override public View onCreateInputView() {
        keyboard=new KeyboardRoot(this); keyboard.setOrientation(LinearLayout.VERTICAL);
        if(Build.VERSION.SDK_INT>=29) keyboard.setForceDarkAllowed(false);
        keyboard.setLayoutDirection(View.LAYOUT_DIRECTION_LTR); chromeButtons.clear(); chordControls.clear();
        keyboard.setPadding(dp(5),dp(5),dp(5),dp(5));
        keyboard.addOnLayoutChangeListener((v,l,t,r,b,ol,ot,or,ob) -> { if(r-l!=or-ol) render(); });
        keyboard.setOnApplyWindowInsetsListener((view,insets) -> {
            int left,right,bottom;
            if(Build.VERSION.SDK_INT>=30) {
                android.graphics.Insets safe=insets.getInsets(WindowInsets.Type.systemBars()|WindowInsets.Type.displayCutout());
                left=safe.left; right=safe.right; bottom=safe.bottom;
            } else { left=insets.getSystemWindowInsetLeft(); right=insets.getSystemWindowInsetRight(); bottom=insets.getSystemWindowInsetBottom(); }
            view.setPadding(dp(5)+left,dp(5),dp(5)+right,dp(5)+bottom); return insets;
        });
        preedit=new TextView(this); preedit.setSingleLine(true); preedit.setTextSize(13); preedit.setGravity(Gravity.CENTER_VERTICAL);
        preedit.setPadding(dp(8),0,dp(8),0); keyboard.addView(preedit,new LinearLayout.LayoutParams(-1,dp(28)));
        bufferRow=new LinearLayout(this); bufferRow.setOrientation(LinearLayout.VERTICAL);
        LinearLayout.LayoutParams bufferParams=new LinearLayout.LayoutParams(-1,dp(landscape()?60:76)); bufferParams.bottomMargin=dp(4); keyboard.addView(bufferRow,bufferParams);
        int railHeight=landscape()?28:36;
        LinearLayout input=row(bufferRow,railHeight); bufferTop=input;
        bufferPet=new PetDrawable(this); candidatePet=new PetDrawable(this);
        themeButton=button(input,theme.glyph,this::cycleTheme,0); fixedWidth(themeButton,32); gapRight(themeButton,4);
        themeButton.setTag("keyboard.pet.buffer"); KeyboardPetButton.configure(themeButton,this::cycleTheme,this::toggleAppearance);
        bufferRail=new BufferRail(this); input.addView(bufferRail,new LinearLayout.LayoutParams(0,-1,1));
        insertNext=button(input,"↑",this::planeTapped,0); fixedWidth(insertNext,32); gapLeft(insertNext,4);
        ((KeyButton)insertNext).icon(KeyboardIcon.PAPER_PLANE); ((KeyButton)insertNext).appearance(false,false,true); insertNext.setContentDescription(getString(R.string.insert_next)); insertNext.setOnLongClickListener(v -> { planeHeld(); return true; });
        bufferSendTouch=new BufferSendTouch(insertNext,value -> bufferRail.sendProgress(devices().sending().ready()?0:value),() -> {
            final InputConnection connection=target;final InputEpoch.Ticket ticket=epoch.issue();final BufferSession.Capture captured=buffer.capture();
            return () -> { if(connection==target && epoch.current(ticket) && ownsTarget() && buffer.isCurrent(captured) && pending==0 && !snapshot.composing()) planeHeld(); };
        });
        LinearLayout details=new LinearLayout(this); bufferBottom=details; bufferRow.addView(details,new LinearLayout.LayoutParams(-1,dp(railHeight)));
        // With the column folded away this button shows the tool in use and unfolds the column; held, it opens the tool's settings.
        toolButton=button(details,"工具",() -> setToolsOpen(true),0); fixedWidth(toolButton,32); gapRight(toolButton,4); toolButton.icon(KeyboardIcon.STACK_LAYERS); toolButton.appearance(false,false,true); toolButton.setTag("keyboard.buffer.tool"); shownTool=null;
        toolButton.setOnLongClickListener(view -> { if(toolButton.isEnabled()) openPluginSettings(activePlugin); return true; });
        metrics=new TextView(this); metrics.setGravity(Gravity.CENTER); metrics.setSingleLine(true); metrics.setAutoSizeTextTypeUniformWithConfiguration(9,landscape()?13:14,1,android.util.TypedValue.COMPLEX_UNIT_SP); metrics.setPadding(dp(6),0,dp(6),0); metrics.setOnClickListener(v -> openStats());
        metrics.setTypeface(android.graphics.Typeface.create("sans-serif-medium",android.graphics.Typeface.NORMAL)); details.addView(metrics,new LinearLayout.LayoutParams(0,-1,1));
        pluginRunButton=button(details,"执行",this::runOrCancelPlugin,0); fixedWidth(pluginRunButton,32); gapLeft(pluginRunButton,4); pluginRunButton.icon(KeyboardIcon.PLAY);
        // Only while a note is being changed in the Buffer.
        noteBack=(KeyButton)button(details,getString(R.string.capsule_save_back),this::saveNoteBack,0); fixedWidth(noteBack,84); gapLeft(noteBack,4); noteBack.appearance(false,false,true); noteBack.setTag("keyboard.buffer.note"); noteBack.setVisibility(View.GONE);
        candidateRow=row(keyboard,32);
        layoutButton=button(candidateRow,theme.glyph,this::cycleTheme,0); fixedWidth(layoutButton,32); gapRight(layoutButton,4);
        layoutButton.setTag("keyboard.pet.candidate"); KeyboardPetButton.configure(layoutButton,this::cycleTheme,this::toggleAppearance);
        previous=button(candidateRow,"‹",() -> candidatePage(false),0); fixedWidth(previous,32); ((KeyButton)previous).plain(true); previous.setContentDescription("上一页候选"); ((KeyButton)previous).icon(KeyboardIcon.CHEVRON_LEFT,16);
        candidateScroll=new HorizontalScrollView(this); candidateScroll.setFillViewport(false); candidateScroll.setHorizontalScrollBarEnabled(false);
        LinearLayout strip=new LinearLayout(this); candidateScroll.addView(strip,new HorizontalScrollView.LayoutParams(-2,-1));
        FrameLayout center=new FrameLayout(this); candidateRow.addView(center,new LinearLayout.LayoutParams(0,-1,1));
        center.addView(candidateScroll,new FrameLayout.LayoutParams(-1,-1));
        candidateMatrix=new CandidateMatrixView(this,new CandidateMatrixView.Listener() {
            public void select(org.scholay.rimes.core.CandidateMatrix.Item item) { selectMatrixCandidate(item); }
            public void more() { loadCandidateMatrix(); }
        });
        center.addView(candidateMatrix,new FrameLayout.LayoutParams(-1,-1));
        candidateMatrix.setVisibility(View.GONE);
        entries=new KeyboardEntryBar(this,new KeyboardEntryBar.Listener() {
            public void onEntryTap(KeyboardEntryBar.Entry entry) { entryTapped(entry); }
            public void onEntryHold(KeyboardEntryBar.Entry entry) { entryHeld(entry); }
        }); center.addView(entries,new FrameLayout.LayoutParams(-1,-1)); chordReadout=new ChordPreview(this); center.addView(chordReadout,new FrameLayout.LayoutParams(-1,-1)); candidates.clear();
        for(int i=0;i<CANDIDATE_SLOTS;i++) {
            final int index=i; KeyButton candidate=button(strip,"",() -> candidateTapped(index),0);
            candidate.setLayoutParams(new LinearLayout.LayoutParams(-2,-1)); candidate.fontStyle(false,20,false); candidate.plain(true);
            candidate.setMinWidth(dp(32)); candidate.setMinimumWidth(dp(32)); candidate.setPadding(dp(6),0,dp(6),0);
            gapRight(candidate,4);
            candidate.setAutoSizeTextTypeWithDefaults(TextView.AUTO_SIZE_TEXT_TYPE_NONE); candidate.setTextSize(20); candidates.add(candidate);
        }
        next=button(candidateRow,"›",() -> candidatePage(true),0); fixedWidth(next,32); ((KeyButton)next).plain(true); next.setContentDescription("下一页候选"); ((KeyButton)next).icon(KeyboardIcon.CHEVRON_RIGHT,16);
        dismissAssociations=button(candidateRow,"×",() -> { associations=java.util.Collections.emptyList(); render(); },0);
        fixedWidth(dismissAssociations,32); dismissAssociations.plain(true); dismissAssociations.setContentDescription("收起联想"); dismissAssociations.setTag("keyboard.associations.close"); dismissAssociations.setVisibility(View.GONE);
        expandCandidates=button(candidateRow,"⌃",this::toggleCandidateMatrix,0);
        fixedWidth(expandCandidates,32); expandCandidates.plain(true);
        expandCandidates.setTag("keyboard.candidates.expand");
        bufferButton=button(candidateRow,"▤",this::toggleBuffer,0);
        fixedWidth(bufferButton,32); gapLeft(bufferButton,4); ((KeyButton)bufferButton).appearance(false,false,true); ((KeyButton)bufferButton).icon(KeyboardIcon.STACK_LAYERS);
        spellingRow=new HorizontalScrollView(this); spellingRow.setHorizontalScrollBarEnabled(false); spellingRow.setTag("keyboard.nineKey.spellings"); spellingButtons.clear();
        spellingStrip=new LinearLayout(this); spellingRow.addView(spellingStrip,new HorizontalScrollView.LayoutParams(-2,-1));
        // Above the candidates, so that a syllable is chosen before a word.
        LinearLayout.LayoutParams spellingFrame=new LinearLayout.LayoutParams(-1,dp(34)); spellingFrame.bottomMargin=dp(4); keyboard.addView(spellingRow,keyboard.indexOfChild(candidateRow),spellingFrame);
        retryButton=new KeyButton(this); chromeButtons.add((KeyButton)retryButton); retryButton.setText(R.string.retry);
        retryButton.setOnClickListener(v -> { if(failed) initialize(); else retryRetained(); }); keyboard.addView(retryButton,new LinearLayout.LayoutParams(-1,dp(44)));
        surfaceContainer=new FrameLayout(this);
        keys=new KeyboardSurface(this,keyHandler); keys.applyPreferences(settings); customLayoutRevision=null; loadCustomLayout(); surfaceContainer.addView(keys,new FrameLayout.LayoutParams(-1,-1));
        chords=new ChordSurface(this,new ChordSurface.Handler() {
            public void onChord(String code) { countKey(); chordPreview=""; typeChord(code); }
            public void onKey(String text) { countKey(); type(uppercase?text.toUpperCase(Locale.ROOT):text); }
            public void onPreview(ChordGesture.Preview preview) { if(preview!=null && heldPreview==null) invalidatePlugin(); heldPreview=preview; String value=preview==null?"":preview.combined!=null?preview.combined:(preview.left==null?"":preview.left.keys)+(preview.right==null?"":preview.right.keys);
                chordPreview=value; render(); }
            public void onControl(ChordLayout.Action action) { if(action==ChordLayout.Action.DELETE) { countKey(); delete(); } else { settleAndSwitch(() -> { emoji=true; numeric=false; }); } }
            public String label(ChordLayout.Action action) { return action==ChordLayout.Action.DELETE?"⌫":"☺"; }
            public String description(ChordLayout.Action action) { return action==ChordLayout.Action.DELETE?getString(R.string.backspace):"表情"; }
            public boolean canRepeatDelete() { return RimesInputMethodService.this.canRepeatDelete(); }
        }); surfaceContainer.addView(chords,new FrameLayout.LayoutParams(-1,-1));
        boolean low=landscape(); int column=KeyboardRibbon.columnDp(getResources().getConfiguration().screenWidthDp);
        // The Buffer's tools stand beside the keys: 缓冲区 itself, the user's tools in their order, and the gear of their settings.
        toolRibbon=new KeyboardRibbon(this,"keyboard.tools",low,column); toolRibbon.opaque(false); ribbonTools=null; toolColumn=dp(column)+dp(2); toolsOpen=settings.bufferToolsOpen();
        toolsGear=toolRibbon.settings("缓冲区插件设置",() -> { if(pluginSettingsOpen) { pluginSettingsOpen=false; render(); } else openPluginSettings(activePlugin); });
        surfaceContainer.addView(toolRibbon,0,new FrameLayout.LayoutParams(dp(column),-1));
        keyboardRibbon=new KeyboardRibbon(this,"keyboard.settings",low,column);
        keyboardRibbon.item(KeyboardAppearancePanel.PETS,KeyboardIcon.PAW,"宠物与皮肤选项",() -> showSettings(KeyboardAppearancePanel.PETS));
        keyboardRibbon.item(KeyboardAppearancePanel.KEYS,KeyboardIcon.KEYBOARD,"键位与方案",() -> showSettings(KeyboardAppearancePanel.KEYS));
        statsItem=keyboardRibbon.item("stats",KeyboardIcon.CHART,"打字统计",this::openStats);
        keyboardRibbon.item(KeyboardAppearancePanel.MORE,KeyboardIcon.SLIDERS,"更多操作",() -> showSettings(KeyboardAppearancePanel.MORE));
        appearancePanel=keyboardRibbon.page(new KeyboardAppearancePanel(this,this::chooseLayout,settings::setTheme));
        appearancePanel.action("表情", "表情", () -> {
            appearanceOpen=false;
            settleAndSwitch(() -> { emoji=true; numeric=false; });
        });
        appearancePanel.schemes(schema,this::chooseSchema);
        appearancePanel.action("全部插入",getString(R.string.insert_all),() -> insert(true));
        appearancePanel.action("清空缓冲区",getString(R.string.clear),this::clearBuffer);
        appearancePanel.action(getString(R.string.capsule_keep),getString(R.string.capsule_keep),this::keepBuffer);
        appearancePanel.action("粘贴剪贴板文字",getString(R.string.clipboard_paste),this::pasteClipboard);
        appearancePanel.action("系统键盘",getString(R.string.switch_keyboard),() -> { endTarget(); getSystemService(InputMethodManager.class).showInputMethodPicker(); });
        statsPanel=keyboardRibbon.page(new TypingStatsPanel(this,new TypingStatsPanel.Listener() {
            public void insert(String text) { insertStats(text); }
            public void close() { closeStats(); render(); }
        }));
        surfaceContainer.addView(keyboardRibbon,new FrameLayout.LayoutParams(-1,-1));
        capsuleRibbon=new KeyboardRibbon(this,"keyboard.capsule",low,column);
        capsuleRibbon.item("clipboard",KeyboardIcon.CLIPBOARD,getString(R.string.clipboard_history),() -> showCapsule("clipboard"));
        capsuleRibbon.item("notes",KeyboardIcon.NOTE,getString(R.string.capsule_notes),() -> showCapsule("notes"));
        clipboardPanel=capsuleRibbon.page(new TextClipboardPanel(this,this::collectClipboard,this::selectClipboard,this::otherClipboard,this::keepClipboard,this::deleteClipboard,
                this::clearClipboardHistory,this::leavePanel));
        notesPanel=capsuleRibbon.page(new CapsuleNotesPanel(this,new CapsuleNotesPanel.Listener() {
            @Override public void select(String id) { selectNote(id); }
            @Override public void other(String id) { otherNote(id); }
            @Override public void edit(String id) { editNote(id); }
            @Override public void remove(String id) { deleteNote(id); }
            @Override public void keepBuffer() { RimesInputMethodService.this.keepBuffer(); }
            @Override public void close() { leavePanel(); }
        }));
        surfaceContainer.addView(capsuleRibbon,new FrameLayout.LayoutParams(-1,-1));
        mailboxRibbon=new KeyboardRibbon(this,"keyboard.mailbox",low,column);
        mailboxRibbon.item("inbox",KeyboardIcon.INBOX,"收件",() -> openDevices(DeviceList.INBOX));
        mailboxRibbon.item("computers",KeyboardIcon.COMPUTER,"电脑",() -> openDevices(DeviceList.COMPUTERS));
        devicePanel=mailboxRibbon.page(new KeyboardDevicePanel(this,this::selectText,this::otherText,this::keepText,this::deleteText,this::sendFromList,this::leavePanel));
        surfaceContainer.addView(mailboxRibbon,new FrameLayout.LayoutParams(-1,-1));
        pluginPanel=new BufferPluginPanel(this,new BufferPluginPanel.Listener() {
            public void onPlugin(String id) { openPluginSettings(id); }
            public void onDefaultBuffer() { plainBuffer(); }
            public void onClose() { pluginSettingsOpen=false; render(); }
            public void onDirection(String direction) { settings.setTranslationDirection(direction); render(); }
        }); pluginPanel.setTag("keyboard.plugin"); surfaceContainer.addView(pluginPanel,new FrameLayout.LayoutParams(-1,-1));
        // The column beside it chooses among the same tools, so the panel's own row of them is not shown twice.
        hideShortcuts(pluginPanel);
        pluginOutput=new BufferRail(this);
        renderedPluginMode=false;
        keyboard.addView(surfaceContainer,new LinearLayout.LayoutParams(-1,dp(KeyboardLayout.height(landscape()))));
        keyboard.setInputSurface(surfaceContainer);
        chordFooter=row(keyboard,landscape()?34:40); ((LinearLayout.LayoutParams)chordFooter.getLayoutParams()).bottomMargin=0;
        KeyboardLayout.Action[] actions={KeyboardLayout.Action.NUMBERS,KeyboardLayout.Action.SHIFT,KeyboardLayout.Action.SPACE,KeyboardLayout.Action.LANGUAGE,KeyboardLayout.Action.RETURN};
        for(KeyboardLayout.Action action:actions) {
            KeyButton button=button(chordFooter,"",() -> chordControl(action),action==KeyboardLayout.Action.SPACE?3.5f:1);
            button.classic(true); button.fontStyle(false,action==KeyboardLayout.Action.SHIFT?17:14,true); button.appearance(action!=KeyboardLayout.Action.SPACE,true,action==KeyboardLayout.Action.RETURN); if(!chordControls.isEmpty()) gapLeft(button,2); chordControls.add(button);
            if(action==KeyboardLayout.Action.SPACE) footerSpaceTouch=new SpaceKeyTouch(button,spaceListener);
        }
        attachChordProfile(); rebuildKeys(); render(); return keyboard;
    }
    private String pluginName(String id) {
        AssistantSettings.Preset preset=assistants==null?null:assistants.snapshot().preset(id); if(preset!=null) return preset.name;
        if(id==null) return "";
        switch(id) { case "translate":return "翻译";case "ask":return "快问";case "polish":return "润色";case "poem":return "作诗";case "art":return "画画";default:throw new IllegalArgumentException("Unknown plugin"); }
    }
    private String pluginPlaceholder(String id) {
        AssistantSettings.Preset preset=assistants==null?null:assistants.snapshot().preset(id); if(preset!=null) return preset.placeholder.isEmpty()?"写下内容，再点执行":preset.placeholder;
        switch(id) { case "translate":return "输入要翻译的文字";case "ask":return "问点什么";case "polish":return "写下要润色的文字";case "poem":return "写下主题或要藏的字";case "art":return "写下要画的东西";default:throw new IllegalArgumentException("Unknown plugin"); }
    }
    private boolean canSelectPlugin() { return pending==0 && pluginSelectableWhenIdle(); }
    private boolean pluginSelectableWhenIdle() {
        return ownsTarget() && buffer.isPermitted() && !snapshot.composing() && retained.isEmpty() && !chords.isChordActive();
    }
    private boolean busyVisible() { return pending!=0 && busyAppearance; }
    private void selectPlugin(String id) {
        pluginName(id);
        if(!canSelectPlugin() || !pluginInstalled(id)) return;
        closeClipboard(); closeDevices();
        closeStats(); cancelChord(); cancelPlugin(); if(!buffer.isEnabled()) buffer.setEnabled(true); activePlugin=id.equals(activePlugin)?null:id;
        pluginSession.select(activePlugin); settings.setBufferTool(activePlugin);
        punctuationOpen=false; appearanceOpen=false; pluginSettingsOpen=false; render();
    }
    private void openPluginSettings(String id) {
        if(!canSelectPlugin()) return;
        closeClipboard(); closeDevices();
        closeStats(); cancelChord(); if(!buffer.isEnabled()) buffer.setEnabled(true);
        if(!java.util.Objects.equals(activePlugin,id)) cancelPlugin(); activePlugin=id; pluginSession.select(id); settings.setBufferTool(id);
        appearanceOpen=false; pluginSettingsOpen=true; render();
    }
    private void cancelPlugin() {
        if(translationPending!=null) { main.removeCallbacks(translationPending); translationPending=null; }
        if(pluginJob!=null) { pluginJob.cancel(); pluginJob=null; }
        if(builtInJob!=null) { builtInJob.cancel(); builtInJob=null; }
    }
    private void invalidatePlugin() { cancelPlugin(); pluginSession.invalidate(); translationSource=null; }
    /** Debounce confirmed Buffer edits; the worker still checks source revision and editor lease. */
    private void scheduleTranslation() {
        if(!"translate".equals(activePlugin) || !buffer.isEnabled() || !ownsTarget()
                || privateField || !isInputViewShown() || !pluginAllowed()) {
            if(translationPending!=null) { main.removeCallbacks(translationPending); translationPending=null; }
            translationSource=null; return;
        }
        if(pending!=0 || snapshot.composing() || !retained.isEmpty() || chords.isChordActive()
                || appearanceOpen || clipboardOpen || deviceList!=DeviceList.NONE || pluginSettingsOpen) return;
        BufferSession.Capture source=buffer.capture();
        if(source==null || buffer.isCurrent(translationSource)
                && translationDirection.equals(translationSourceDirection)) return;
        cancelPlugin(); pluginSession.invalidate();
        translationSource=source; translationSourceDirection=translationDirection;
        InputEpoch.Ticket ticket=epoch.issue(); InputConnection connection=target;
        String direction=translationDirection;
        translationPending=() -> {
            translationPending=null;
            if(!epoch.current(ticket) || connection!=target || !buffer.isCurrent(source)
                    || !direction.equals(translationDirection) || !"translate".equals(activePlugin)
                    || !isInputViewShown()) return;
            // A mode/learning operation may be busy without changing this Buffer revision.
            // Let its next idle render schedule the same source instead of losing the request.
            if(!canSelectPlugin() || !pluginAllowed() || appearanceOpen || clipboardOpen || deviceList!=DeviceList.NONE || pluginSettingsOpen) {
                if(translationSource==source) translationSource=null;
                return;
            }
            runPlugin();
        };
        main.postDelayed(translationPending,400);
    }
    private String pluginStatus(PluginSession.Snapshot state) {
        if(cometProfile.remote(activePlugin)) {
            OpenAiSettings.Snapshot profile=cometProfile.forPlugin(activePlugin);
            if(state.status==PluginSession.Status.ERROR) return state.message;
            return state.status==PluginSession.Status.RUNNING?"AI 生成中… · 点停止可取消":profile.builtIn?"犀术AI · 点执行":"AI · "+profile.model+("translate".equals(activePlugin)?" · 输入后自动翻译":" · 点执行");
        }
        if(state.status==PluginSession.Status.RUNNING) return activePlugin.equals("translate")?"本机词典查译中…":"Mock 生成中…";
        if(state.status==PluginSession.Status.ERROR) return state.message;
        if(!"translate".equals(activePlugin) && !aiMockEnabled) return cometSettings.account().signedIn?"在犀术IME 的“AI 服务”里添加后就能用":"登录后就能用 · 在犀术IME 首页登录";
        return activePlugin.equals("translate")?"本机中英词典 · 输入后自动翻译":"OpenAI 格式 Mock · 点执行生成";
    }
    private void runOrCancelPlugin() {
        if(pluginSession.snapshot(buffer).status==PluginSession.Status.RUNNING) {
            invalidatePlugin();
            // Stop stays stopped for this revision; the next ordinary edit starts a new timer.
            if("translate".equals(activePlugin)) { translationSource=buffer.capture(); translationSourceDirection=translationDirection; }
            render();
        }
        else runPlugin();
    }
    private void runPlugin() {
        if(activePlugin==null || !canSelectPlugin() || !buffer.isEnabled() || !pluginAllowed()) return;
        final String authorization=pluginGrant(activePlugin);
        if(authorization==null) return;
        pluginResultAuthorization=authorization;
        PluginSession.Request request=pluginSession.start(buffer);
        if(request==null) return;
        InputEpoch.Ticket ticket=epoch.issue(); InputConnection connection=target;
        pluginSettingsOpen=false;
        PluginOptions options=new PluginOptions(this); boolean online=cometProfile.remote(AssistantSettings.basePlugin(request.plugin)); String own=assistants.instruction(request.plugin);
        try {
            String rules=options.rules(request.plugin,request.source.text);
            if(online && rules!=null) own=officialPlugins.instruction(request.plugin)+"\n"+rules;
        } catch(Exception refused) { pluginSession.fail(request,buffer,refused.getMessage()==null?"插件内容不可用":refused.getMessage()); render(); return; }
        org.scholay.rimes.core.TextArt picture=online && "art".equals(request.plugin)?options.art():null;
        render();
        BufferPluginExecutor.Listener listener=new BufferPluginExecutor.Listener() {
            public void onUpdate(String text,boolean complete) { main.post(() -> {
                if(!epoch.current(ticket) || connection!=target || !ownsTarget() || privateField || !pluginAllowed()
                        || !authorization.equals(pluginGrant(request.plugin))) return;
                if(pluginSession.update(request,buffer,complete && picture!=null?String.join("\n",picture.normalize(text)):text,complete)) { if(pluginSession.snapshot(buffer).status==PluginSession.Status.ERROR) cancelPlugin(); else if(complete) endJob(); render(); }
            }); }
            public void onFailure(String message) { main.post(() -> {
                if(!epoch.current(ticket) || connection!=target || !ownsTarget() || privateField || !pluginAllowed()
                        || !authorization.equals(pluginGrant(request.plugin))) return;
                if(pluginSession.fail(request,buffer,message)) { endJob(); render(); }
            }); }
        };
        String base=AssistantSettings.basePlugin(request.plugin),rules=own;
        OpenAiSettings.Snapshot profile=cometProfile.forPlugin(base);
        if(profile.builtIn && online) builtInJob=UserAccount.of(this).ask(request.source.text,() -> rules==null?officialPlugins.instruction(base):rules,listener);
        else pluginJob=pluginExecutor.run(base,request.source.text,translationDirection,profile,own,listener);
    }
    private void endJob() { pluginJob=null; builtInJob=null; }
    private boolean pluginInstalled(String id) { return officialPlugins.enabled(AssistantSettings.basePlugin(id)) && (!AssistantSettings.isPreset(id) || assistants.snapshot().preset(id)!=null); }
    private String pluginGrant(String id) { String grant=officialPlugins.grant(AssistantSettings.basePlugin(id)); return grant==null?null:grant+(AssistantSettings.isPreset(id)?":"+assistants.revision():""); }
    private boolean pluginAllowed() { return pluginInstalled(activePlugin) && ("translate".equals(activePlugin) || cometProfile.enabled || aiMockEnabled); }
    private void insertPluginResult() {
        if(!canSelectPlugin() || !buffer.isEnabled() || !pluginAllowed()
                || pluginResultAuthorization==null || !pluginResultAuthorization.equals(pluginGrant(activePlugin))) return;
        PluginSession.Delivery delivery=pluginSession.prepare(buffer); InputConnection connection=target;
        if(!ownsTarget() || !pluginSession.isCurrent(delivery,buffer)) return;
        int end=selection<0?-1:Math.min(selectionStart,selection)+delivery.text.length();
        if(connection.commitText(delivery.text,1) && connection==target && ownsTarget()) { expect(end); pluginSession.acknowledge(delivery,buffer); closeDrainedBuffer(); }
        render();
    }
    private void closeDrainedBuffer() {
        if(buffer.blockCount()!=0 || !retainedResults.isEmpty()) return;
        buffer.setEnabled(false); cancelPlugin(); pluginSession.clear(); activePlugin=null; pluginSettingsOpen=false; editingNote=null;
    }
    private void chordControl(KeyboardLayout.Action action) {
        cancelChord();
        switch(action) { case NUMBERS:toggleNumbers();break; case SHIFT:settleAndSwitch(() -> uppercase=!uppercase);break;
            case LANGUAGE:toggleLanguage();break; case SPACE:type(" ");break; case RETURN:enter();break; default:break; }
    }
    private void gapLeft(View view,int gap) { ((LinearLayout.LayoutParams)view.getLayoutParams()).leftMargin=dp(gap); }
    private void gapRight(View view,int gap) { ((LinearLayout.LayoutParams)view.getLayoutParams()).rightMargin=dp(gap); }
    private boolean landscape() { return getResources().getConfiguration().orientation==Configuration.ORIENTATION_LANDSCAPE; }
    private void rebuildKeys() { if(keys!=null) keys.render(visibleMode(),chinesePages(),theme); }
    private void candidateTapped(int index) {
        if(!chordPreview.isEmpty()) return;
        if(punctuationOpen) {
            if(index<PunctuationLayout.NINE_SYMBOLS.size()) { punctuationOpen=false; punctuate(PunctuationLayout.NINE_SYMBOLS.get(index)); }
        } else if(snapshot.composing()) select(index);
        else if(associationsShown()) chooseAssociation(index);
    }
    private void closeCandidateMatrix() {
        matrixGeneration++; matrixExpanded=false; matrixLoading=false;
        matrixItems=java.util.Collections.emptyList(); matrixAnchor=RimeEngine.Snapshot.EMPTY;
    }
    private void toggleCandidateMatrix() {
        if(matrixExpanded) { closeCandidateMatrix(); render(); return; }
        if(pending!=0 || !ready || !ownsTarget() || !snapshot.composing() || snapshot.candidates.isEmpty()) return;
        matrixExpanded=true; matrixAnchor=snapshot; matrixLastPage=snapshot.lastPage;
        matrixItems=org.scholay.rimes.core.CandidateMatrix.items(snapshot);
        render(); loadCandidateMatrix();
    }
    private void loadCandidateMatrix() {
        if(!matrixExpanded || matrixLoading || matrixLastPage || pending!=0 || !ownsTarget()) return;
        matrixLoading=true;
        final long generation=matrixGeneration;
        final InputEpoch.Ticket ticket=epoch.issue(); final InputConnection connection=target;
        final RimeEngine.Snapshot anchor=matrixAnchor;
        final int count=matrixItems.size()+27;
        EngineWorker.QUEUE.execute(() -> {
            if(!epoch.current(ticket)) return;
            try {
                org.scholay.rimes.core.CandidateMatrix.Preview preview=org.scholay.rimes.core.CandidateMatrix.preview(engine,session,anchor,count);
                main.post(() -> {
                    if(generation!=matrixGeneration || !epoch.current(ticket) || connection!=target || !ownsTarget()) return;
                    matrixLoading=false;
                    if(preview.items.size()<matrixItems.size() || !preview.items.subList(0,matrixItems.size()).equals(matrixItems)) {
                        closeCandidateMatrix(); render(); return;
                    }
                    matrixItems=preview.items; matrixLastPage=preview.lastPage; render();
                });
            } catch(RuntimeException error) {
                android.util.Log.e("RIMES","Candidate preview failed",error);
                main.post(() -> { if(generation==matrixGeneration) { closeCandidateMatrix(); render(); } });
            }
        });
    }
    private void selectMatrixCandidate(org.scholay.rimes.core.CandidateMatrix.Item item) {
        if(!matrixExpanded || pending!=0 || !matrixItems.contains(item) || !snapshot.raw.equals(matrixAnchor.raw)) return;
        if(chords!=null && chords.isChordActive()) return;
        dispatch(() -> Result.state(engine.selectCandidate(session,item.index)));
    }
    private void candidatePage(boolean forward) { page(forward); }
    /** Spellings scroll in their own strip whenever there is a choice to make. */
    private void renderSpellings() {
        String signature=String.join(" ",spellingChoices);
        if(!signature.equals(spellingRow.getContentDescription())) { spellingRow.setContentDescription(signature); spellingRow.scrollTo(0,0); }
        while(spellingButtons.size()<spellingChoices.size()) {
            int index=spellingButtons.size(); KeyButton spelling=button(spellingStrip,"",() -> chooseSpelling(index),0);
            LinearLayout.LayoutParams frame=new LinearLayout.LayoutParams(-2,-1); frame.setMarginEnd(dp(4)); spelling.setLayoutParams(frame);
            spelling.shortcut(true); spelling.setMinWidth(dp(48)); spelling.setMinimumWidth(dp(48)); spelling.setPadding(dp(12),0,dp(12),0);
            spelling.setAutoSizeTextTypeWithDefaults(TextView.AUTO_SIZE_TEXT_TYPE_NONE); spelling.setTextSize(17); spelling.theme(theme); spellingButtons.add(spelling);
        }
        for(int i=0;i<spellingButtons.size();i++) {
            KeyButton key=spellingButtons.get(i); boolean exists=i<spellingChoices.size(); key.setVisibility(exists?View.VISIBLE:View.GONE);
            if(exists) { String value=spellingChoices.get(i); setText(key,value); key.setContentDescription("拼音 "+value); }
            key.setEnabled(exists && !busyVisible());
        }
        spellingRow.setVisibility(spellingChoices.isEmpty()?View.GONE:View.VISIBLE);
    }
    private void render() {
        if(pending==0) { busyAppearance=false; main.removeCallbacks(showBusyAppearance); }
        if(keyboard==null) return;
        if(matrixExpanded && (!snapshot.composing() || !snapshot.raw.equals(matrixAnchor.raw) || punctuationOpen || !chordPreview.isEmpty() || heldPreview!=null)) closeCandidateMatrix();
        scheduleTranslation();
        if(clipboardOpen && !clipboardCurrent()) closeClipboard();
        if(deviceList!=DeviceList.NONE && !devicesCurrent()) closeDevices();
        KeyboardTheme.Palette palette=theme.palette(this); keyboard.setBackgroundColor(palette.background);
        for(KeyButton button:chromeButtons) button.theme(theme);
        KeyboardPetButton.render(layoutButton,theme,appearanceOpen); KeyboardPetButton.act(layoutButton,theme,candidatePet,PetDrawable.State.IDLE);
        KeyboardPetButton.render(themeButton,theme,appearanceOpen); KeyboardPetButton.act(themeButton,theme,bufferPet,petState());

        bufferButton.setContentDescription(getString(buffer.isEnabled()?R.string.buffer_on:R.string.buffer_off)); bufferButton.setSelected(buffer.isEnabled());
        bufferButton.setEnabled(buffer.isPermitted() && !busyVisible() && !snapshot.composing() && retained.isEmpty() && !chords.isChordActive());
        String status=failed?getString(R.string.engine_failed):!ready?getString(R.string.engine_loading):"";
        if(!retained.isEmpty()) status=getString(R.string.delivery_pending);
        setText(preedit,status); preedit.setTextColor(palette.accentText); preedit.setVisibility(!directOnly && !status.isEmpty()?View.VISIBLE:View.GONE);
        spellingChoices=importedScheme==null && nineKeyVisible()?spellings.choices(snapshot.raw,snapshot.comments.isEmpty()?null:snapshot.comments.get(0)):java.util.Collections.emptyList();
        if(!nineKeyVisible()) punctuationOpen=false;
        candidateRow.setVisibility(View.VISIBLE);
        boolean idle=!snapshot.composing() && snapshot.candidates.isEmpty() && heldPreview==null && chordPreview.isEmpty() && !chords.isChordActive() && !punctuationOpen;
        if(statsOpen && !countsTyping()) closeStats();
        boolean panelOpen=appearanceOpen || pluginSettingsOpen || clipboardOpen || deviceList!=DeviceList.NONE || statsOpen;
        // An open panel keeps the four entries above it: they are the way back.
        boolean following=associationsShown() && idle && !panelOpen; if(following) idle=false;
        boolean usable=!privateField && !directOnly;
        entries.setVisibility(idle?View.VISIBLE:View.GONE);
        entries.render(theme,selectedEntry(),buffer.isEnabled(),activePlugin==null?null:PluginShortcutBar.icon(activePlugin),bufferButton.isEnabled(),usable && !busyVisible() && pluginSelectableWhenIdle(),usable && devices().offersInbox()?devices().account().inbox().unread():0);
        // While candidates have the row it is as it was: the pet, and the mark of the Buffer.
        layoutButton.setVisibility(idle || buffer.isEnabled()?View.GONE:View.VISIBLE); bufferButton.setVisibility(idle?View.GONE:View.VISIBLE);
        candidateScroll.setVisibility(!matrixExpanded && heldPreview==null && !idle?View.VISIBLE:View.GONE); chordReadout.setVisibility(heldPreview==null?View.GONE:View.VISIBLE);
        chordReadout.render(heldPreview,theme,landscape());
        candidateMatrix.setVisibility(matrixExpanded?View.VISIBLE:View.GONE);
        candidateMatrix.update(matrixItems,theme,!busyVisible());
        int candidateHeight=dp(matrixExpanded?(landscape()?68:104):32);
        if(candidateRow.getLayoutParams().height!=candidateHeight) { candidateRow.getLayoutParams().height=candidateHeight; candidateRow.requestLayout(); }
        expandCandidates.setVisibility(snapshot.composing() && !snapshot.candidates.isEmpty() && !punctuationOpen && chordPreview.isEmpty() && heldPreview==null?View.VISIBLE:View.GONE);
        expandCandidates.setText(matrixExpanded?"⌄":"⌃");
        expandCandidates.setContentDescription(matrixExpanded?"收起候选":"展开候选");
        expandCandidates.setEnabled(!busyVisible());
        boolean marks=punctuationOpen;
        int count=directOnly?0:!chordPreview.isEmpty()?1:marks?PunctuationLayout.NINE_SYMBOLS.size():following?associations.size():snapshot.candidates.size();
        for(int i=0;i<candidates.size();i++) {
            Button item=candidates.get(i); boolean exists=i<count;
            item.setVisibility(exists?View.VISIBLE:View.GONE);
            if(exists) {
                String value=!chordPreview.isEmpty()?chordPreview:marks?PunctuationLayout.NINE_SYMBOLS.get(i):following?associations.get(i):snapshot.candidates.get(i);
                String comment=marks || following || !chordPreview.isEmpty() || nineKeyEngine() || i>=snapshot.comments.size()?"":snapshot.comments.get(i);
                ((KeyButton)item).candidate(value,comment);
                item.setContentDescription(marks?value:following?"联想 "+value:"候选"+(i+1)+" "+value+(comment.isEmpty()?"":" "+comment));
            }
            item.setSelected(spaceCandidate==i && spaceTarget==target && snapshot.raw.equals(spaceRaw));
            item.setEnabled(exists && !busyVisible() && chordPreview.isEmpty());
        }
        if(renderedPage!=snapshot.pageStart || !renderedRaw.equals(snapshot.raw)) {
            candidateScroll.scrollTo(0,0); renderedPage=snapshot.pageStart; renderedRaw=snapshot.raw;
        }
        if(following && renderedAssociations!=associations) candidateScroll.scrollTo(0,0);
        renderedAssociations=associations;
        dismissAssociations.setVisibility(following?View.VISIBLE:View.GONE);
        previous.setVisibility(matrixExpanded || idle || marks || following || directOnly || heldPreview!=null || snapshot.pageStart==0?View.GONE:View.VISIBLE); next.setVisibility(matrixExpanded || idle || marks || following || directOnly || heldPreview!=null?View.GONE:View.VISIBLE);
        previous.setEnabled(!busyVisible() && snapshot.pageStart>0);
        next.setEnabled(!busyVisible() && !snapshot.lastPage);
        bufferRow.setVisibility(buffer.isEnabled()?View.VISIBLE:View.GONE);
        boolean plugin=buffer.isEnabled() && activePlugin!=null;
        if(plugin!=renderedPluginMode) {
            bufferTop.removeView(plugin?bufferRail:pluginOutput); bufferBottom.removeView(plugin?metrics:bufferRail);
            bufferTop.addView(plugin?pluginOutput:bufferRail,1,new LinearLayout.LayoutParams(0,-1,1));
            bufferBottom.addView(plugin?bufferRail:metrics,1,new LinearLayout.LayoutParams(0,-1,1));
            renderedPluginMode=plugin;
        }
        if(buffer.isEnabled()) {
            bufferRail.placeholder(plugin?pluginPlaceholder(activePlugin):"输入内容暂存于此");
            bufferRail.render(buffer.blocks(),compositionText(),theme,landscape());
            refreshStats();
            if(plugin) {
                PluginSession.Snapshot state=pluginSession.snapshot(buffer);
                pluginOutput.placeholder(pluginStatus(state));
                pluginOutput.render(state.output.isEmpty()?java.util.Collections.emptyList():java.util.Collections.singletonList(state.output),"",theme,landscape());
                pluginOutput.setContentDescription("插件输出："+pluginName(activePlugin)+" · "+state.status+" · "+(state.output.isEmpty()?pluginStatus(state):state.output)+(aiWrote(state)?" · 内容由 AI 生成":""));
                pluginOutput.mark(aiWrote(state)?"AI 生成":"");
            }
        }
        metrics.setTextColor(palette.ink);
        if(metrics.getTag()==null || !metrics.getTag().equals(palette.ink)) { android.graphics.drawable.GradientDrawable output=new android.graphics.drawable.GradientDrawable(); output.setColor((palette.ink&0xffffff)|0x10000000); output.setCornerRadius(dp(7)); metrics.setBackground(output); metrics.setTag(palette.ink); }
        renderSpellings();
        PluginSession.Status pluginState=pluginSession.snapshot(buffer).status;
        pluginRunButton.setVisibility(plugin && (!"translate".equals(activePlugin) || pluginState==PluginSession.Status.RUNNING || pluginState==PluginSession.Status.ERROR)?View.VISIBLE:View.GONE);
        pluginRunButton.setContentDescription(pluginState==PluginSession.Status.RUNNING?"取消执行":"translate".equals(activePlugin)?"重试翻译":"执行"+pluginName(activePlugin));
        pluginRunButton.icon(pluginState==PluginSession.Status.RUNNING?KeyboardIcon.STOP:KeyboardIcon.PLAY);
        pluginRunButton.setEnabled(plugin && pluginAllowed() && !busyVisible() && !snapshot.composing() && !chords.isChordActive() && buffer.blockCount()>0);
        insertNext.setEnabled(!busyVisible() && !snapshot.composing() && buffer.blockCount()>0 && !chords.isChordActive() && (!plugin || pluginState==PluginSession.Status.READY));
        retryButton.setVisibility(failed || !retained.isEmpty()?View.VISIBLE:View.GONE);
        boolean chord=chordVisible();
        // The Buffer's tools take a column from the keys, which keep their proportions in what is left. A panel of 键盘, 胶囊 or 信箱 has the whole width.
        boolean wide=buffer.isEnabled() && (appearanceOpen || statsOpen || clipboardOpen || deviceList!=DeviceList.NONE),tools=buffer.isEnabled() && !wide && (toolsOpen || pluginSettingsOpen); int inset=tools?toolColumn:0;
        float width=(keyboard.getWidth()>0?keyboard.getWidth():getResources().getDisplayMetrics().widthPixels)-keyboard.getPaddingLeft()-keyboard.getPaddingRight()-inset;
        beside(keys,inset); beside(chords,inset); beside(pluginPanel,inset); toolRibbon.setVisibility(tools?View.VISIBLE:View.GONE);
        if(buffer.isEnabled()) {
            ribbonTools(); toolRibbon.render(theme,activePlugin==null?"":activePlugin); boolean free=!busyVisible() && pluginSelectableWhenIdle();
            toolButton.setVisibility(tools?View.GONE:View.VISIBLE); toolButton.theme(theme); toolButton.icon(activePlugin==null?KeyboardIcon.STACK_LAYERS:PluginShortcutBar.icon(activePlugin)); if(toolButton.isSelected()!=(activePlugin!=null)) toolButton.setSelected(activePlugin!=null); if(toolButton.isEnabled()!=free) toolButton.setEnabled(free);
            String tool=activePlugin==null?"":activePlugin; if(!tool.equals(shownTool)) { shownTool=tool; toolButton.setContentDescription("缓冲区工具："+(activePlugin==null?"缓冲区":toolName(activePlugin))); }
            // The first item folds the column away, the second is 缓冲区 itself: both are always there.
            for(int i=1;i<toolRibbon.ids().size();i++) { KeyButton item=toolRibbon.button(i); boolean on=free && (i==1 || pluginInstalled(toolRibbon.ids().get(i))); if(item.isEnabled()!=on) { if(!on) { item.cancelLongPress(); item.setPressed(false); } item.setEnabled(on); } }
            if(toolsGear.isEnabled()!=free) toolsGear.setEnabled(free); if(toolsGear.isSelected()!=pluginSettingsOpen) toolsGear.setSelected(pluginSettingsOpen);
        }
        float surfaceHeight=chord?chords.height(Math.max(1,width/getResources().getDisplayMetrics().density),"splitOrthogonal".equals(layout)):keys.desiredHeight(visibleMode());
        if(chord && panelOpen) surfaceHeight+=landscape()?35:41;
        // A panel of the keyboard, of 胶囊 or of 信箱 takes the room of the Buffer's lower row for as long as it is open.
        int rail=landscape()?28:36,bufferHeight=dp(wide?rail:2*rail+4);
        bufferBottom.setVisibility(wide?View.GONE:View.VISIBLE); if(wide) surfaceHeight+=rail+4;
        // Without a Buffer a panel of 胶囊 or 信箱 has the height the Buffer would take, so that it is as high either way.
        else if(!buffer.isEnabled() && (clipboardOpen || deviceList!=DeviceList.NONE)) surfaceHeight+=2*rail+8;
        if(bufferRow.getLayoutParams().height!=bufferHeight) { bufferRow.getLayoutParams().height=bufferHeight; bufferRow.requestLayout(); }
        int desiredHeight=Math.round(surfaceHeight*getResources().getDisplayMetrics().density);
        if(surfaceContainer.getLayoutParams().height!=desiredHeight) { surfaceContainer.getLayoutParams().height=desiredHeight; surfaceContainer.requestLayout(); }
        keys.render(visibleMode(),chinesePages(),theme); keys.setVisibility(panelOpen || chord?View.GONE:View.VISIBLE);
        chords.render("splitOrthogonal".equals(layout),chordsResolve() && !english && !uppercase,uppercase,theme); chords.setVisibility(panelOpen || !chord?View.GONE:View.VISIBLE);
        chordFooter.setVisibility(!panelOpen && chord?View.VISIBLE:View.GONE);
        ((LinearLayout.LayoutParams)surfaceContainer.getLayoutParams()).bottomMargin=chord && !panelOpen?dp(1):0;
        String[] footerLabels={"123",uppercase?"⇪":"⇧","空格",english?"EN":"中",returnLabel()};
        String[] footerDescriptions={"数字与字母","Shift",getString(R.string.space),"中英切换",getString(R.string.enter)};
        for(int i=0;i<chordControls.size();i++) {
            KeyButton button=chordControls.get(i); setText(button,footerLabels[i]); button.setContentDescription(footerDescriptions[i]);
            LinearLayout.LayoutParams params=(LinearLayout.LayoutParams)button.getLayoutParams(); int keyWidth=i==2?0:Math.round((width/getResources().getDisplayMetrics().density-10)/7.5f*getResources().getDisplayMetrics().density);
            float weight=i==2?1:0; if(params.width!=keyWidth || params.weight!=weight) { params.width=keyWidth; params.weight=weight; button.requestLayout(); }
            button.setEnabled(!chords.isChordActive());
            button.icon(i==1?(uppercase?KeyboardIcon.SHIFT_FILL:KeyboardIcon.SHIFT):null);
            button.setSelected(i==1 && uppercase || i==3 && english || i==4 && returnSelected());
        }
        renderDevices();
        insertNext.setSelected(insertNext.isEnabled());
        if(!insertNext.isEnabled() && bufferSendTouch!=null) bufferSendTouch.cancel();
        if(appearanceOpen) appearancePanel.schemes(schema,this::chooseSchema);
        boolean keyboardSettings=appearanceOpen || statsOpen;
        keyboardRibbon.setVisibility(keyboardSettings?View.VISIBLE:View.GONE);
        appearancePanel.setVisibility(appearanceOpen && !statsOpen?View.VISIBLE:View.GONE); statsPanel.setVisibility(statsOpen?View.VISIBLE:View.GONE);
        if(keyboardSettings) { keyboardRibbon.render(theme,statsOpen?"stats":appearancePanel.page()); statsItem.setEnabled(countsTyping()); }
        if(appearanceOpen) {
            appearancePanel.importedLayouts(importedScheme==null?null:importedScheme.layouts,importedScheme!=null);
            appearancePanel.render(importedScheme==null?layout:nineKeyEngine()?"nineKey":"qwerty",theme);
        }
        if(statsOpen) statsPanel.theme(theme);
        pluginPanel.setVisibility(pluginSettingsOpen?View.VISIBLE:View.GONE);
        if(pluginSettingsOpen) pluginPanel.render(theme,activePlugin,translationDirection);
        capsuleRibbon.setVisibility(clipboardOpen?View.VISIBLE:View.GONE);
        if(clipboardOpen) {
            boolean notesPage=capsulePage.equals("notes"); capsuleRibbon.render(theme,capsulePage); clipboardPanel.setVisibility(notesPage?View.GONE:View.VISIBLE); notesPanel.setVisibility(notesPage?View.VISIBLE:View.GONE);
            if(notesPage) notesPanel.render(noteList,theme,buffer.isEnabled(),buffer.isEnabled() && buffer.blockCount()!=0 && pending==0 && !snapshot.composing());
            else clipboardPanel.render(clipboardHistory.entries(),theme,true,buffer.isEnabled());
        }
        if(noteBack!=null) { boolean editing=editingNote!=null && buffer.isEnabled(); noteBack.setVisibility(editing?View.VISIBLE:View.GONE); if(editing) { noteBack.theme(theme); noteBack.setEnabled(buffer.blockCount()!=0); } }
        // One panel at a time; the order of these views decides nothing.
        if(keyboardSettings) keyboardRibbon.bringToFront(); else if(clipboardOpen) capsuleRibbon.bringToFront(); else if(deviceList!=DeviceList.NONE) mailboxRibbon.bringToFront();
    }
    // The four entries. The top row chooses where; a panel's ribbon chooses what; the plane key sends away.

    /** Which of 键盘, 胶囊 and 信箱 fills the lower area. The Buffer is a layer above any of them. */
    private KeyboardEntryBar.Entry selectedEntry() {
        return deviceList!=DeviceList.NONE?KeyboardEntryBar.Entry.MAILBOX:clipboardOpen?KeyboardEntryBar.Entry.CAPSULE:KeyboardEntryBar.Entry.KEYBOARD;
    }
    private boolean panelOpen() { return appearanceOpen || pluginSettingsOpen || clipboardOpen || deviceList!=DeviceList.NONE || statsOpen; }
    private void closePanels() { closeClipboard(); closeDevices(); closeStats(); appearanceOpen=false; pluginSettingsOpen=false; }
    /** Closes the open panel and returns to the keys. The Buffer stays as it was. */
    private void leavePanel() { closePanels(); render(); }
    private void entryTapped(KeyboardEntryBar.Entry entry) {
        if(chords!=null && chords.isChordActive()) return;
        switch(entry) {
            // The switch only turns the Buffer on or off; whatever fills the lower area stays.
            case BUFFER: toggleBuffer(); break;
            // 键盘 closes whatever is over the keys; with nothing over them it opens its settings.
            case KEYBOARD: if(panelOpen()) leavePanel(); else openKeyboardSettings(); break;
            case CAPSULE: if(clipboardOpen) leavePanel(); else openClipboard(); break;
            case MAILBOX: if(deviceList!=DeviceList.NONE) leavePanel(); else openDevices(DeviceList.INBOX); break;
        }
    }
    private void entryHeld(KeyboardEntryBar.Entry entry) {
        if(chords!=null && chords.isChordActive()) return;
        if(entry==KeyboardEntryBar.Entry.KEYBOARD) { if(!appearanceOpen) openKeyboardSettings(); }
        else if(entry==KeyboardEntryBar.Entry.BUFFER) { if(!buffer.isEnabled()) toggleBuffer(); if(buffer.isEnabled()) openPluginSettings(activePlugin); }
        else entryTapped(entry);
    }
    private void openKeyboardSettings() { closePanels(); cancelChord(); appearanceOpen=true; appearancePanel.showPets(); render(); }
    private void showSettings(String page) { closeStats(); appearanceOpen=true; appearancePanel.show(page); render(); }
    private void plainBuffer() { cancelPlugin(); pluginSession.clear(); activePlugin=null; settings.setBufferTool(null); pluginSettingsOpen=false; render(); }
    /** A tap in the column of tools: the tool to work with, or, while the settings are open, the tool whose settings they are. */
    private void toolTapped(String id) {
        if(pluginSettingsOpen) openPluginSettings(id); else if(id==null) { if(activePlugin!=null && canSelectPlugin()) plainBuffer(); } else if(!id.equals(activePlugin)) selectPlugin(id);
    }
    /** The column holds 缓冲区 itself and the user's tools, in the order of their list. */
    private void ribbonTools() {
        String now=assistants.revision(); if(now.equals(ribbonTools)) return; ribbonTools=now; toolRibbon.clearItems();
        toolRibbon.item("collapse",KeyboardIcon.CHEVRON_LEFT,"收起工具栏",() -> setToolsOpen(false));
        toolRibbon.item("",KeyboardIcon.STACK_LAYERS,"缓冲区",() -> toolTapped(null));
        for(String id:assistants.snapshot().entrance) toolRibbon.item(id,PluginShortcutBar.icon(id),"缓冲区插件："+toolName(id),() -> toolTapped(id),() -> openPluginSettings(id));
    }
    private String toolName(String id) { return AssistantSettings.isPreset(id) && assistants.snapshot().preset(id)==null?"":pluginName(id); }
    /**
     * Unfolds the column of tools beside the keys, or folds it away. Only a tap of the user's does this, and the tap has ended
     * when it does: the click comes with the last finger's release, so no key moves under a finger.
     */
    private void setToolsOpen(boolean open) {
        cancelChord(); toolsOpen=open; settings.setBufferToolsOpen(open); if(!open) pluginSettingsOpen=false; render();
    }
    /** Moves a view of the key area to the right of the column of tools, or back to the left edge. */
    private static void beside(View view,int inset) {
        FrameLayout.LayoutParams frame=(FrameLayout.LayoutParams)view.getLayoutParams(); if(frame.leftMargin!=inset) { frame.leftMargin=inset; view.requestLayout(); }
    }
    private static void hideShortcuts(View view) {
        if(view instanceof PluginShortcutBar) { view.setVisibility(View.GONE); return; }
        if(view instanceof android.view.ViewGroup) for(int i=0;i<((android.view.ViewGroup)view).getChildCount();i++) hideShortcuts(((android.view.ViewGroup)view).getChildAt(i));
    }
    private static void setText(TextView view,String value) {
        if(!android.text.TextUtils.equals(view.getText(),value)) view.setText(value);
    }
    private LinearLayout row(LinearLayout parent,int height) {
        LinearLayout row=new LinearLayout(this); row.setOrientation(LinearLayout.HORIZONTAL);
        LinearLayout.LayoutParams params=new LinearLayout.LayoutParams(-1,dp(height)); params.bottomMargin=dp(4); parent.addView(row,params); return row;
    }
    private KeyButton button(LinearLayout row,String text,Runnable action,float weight) {
        KeyButton button=new KeyButton(this); button.setText(text); button.font(15); button.appearance(false,false,false);
        button.setOnClickListener(v -> action.run()); row.addView(button,new LinearLayout.LayoutParams(0,-1,weight)); chromeButtons.add(button); return button;
    }
    private void fixedWidth(View view,int width) { view.setLayoutParams(new LinearLayout.LayoutParams(dp(width),-1)); }
    private int dp(int value) { return Math.round(value*getResources().getDisplayMetrics().density); }
}
