import UIKit
#if KEYBOARD_LAYOUT_TESTS
@testable import RIMES
#endif
import RimesCore
import UniformTypeIdentifiers
import Translation
import os

final class KeyboardViewController: UIInputViewController {
    #if KEYBOARD_LAYOUT_TESTS
    var layoutProxy = LayoutTestDocumentProxy()
    var layoutNeedsInputModeSwitchKey: Bool?
    private var developmentPreferencesAreIsolated = false
    private var developmentManualAutoTicks = false
    private var developmentPluginRoot: URL?
    var developmentAIFullAccess: Bool?
    var developmentAuthorizedAIRequest: ((String, ProviderConfiguration, KeyboardPlugin) -> Void)?
    deinit { if let root = developmentPluginRoot { try? FileManager.default.removeItem(at: root) } }
    override var needsInputModeSwitchKey: Bool { layoutNeedsInputModeSwitchKey ?? super.needsInputModeSwitchKey }
    override var textDocumentProxy: any UITextDocumentProxy { layoutProxy }
    #endif
    private let initializationStart = ProcessInfo.processInfo.systemUptime
    private let metrics = KeyboardMetrics()
    private let engine = MobileEngine(asleep: true)
    /// From `viewWillAppear` to `viewWillDisappear`. iOS also loads the keyboard without showing it, and tells it
    /// about the app around it while it is hidden.
    private var showing = false
    private lazy var delivery = ProxyTextDelivery(controller: self) { [weak self] in self?.onscreen ?? false }
    private let store = ConfigurationStore(), secrets = KeychainStore()
    private lazy var serviceAccount = ServiceAccount.sharedOnDevice(backgroundTime: .keyboard)
    private var resultPluginAuthorization: String?
    private var officialPlugins = try? MobileOfficialPlugins.makeStore()
    // Presentation only. Refresh with the menu/lifecycle, never on each key.
    // Requests and insertion still check the live receipt and package below.
    private var enabledShortcutPlugins = Set<KeyboardPlugin>()
    private var allPlugins = KeyboardPlugin.builtIn
    private var config = AppConfiguration()
    private var scheme: InputScheme = .pinyin
    private var importedSchemeStore = RimeSchemeStore()
    private var importedSchemeEnglish = false
    private var importedSchemeSelection: RimeSchemeSelection?
    private var importedSchemeLibrary = RimeSchemeLibrary()
    private var importedKeyboardLayouts: ImportedRimeKeyboardLayouts?
    private var importedNineKeyEngine = false
    private var snapshot = EngineSnapshot()
    private var buffer = BufferSession()
    private var bufferEnabled = false
    private var liveTyping = BufferLiveTypingMetrics()
    private var autoClock = DefaultBufferClock()
    private var autoTimer: Timer?
    private var autoTarget: UUID?
    private var autoSuspended = false
    /// A dismissed clipboard browser may restore the policy only for later edits.
    private var autoAwaitingOrdinaryEdit = false
    private var defaultDelay = UserDefaults.standard.double(forKey: "defaultBuffer.autoDelay")
    private let typingStats = TypingStatsView()
    private let aiMark = AIGeneratedMark()
    private let holdBar = HoldProgressBar()
    private lazy var returnHold = UILongPressGestureRecognizer(target: self, action: #selector(returnHeld(_:)))
    private var typingCardPreview: TypingCardPreview?
    private var typingCardPNG: Data?
    /// The figures the card on screen was drawn from; saved with it.
    private var typingCardFigures: TypingCardSnapshot?
    private var typingCardStore = TypingCardStore()
    private var typingCardSavingPhoto = false
    #if KEYBOARD_LAYOUT_TESTS
    var developmentCardFullAccess: Bool?
    #endif
    private var canExportTypingCard: Bool {
        #if KEYBOARD_LAYOUT_TESTS
        if let developmentCardFullAccess { return developmentCardFullAccess }
        #endif
        return hasFullAccess
    }
    /// Whole-session totals behind the typing signature.
    private var session = TypingSessionTotals()
    /// Keeps the typing readout moving after typing stops.
    private var statsTimer: Timer?
    private var isDefaultBuffer: Bool { bufferEnabled && selectedPlugin == nil }
    var defaultClockNow: () -> TimeInterval = { ProcessInfo.processInfo.systemUptime }
    private var uptime: TimeInterval { defaultClockNow() }
    private let preferencesStore = KeyboardPreferenceStore()
    private var preferences = KeyboardPreferences()
    private let runner = BufferPluginRunner()
    private let appleTranslation = AppleTranslationPlugin()
    private let speaker = BlockSpeaker()
    private var selectedPlugin: KeyboardPlugin?
    private var languages: [Locale.Language] = []
    private let insertButton = InsertKeycapButton(), stopButton = KeycapButton()
    /// The plane key once a computer is paired. Return goes on putting the Buffer into the app, a tap
    /// for the next block and a hold for all of it, as the plane key does for everyone else.
    private let sendButton = KeycapButton()
    /// What the plane key offers; its menu is made anew only when this changes.
    private struct SendTargets: Equatable { var computers: [KeyboardDevices.Computer], direct: KeyboardDevices.Computer? }
    private var sendTargets: SendTargets?
    /// Set while the plane key shows that a text has gone.
    private var sentMark: DispatchWorkItem?
    /// AI plugins never run on their own: Run is the only trigger.
    private let runButton = KeycapButton()
    /// Experimental schemes that replace the keys (each opted into in the app; voice also needs Full Access).
    private let voicePanel = VoiceInputPanel(), handwritingPanel = HandwritingInputPanel()
    private var extraPanels: [ExtraSchemePanel] { [voicePanel, handwritingPanel] }
    private let dictation = KeyboardDictation()
    private let handwriting = HandwritingRecognizer()
    private var lastMarkedExtra: ExtraScheme?? = .none
    /// The voice/handwriting composition ("走带"); never saved.
    private var tape = InputTape()
    /// Space/Return was pressed while cells were still recognizing: send once they are filled.
    private var tapeCommitRequested = false
    /// The live voice utterance whose words are still being replaced on the tape.
    private var voiceGroup: UUID?
    /// The voice problem currently shown in the prompt, so only it gets cleared.
    private var voiceError: String?
    private var selectedExtra = UserDefaults.standard.string(forKey: "extraScheme.selected").flatMap(ExtraScheme.init(rawValue:)) {
        didSet { UserDefaults.standard.set(selectedExtra?.rawValue, forKey: "extraScheme.selected") }
    }
    /// The extra scheme in use, if the app still enables it and this keyboard may run it.
    private var activeExtra: ExtraScheme? {
        guard let selectedExtra, selectedExtra.isEnabled else { return nil }
        return selectedExtra == .voice && !hasFullAccess ? nil : selectedExtra
    }
    private struct PendingPaste {
        let id = UUID()
        var text: String?
        let target: UUID, plugin: KeyboardPlugin?
        let savedBuffer: BufferSession
        var expectedRevision: UUID
        var restoreBuffer = false
        var collectOnly = false
    }
    /// Bound to the same field, Buffer and plugin across iOS's paste alert.
    private var pendingPaste: PendingPaste?
    private var clipboardStore = TextClipboardStore()
    private let clipboardView = TextClipboardPanel()
    private var clipboardEntries: [TextClipboardStore.Entry] = []
    private struct ClipboardPresentation {
        let id = UUID(), target: UUID, revision: UUID
        /// The Buffer's switch may change this while the panel stays open.
        var plugin: KeyboardPlugin?
        let wasAutoSuspended: Bool, fullAccess: Bool
        let autoDelay: Double
        var mayResumeAuto = true
        /// 信箱 in place of the clipboard history: the same panel, under the same rules.
        var showsInbox = false
    }
    private var clipboardPresentation: ClipboardPresentation?
    /// 胶囊 › 笔记: texts kept on this phone to use again. The list is read when its page shows.
    private var noteStore = CapsuleNoteStore()
    private let notesView = CapsuleNotesPanel()
    private var notes: [CapsuleNoteStore.Item] = []
    private enum CapsulePage: String { case clipboard, notes }
    private var capsulePage = CapsulePage.clipboard
    /// The note whose text was put into the Buffer to be edited; saving the Buffer's text writes it back.
    private var editingNote: UUID?
    private var clipboardMessage = ""
    /// Text from and to the user's other devices.
    private var devices = KeyboardDevices.shared
    private var devicesOpening: DispatchWorkItem?
    /// Somebody is signed in, and the service is on.
    private var offersDevices = false
    private let inboxView = DeviceInboxPanel()
    private let computersView = DeviceComputersPanel()
    /// What the user's computers gave when asked for their clipboards, while 信箱 › 电脑 shows. In memory
    /// only: gone with the page, and nothing of it goes anywhere unless the user takes or keeps a text.
    private var fetched: [DeviceID: DeviceComputersPanel.Fetch] = [:]
    /// Counts the times that was dropped, so that an answer for a page that is gone is dropped too.
    private var fetchRound = 0
    /// New when the open list showed them. Showing makes them seen; the dots stay until it closes.
    private var freshTexts: Set<String> = []
    /// What can go to the user's computers now, or else why nothing can.
    private enum ComputerSending: Equatable {
        /// Nobody is signed in: the keyboard does not bring it up.
        case hidden
        /// `short` is for the menu, `full` for the panel.
        case blocked(short: String, full: String)
        /// The plane key sends to them. There are none for the moment it takes to read them.
        case ready([KeyboardDevices.Computer])
    }
    private var offeredHostText: HostTextSnapshot?
    private var hostImportTask: Task<Void, Never>?
    private var bufferImportEpoch = UUID()
    private var wasOfferingHostText = false
    #if KEYBOARD_LAYOUT_TESTS
    var developmentClipboardAccess: Bool?
    var developmentReadClipboard: (() -> String?)?
    var developmentDeviceAccess: Bool?
    #endif
    /// Without Full Access a keyboard has no network and cannot write what it shares with the app.
    private var canUseDevices: Bool {
        #if KEYBOARD_LAYOUT_TESTS
        if let developmentDeviceAccess { return developmentDeviceAccess }
        #endif
        return hasFullAccess
    }
    private var canReadClipboard: Bool {
        #if KEYBOARD_LAYOUT_TESTS
        if let developmentClipboardAccess { return developmentClipboardAccess }
        #endif
        return hasFullAccess
    }
    /// Left of the output line: display-only light for the output's state.
    private let statusLight = StatusLight()
    private var lastRunFailed = false
    /// Translate settings rows, kept across renders so the rollers keep their position.
    private let languageRow = LanguagePairRow(), speakRow = PanelSwitchRow()
    /// The idle candidate row: where the keyboard is.
    private let entries = KeyboardEntryBar()
    /// The Buffer's tools, in a column left of its keys: the plain Buffer, then the plugins of the quick
    /// entrance. The gear at its foot opens the settings of the tool in use. The column takes width from
    /// the keys, so it shows only while the user has it open; its first item puts it away.
    private let bufferRibbon = PanelRibbon(identifier: "keyboard.buffer.ribbon")
    private static let plainToolID = "buffer", collapseID = "collapse"
    /// Left of the input line while the column is put away: the Buffer's tool now. A tap opens the column,
    /// a hold the tool's settings.
    private let toolButton = KeycapButton()
    /// Whether the column of tools is open. Only its two keys change this, and it is kept between sessions.
    private var toolsExpanded = UserDefaults.standard.bool(forKey: "buffer.toolsExpanded")
    /// The tool the Buffer had when it was last used. It comes back when the Buffer opens again.
    private var lastTool: String? = UserDefaults.standard.string(forKey: "buffer.lastTool")
    /// Buffer, plugin and keyboard settings, 胶囊 and 信箱, drawn over the keys.
    private let panel = KeyboardPanel()
    private var panelOpen = false { didSet { if !panelOpen { keyboardSettingsOpen = false } } }
    /// The open panel is the keyboard's own settings. They do not need the Buffer.
    private var keyboardSettingsOpen = false
    /// The ribbon's choice in each panel that has more than one page.
    private var keyboardSettingsPage = "scheme", bufferSettingsPage = "tool"
    private enum MailboxPage: String { case inbox, computers }
    private var mailboxPage = MailboxPage.inbox
    /// What the keyboard settings offer, by ribbon page. Built with the menu they come from.
    private struct KeyboardSettingsPage {
        var item: RibbonItem
        var elements: [UIMenuElement]
    }
    private var keyboardSettingsPages: [KeyboardSettingsPage] = []
    private var keyboardMenu: UIMenu?
    /// Entries that put something over the keys or over this panel: choosing one closes the settings.
    private var closingSettingActions = Set<ObjectIdentifier>()
    /// Entries that do something once, as opposed to a choice that stays on.
    private var oneShotSettingActions = Set<ObjectIdentifier>()
    /// What fills the lower area: the keys (and their settings, or the Buffer's, over them), 胶囊 or 信箱.
    /// The Buffer is a layer above any of the three, with its own switch.
    private var selectedEntry: KeyboardEntry {
        if panelOpen, let browser = clipboardPresentation { return browser.showsInbox ? .mailbox : .capsule }
        return .keyboard
    }
    private var needsPluginResult: Bool { selectedPlugin != nil }
    private var realtime: Bool { selectedPlugin == .translate }

    private var currentDocument: UUID?
    private var onscreen = false
    private var expanded = false
    private let bottom = UIStackView(), candidateStrip = CandidateStrip()
    private let handPreview = ChordHandPreviewView()
    private var bottomKeyWidths: [NSLayoutConstraint] = []
    private var spaceMinimumWidth: NSLayoutConstraint?
    private var customLayoutSnapshot: CustomKeyboardLayout?
    private var syncingCustomLayout = false
    private let customGlobeSpacer = UIView()
    private let customEmojiKey = KeycapButton(), customBufferKey = KeycapButton()
    private let symbolsKey = KeycapButton(), resetKey = KeycapButton()
    /// The nine-key left column: a scrolling list of Chinese marks.
    private let punctuationList = NineKeyPunctuationList()
    private let spellingStrip = NineKeySpellingStrip()
    private var symbolPage = false
    /// The nine-key 1 (@#) key shows its symbols in the candidate row until one is chosen.
    private var punctuationOpen = false
    /// Offered in the candidate row by the nine-key 1 (@#) key. The Chinese marks are in the left column.
    static let nineKeySymbols = ["@", "#", ".", "/", "-", "_", ":", "~", "*", "&", "%", "+", "=", "$"]
    /// No key has been typed since the number page opened from letters.
    private var numberPageFresh = false
    private lazy var nineKeySpelling: NineKeyPinyin = {
        let url = Bundle.main.url(forResource: "EngineData", withExtension: nil)?.appendingPathComponent("nine-key-syllables.json")
        let syllables = url.flatMap { try? Data(contentsOf: $0) }.flatMap { try? JSONDecoder().decode([String].self, from: $0) } ?? []
        return NineKeyPinyin(syllables: syllables)
    }()
    private var customFunctions: [CustomKeyAction: UIView] {
        [.space: spaceKey, .backspace: deleteButton, .enter: returnKey, .shift: shiftButton,
         .numbers: numbers, .language: bottomLanguage, .emoji: customEmojiKey, .buffer: customBufferKey]
    }
    private var standardFunctions: [StandardKeyControl: UIView] {
        var values = Dictionary(uniqueKeysWithValues: customFunctions.compactMap { key, value in
            StandardKeyControl(rawValue: key.rawValue).map { ($0, value) }
        })
        values[.symbols] = symbolsKey; values[.punctuation] = punctuationList; values[.reset] = resetKey
        return values
    }
    private var usesNineKeyEngine: Bool {
        if importedSchemeSelection != nil { return importedNineKeyEngine }
        return preferences.ordinaryLayout == .nineKey && customLayoutSnapshot == nil && scheme == .pinyin
    }
    private var usesNineKey: Bool { usesNineKeyEngine && !directEnglish && !surface.shifted && !surface.numeric && !surface.emojiMode }
    /// The orthogonal two-hand grid. It is only a layout: any 26-key scheme can tap on it, with or without the chord plugin.
    private var usesChordLayout: Bool { preferences.ordinaryLayout == .orthogonal }
    /// Reading plugin state hashes packages, so it is sampled at presentation and on plugin changes, never per render.
    private var chordPluginOn = false
    /// Slide chords exist only in the isaac2026 scheme, which appears when the chord plugin is on. Set by `choose`.
    private var chordSchemeOn = false
    private var chordsResolve: Bool { usesChordLayout && chordSchemeOn && importedSchemeSelection == nil }
    private var compactTypingKeys: Bool { surface.chordMode && !surface.numeric && !surface.emojiMode }
    /// Built-in Chinese input shows Chinese marks on the standard 123 and #+= pages and types
    /// them as shown. Chord keeps its own number page; imported schemes own their punctuation.
    private var chineseNumberPages: Bool { !directEnglish && importedSchemeSelection == nil && !usesChordLayout }
    private let status = PromptLabel(), source = SingleLineTextView(), result = SingleLineTextView(), surface = KeySurface()
    private let bufferPanel = UIView(), insertionSlot = UIView(), candidatePanel = CandidatePanelView()
    /// The candidate row's left corner while something other than the entries fills the row: it brings them back.
    private let backButton = KeycapButton()
    private let deleteButton = RepeatKeycapButton()
    /// Chord mode swaps Delete into the right-hand 中/EN cell and 中/EN into Delete's slot.
    private let chordDelete = RepeatKeycapButton(), bottomLanguage = KeycapButton()
    private var deletionTarget: UUID?
    /// A held Delete that started on Buffer text stops when the Buffer empties, never
    /// running on into the app's text.
    private var deletingBuffer = false
    private let returnKey = KeycapButton()
    private enum ReturnAction: Equatable { case confirm, insertBuffer, waiting, host }
    private struct ReturnPressContext: Equatable {
        var action: ReturnAction
        var insertion: InsertionContext
        var rawInput: String
        var buffered: Bool
    }
    private var pressedReturn: ReturnPressContext?
    /// The same state drives the label and action in every layout and theme.
    private var returnAction: ReturnAction {
        if hasComposition || !engine.rawInput.isEmpty { return .confirm }
        if bufferEnabled && !bufferIsEmpty {
            if buffer.generating { return .waiting }
            return (needsPluginResult ? buffer.pluginPending : buffer.pending).isEmpty ? .waiting : .insertBuffer
        }
        return .host
    }
    private var returnPressContext: ReturnPressContext {
        .init(action: returnAction, insertion: insertionContext, rawInput: engine.rawInput, buffered: bufferEnabled)
    }
    /// With the Buffer on but empty, Delete and Return act on the app's field directly.
    private var bufferIsEmpty: Bool {
        buffer.source.isEmpty && !hasComposition && !buffer.generating && engine.rawInput.isEmpty
            && (needsPluginResult ? buffer.pluginPending : buffer.pending).isEmpty
    }
    private var editsHost: Bool { !bufferEnabled || bufferIsEmpty }
    /// App text before the caret when it was last known to be ours; nil until read.
    private var hostSnapshot: String?
    /// App text after the caret at that time; dictation never changes it, a caret move does.
    private var hostAfter: String?
    private var captureTimer: Timer?
    private var lastHostTextChange: TimeInterval = -.infinity
    private var directEnglish: Bool { importedSchemeSelection != nil ? importedSchemeEnglish : (scheme == .english || preferences.englishInput) }
    private let globe = KeycapButton(), numbers = KeycapButton(), shiftButton = KeycapButton(), spaceKey = SpaceCursorButton()
    private let spaceKeys = UIStackView()
    private var highlightIndex: Int?
    private var caretSteps = 0
    /// Set while the left Space is extending a Buffer selection on hold.
    /// Associated words offered after a Chinese commit, shown while nothing is composed.
    private var associations: [String] = []
    /// Last Chinese commit, so the next consecutive one can be learned as its successor.
    private var lastCommitted: String?
    private lazy var associationIndex: AssociationIndex? = Bundle.main.url(forResource: "EngineData", withExtension: nil)
        .flatMap { AssociationIndex(contentsOf: $0.appendingPathComponent("associations.tsv")) }
    private var associationHistory = AssociationHistory()
    private var associationStore = AssociationHistoryStore()
    private var associationHistoryRevision: UUID?
    private var associationHistoryLoaded = false, associationHistoryChanges = 0
    private var showingAssociations: Bool { snapshot.candidates.isEmpty && !associations.isEmpty }
    private var height: NSLayoutConstraint!
    private var hostEdges = [NSLayoutConstraint]()
    /// Fills any part of the host container that sits above the content, so a
    /// container height the host never corrects does not stay blank.
    private let gapPlaceholder = HeightGapPlaceholder()
    private var gapRecoveryAttempts = 0
    private var gapRecovery: DispatchWorkItem?
    /// Delays before each bounded height re-request while the gap persists.
    private static let gapRecoveryDelays: [TimeInterval] = [0.12, 0.3, 0.7, 1.5]
    /// True from viewDidLoad until the host's provisional height has been answered.
    private var awaitingProvisionalHeight = false
    /// Extra height requested while the host settles its first frame.
    private var heightNudge: CGFloat = 0
    /// Where `updateHeight` last took its width from; "screen" means the view and container had no width yet.
    private var heightWidthSource = "view"
    private var heightDiagnostic = KeyboardHeightDiagnostic()
    private static let heightLog = Logger(subsystem: "org.scholay.rimes.ios.keyboard", category: "height")
    private static let heightNudgeDuration: TimeInterval = 0.25
    /// When viewDidLoad prepared the first presentation; nil once it was used.
    private var preparedAt: TimeInterval?
    private var preparingPresentation = false
    private struct MenuState: Equatable {
        var scheme: InputScheme
        var chordScheme = false
        var chordPlugin = false
        var imported: RimeSchemeSelection?
        var importedLayouts: ImportedRimeKeyboardLayouts?
        var nineKeyEngine: Bool
        var schemas: [String]
        var haptics: Bool
        var hapticStrength: HapticStrength
        var sounds: Bool
        var traditional: Bool
        var theme: StatusSkin
        var layout: OrdinaryKeyboardLayout
        var customLayout: Bool
        var directSwipeSymbols: Bool
        var swipeSymbols: Bool
        var english: Bool
        var utilityCells: Bool
        var language: String?
    }
    private var menuState: MenuState?
    private struct SkinState: Equatable {
        var theme: StatusSkin
        var chord: Bool
        var nineKey: Bool
        var legacy = false
    }
    private var skinState: SkinState?
    private var chordPreview = ""
    private var hasComposition: Bool { !snapshot.preedit.isEmpty || surface.isChordActive }
    private var compositionText: String {
        // The tape is the voice/handwriting composition: shown in the field like a preedit.
        if activeExtra != nil { return tape.text }
        var preedit = snapshot.preedit
        if usesNineKey, !preedit.isEmpty, let reading = engine.candidateReadings.first,
           !reading.isEmpty, reading.utf8.allSatisfy({ (97...122).contains($0) || $0 == 32 || $0 == 39 }),
           NineKeyPinyin.digits(for: reading).filter({ $0.isNumber }) == NineKeyPinyin.digits(for: engine.rawInput).filter({ $0.isNumber }) {
            preedit = reading.replacingOccurrences(of: " ", with: "'")
        }
        return [preedit, chordPreview].filter { !$0.isEmpty }.joined(separator: " ")
    }
    private var consentThisSession = Set<String>()
    private struct PendingAIConsent {
        let id = UUID()
        let provider: ProviderConfiguration
        let plugin: KeyboardPlugin
        let authorization: String
        let revision: UUID
        let target: UUID
    }
    private var pendingAIConsent: PendingAIConsent?
    private var canRunAI: Bool {
        #if KEYBOARD_LAYOUT_TESTS
        if let developmentAIFullAccess { return developmentAIFullAccess }
        #endif
        return hasFullAccess
    }
    private struct InsertionContext: Equatable {
        var target: UUID?, revision: UUID, plugin: KeyboardPlugin?, authorization: String?, blocks: [String]
    }
    private var pressedInsertion: InsertionContext?
    /// Smooths streamed output: text arrives in bursts, the line shows it at an even pace.
    private lazy var reveal = StreamReveal(line: result) { [weak self] in self?.render() }
    private var revealGeneration: UUID?
    /// Thinking is shown as readable captions, not a racing ticker.
    private lazy var caption = ThinkingCaption(line: result)
    private var insertionContext: InsertionContext {
        InsertionContext(target: currentDocument, revision: buffer.sourceRevision, plugin: selectedPlugin,
                         authorization: selectedPlugin.flatMap { pluginAuthorization($0.gateID) }, blocks: needsPluginResult ? buffer.pluginPending : buffer.pending)
    }
    override func viewDidLoad() {
        super.viewDidLoad()
        preferences = preferencesStore.load(); surface.feedback.enabled = preferences.haptics; surface.feedback.strength = preferences.hapticStrength
        surface.feedback.soundEnabled = preferences.keySounds
        // Draw keys only. Hosts built with current SDKs place third-party
        // keyboards in the system's own rounded, translucent container; an
        // opaque fill here covered it with a mismatched colour and square
        // corners. A clear root lets that container show in every host.
        view.backgroundColor = .clear
        gapPlaceholder.backgroundColor = .clear
        gapPlaceholder.onGapChange = { [weak self] in self?.heightGapDidChange($0) }
        view.addSubview(gapPlaceholder)
        // Sits directly above the content; its top follows the host container
        // (see hostEdges), so its height is exactly the uncovered gap.
        NSLayoutConstraint.activate([
            gapPlaceholder.leadingAnchor.constraint(equalTo: view.leadingAnchor),
            gapPlaceholder.trailingAnchor.constraint(equalTo: view.trailingAnchor),
            gapPlaceholder.bottomAnchor.constraint(equalTo: view.topAnchor),
            gapPlaceholder.heightAnchor.constraint(greaterThanOrEqualToConstant: 0)
        ])
        // A provisional host frame must not become a competing height constraint.
        view.translatesAutoresizingMaskIntoConstraints = false
        inputView?.allowsSelfSizing = true
        height = view.heightAnchor.constraint(equalToConstant: 0)
        height.identifier = "RIMES.keyboard.contentHeight"
        for item in [bufferPanel, candidatePanel, spellingStrip, bufferRibbon, surface, bottom, voicePanel, handwritingPanel, status, panel] { view.addSubview(item) }
        configureExtraSchemes()
        spellingStrip.isHidden = true
        spellingStrip.onSelect = { [weak self] spelling in self?.selectNineKeySpelling(spelling) }
        panel.isHidden = true
        panel.onPress = { [weak self] in self?.surface.feedback.send(.press) }
        panel.onClose = { [weak self] in self?.closePanel() }
        panel.ribbon.onSelect = { [weak self] id in self?.turnRibbon(to: id) }
        candidatePanel.addSubview(candidateStrip); candidatePanel.addSubview(backButton); candidatePanel.addSubview(handPreview); candidatePanel.addSubview(entries)
        typingStats.accessibilityIdentifier = "keyboard.buffer.metrics"
        typingStats.isUserInteractionEnabled = false
        bufferPanel.addSubview(toolButton); bufferPanel.addSubview(insertionSlot); bufferPanel.addSubview(runButton); bufferPanel.addSubview(statusLight)
        statusLight.accessibilityIdentifier = "keyboard.buffer.status"
        // A tap moves to the next look among those chosen in settings.
        statusLight.onCycleSkin = { [weak self] in
            guard let self else { return }
            let skins = StatusSkin.rotation(self.preferences.statusSkinRotation)
            let next = skins.firstIndex(of: self.statusLight.skin.canonical).map { skins[($0 + 1) % skins.count] } ?? skins[0]
            self.surface.feedback.send(.press); self.selectKeyboardTheme(next)
        }
        configureLanguageRows()
        configure(runButton, "") { [weak self] in self?.runSelectedPlugin() }
        runButton.symbol("play.fill", label: L("执行插件", "Run plugin"))
        bufferRibbon.isHidden = true
        bufferRibbon.holdHint = L("按住打开它的设置", "Hold for its settings")
        bufferRibbon.onPress = { [weak self] in
            self?.surface.feedback.send(.press); self?.surface.cancel(); self?.insertButton.cancelPress(); self?.cancelDeletes()
        }
        bufferRibbon.onSelect = { [weak self] id in id == Self.collapseID ? self?.setToolsExpanded(false) : self?.pickTool(self?.tool(id)) }
        configure(toolButton, "") { [weak self] in self?.setToolsExpanded(true) }
        toolButton.accessibilityHint = L("展开工具栏；按住打开它的设置", "Show the tools. Hold for its settings.")
        let toolHold = UILongPressGestureRecognizer(target: self, action: #selector(toolHeld(_:))); toolHold.minimumPressDuration = 0.45
        toolButton.addGestureRecognizer(toolHold)
        bufferRibbon.onHold = { [weak self] id in
            guard id != Self.collapseID else { return }
            self?.surface.feedback.send(.press); self?.openSettings(for: self?.tool(id))
        }
        bufferRibbon.onSettings = { [weak self] in self?.openSettings(for: self?.selectedPlugin) }
        entries.onPress = { [weak self] in
            self?.surface.feedback.send(.press); self?.surface.cancel(); self?.insertButton.cancelPress(); self?.cancelDeletes()
        }
        entries.onSelect = { [weak self] entry in self?.chooseEntry(entry) }
        entries.onHold = { [weak self] entry in self?.holdEntry(entry) }
        configure(backButton, "") { [weak self] in self?.backToEntries() }
        backButton.symbol("chevron.left", label: L("返回入口", "Back to entries"))
        insertButton.symbol("paperplane", label: L("插入下一块", "Insert next block"))
        insertButton.accessibilityHint = L("单击逐块上屏，长按一秒插入全部", "Tap for the next block; hold one second to insert all")
        insertButton.addAction(UIAction { [weak self] _ in self?.surface.feedback.send(.press) }, for: .touchDown)
        insertButton.onPressBegan = { [weak self] in self?.pressedInsertion = self?.insertionContext }
        insertButton.onHoldProgress = { [weak self] phase in
            switch phase {
            case .began(let seconds): self?.holdBar.begin(duration: seconds)
            case .cancelled: self?.holdBar.cancel()
            case .completed: self?.holdBar.complete()
            }
        }
        insertButton.onInsert = { [weak self] action in
            guard let self, self.pressedInsertion == self.insertionContext else { return }
            // A one-second hold sends everything; once the Buffer is empty it closes.
            self.deliver(all: action == .all, activelySent: true)
        }
        configure(stopButton, "") { [weak self] in
            guard let self else { return }
            self.cancelRequest(); self.status.text = self.realtime ? L("已停止；继续编辑后重新翻译", "Stopped; edit to translate again") : L("已停止；点 ▶ 重新执行", "Stopped; tap ▶ to run again"); self.render()
        }
        stopButton.symbol("stop.fill", label: L("停止处理", "Stop processing"))
        configure(sendButton, "") { [weak self] in if let self, let computer = self.sendTargets?.direct { self.sendToComputer(computer) } }
        sendButton.symbol("paperplane", label: L("发送到电脑", "Send to computer"))
        sendButton.accessibilityHint = L("按住可以选电脑", "Hold to choose a computer")
        insertionSlot.addSubview(insertButton); insertionSlot.addSubview(sendButton); insertionSlot.addSubview(stopButton)
        candidateStrip.onSelect = { [weak self] index in
            guard let self else { return }; self.collapseCandidates(); self.surface.cancel()
            self.surface.feedback.send(.selection, combination: UUID().uuidString)
            if self.activeExtra != nil { self.tape.choose(index); self.tapeChanged() }
            else if self.punctuationOpen { self.choosePunctuation(index) }
            else if self.showingAssociations { self.chooseAssociation(index) } else { self.receive(self.engine.candidate(index)) }
        }
        candidateStrip.onPress = { [weak self] in self?.surface.feedback.send(.press) }
        candidateStrip.onExpand = { [weak self] in self?.expanded.toggle(); self?.resize() }
        for (line, name) in [(source, "source"), (result, "result")] {
            line.accessibilityIdentifier = "keyboard.buffer.\(name)"
            bufferPanel.addSubview(line)
        }
        source.role = .input; result.role = .output
        // Tapping an output block reads it aloud without sending it; tap again to hear it again.
        result.onTapBlock = { [weak self] index in self?.readOutputBlock(index) }
        result.onTapBackground = { [weak self] in if self?.isDefaultBuffer == true { self?.showTypingCard() } }
        result.addSubview(typingStats)
        aiMark.isHidden = true; aiMark.accessibilityIdentifier = "keyboard.buffer.aiMark"
        bufferPanel.addSubview(aiMark)
        bufferPanel.addSubview(holdBar)
        refreshPluginMenu()
        if #available(iOS 26, *) {
            Task { [weak self] in
                let languages = await LanguageAvailability().supportedLanguages
                guard let self else { return }; self.languages = languages.sorted { $0.minimalIdentifier < $1.minimalIdentifier }; self.render()
            }
        }
        surface.onTypingPress = { [weak self] in self?.noteTypingKey() }
        surface.onKey = { [weak self] in self?.type($0) }
        surface.onAlternate = { [weak self] text in self?.insertAlternate(text) }
        surface.onEmoji = { [weak self] text in
            guard let self, self.onscreen else { return }
            self.surface.cancel(); self.settle(); self.breakAssociationChain(); self.insert(text); self.render()
        }
        surface.onLanguageToggle = { [weak self] in self?.toggleLanguage() }
        surface.onModeChanged = { [weak self] in self?.render() }
        surface.onPreview = { [weak self] value in
            guard let self else { return }; self.chordPreview = value; self.render()
        }
        surface.onChord = { [weak self] resolution in
            guard let self else { return }; self.chordPreview = ""
            guard let resolution else { self.render(); return }
            self.type(resolution.input, chord: true)
        }
        bottom.distribution = .fill; bottom.spacing = 4
        configure(globe, "") {}; globe.symbol("globe", label: L("下一键盘", "Next keyboard"))
        globe.addTarget(self, action: #selector(handleInputModeList(from:with:)), for: .allTouchEvents)
        configure(numbers, "123") { [weak self] in
            guard let self else { return }; self.surface.cancel(); self.settle(); self.surface.numeric.toggle()
            self.symbolPage = false; self.numberPageFresh = self.surface.numeric
            self.numbers.setTitle(self.surface.numeric ? "ABC" : "123", for: .normal); self.render()
        }
        configure(shiftButton, "") { [weak self] in
            self?.toggleShift()
        }
        shiftButton.symbol("shift", label: L("大写切换", "Shift"))
        // Holding Shift locks capitals, like double-tapping it.
        let lockCapitals = UILongPressGestureRecognizer(target: self, action: #selector(shiftHeld(_:)))
        lockCapitals.minimumPressDuration = 0.5
        shiftButton.addGestureRecognizer(lockCapitals)
        spaceKeys.axis = .horizontal; spaceKeys.distribution = .fillEqually; spaceKeys.spacing = bottom.spacing
        spaceKeys.accessibilityIdentifier = "keyboard.spaces"
        do {
            // One Space in two halves (see SplitSpaceMachine): tap types, holds turn the other half into a control.
            let key = spaceKey
            configure(key, "") { [weak self] in
                guard let self else { return }
                self.noteTypingKey(); self.space()
            }
            key.accessibilityLabel = L("空格", "Space")
            key.accessibilityHint = L("点按输入空格；左右滑动选词，松手上屏；上下滑动换行；按住中间 1 秒移动光标；两指从两侧向中间合拢，直接把输入框文字放入缓冲区（覆盖原有内容）；两指同时上滑打开缓冲区，下滑关闭", "Tap for space. Slide sideways to pick a word and lift to commit. Slide up or down to turn candidate lines. Hold the middle for 1 second to move the cursor. Pinch two fingers from the sides to the middle to put the field's text straight into the Buffer, replacing what it holds. Slide two fingers up to open the Buffer and down to close it.")
            let m = key.machine
            m.onCursorBegan = { [weak self] in self?.beginCaretDrag() ?? false }
            m.onCursorMove = { [weak self] steps in self?.moveCaret(steps) }
            m.onSweepBegan = { [weak self] in self?.beginSweep() ?? false }
            m.onSweepMove = { [weak self] place in self?.moveSweep(place) }
            m.onSweepEnded = { [weak self] commit in self?.endSweep(commit: commit) }
            m.onRollerBegan = { [weak self] in self?.beginRoller() ?? false }
            m.onRoll = { [weak self] direction in self?.rollCandidateLines(direction) }
            m.onRollerEnded = { [weak self] in self?.candidateStrip.endWheel() }
            m.onPinch = { [weak self] in self?.pinchHostTextIntoBuffer() }
            m.onPairSlide = { [weak self] direction in self?.slideBuffer(open: direction > 0) }
            spaceKeys.addArrangedSubview(key)
        }
        for delete in [deleteButton, chordDelete] {
            delete.symbol("delete.left", label: L("删除", "Delete"))
            delete.onPressBegan = { [weak self, weak delete] in
                guard let self, self.onscreen, let target = self.currentDocument,
                      target == DocumentIdentity.read(self.textDocumentProxy) else { return false }
                self.noteTypingKey(backspace: true)
                self.deletionTarget = target; self.deletingBuffer = !self.editsHost
                self.surface.cancel(); self.insertButton.cancelPress()
                if delete !== self.deleteButton { self.deleteButton.cancelPress() } else { self.chordDelete.cancelPress() }
                return true
            }
            delete.onDelete = { [weak self] in
                guard let self, self.onscreen, self.deletionTarget == self.currentDocument,
                      self.currentDocument == DocumentIdentity.read(self.textDocumentProxy) else { return false }
                if self.deletingBuffer && self.editsHost { return false }
                self.surface.feedback.send(.press); self.backspace(); return self.onscreen
            }
        }
        chordDelete.compactCap = true; chordDelete.titleHorizontalInset = 2
        surface.languageCellView = chordDelete
        configure(bottomLanguage, "中") { [weak self] in self?.toggleLanguage() }
        bottomLanguage.titleLabel?.font = .systemFont(ofSize: 18, weight: .medium)
        let enter = returnKey; configure(enter, "") { [weak self] in
            guard let self else { return }
            defer { self.pressedReturn = nil }
            // A pending block can be auto-inserted while a finger is down. That
            // same release must not turn into the host's Send action.
            if let pressed = self.pressedReturn, pressed != self.returnPressContext { return }
            self.noteTypingKey(); self.enter()
        }
        enter.addAction(UIAction { [weak self] _ in
            self?.pressedReturn = self?.returnPressContext
            // Insert on the Return key also sends everything when held a second; the edge line shows the hold.
            if self?.returnAction == .insertBuffer { self?.holdBar.begin(duration: InsertionPress.holdDuration) }
        }, for: .touchDown)
        enter.addAction(UIAction { [weak self] _ in self?.holdBar.cancel() }, for: [.touchUpInside, .touchUpOutside, .touchCancel])
        enter.addAction(UIAction { [weak self] _ in self?.pressedReturn = nil }, for: [.touchCancel, .touchUpOutside])
        returnHold.minimumPressDuration = InsertionPress.holdDuration; returnHold.allowableMovement = 20; returnHold.isEnabled = false
        enter.addGestureRecognizer(returnHold)
        enter.titleLabel?.adjustsFontSizeToFitWidth = true; enter.titleLabel?.minimumScaleFactor = 0.7
        // Labels never decide a key's width: the width constraints win over the text's own size.
        for key in [globe, numbers, shiftButton, deleteButton, bottomLanguage, enter] { key.setContentCompressionResistancePriority(.defaultLow, for: .horizontal) }
        for item in [globe, numbers, shiftButton, spaceKeys, deleteButton, bottomLanguage, enter] { bottom.addArrangedSubview(item) }
        // The functional widths never depend on the optional globe; its removal widens Space.
        for item in [globe, numbers, shiftButton, deleteButton, bottomLanguage, enter] {
            let width = item.widthAnchor.constraint(equalTo: bottom.widthAnchor, multiplier: 1 / 7.5, constant: -20 / 7.5)
            width.priority = .defaultHigh; width.isActive = true; bottomKeyWidths.append(width)
        }
        spaceMinimumWidth = spaceKeys.widthAnchor.constraint(greaterThanOrEqualTo: numbers.widthAnchor, multiplier: 2.5)
        spaceMinimumWidth?.isActive = true
        configure(customEmojiKey, "") { [weak self] in self?.surface.showEmoji() }
        customEmojiKey.symbol("face.smiling", label: L("表情", "Emoji"))
        customEmojiKey.accessibilityIdentifier = "keyboard.custom.emoji"
        configure(customBufferKey, "") { [weak self] in self?.switchBuffer() }
        customBufferKey.symbol("square.stack.3d.up", label: L("缓冲区开关", "Toggle Buffer"))
        customBufferKey.accessibilityIdentifier = "keyboard.custom.buffer"
        configure(symbolsKey, "#+=") { [weak self] in
            guard let self else { return }; self.settle()
            if !self.surface.numeric { self.numberPageFresh = true }
            self.surface.numeric = true; self.symbolPage.toggle(); self.render()
        }
        configure(resetKey, "重输") { [weak self] in
            guard let self, self.usesNineKey, !self.engine.rawInput.isEmpty else { return }
            self.surface.cancel(); self.engine.clear(); self.snapshot = .init(); self.render()
        }
        resetKey.accessibilityLabel = L("重输", "Clear input")
        punctuationList.onSelect = { [weak self] mark in
            guard let self, self.usesNineKey else { return }
            self.surface.feedback.send(.press); self.punctuationOpen = false; self.collapseCandidates()
            self.insertAlternate(mark)
        }
        punctuationList.accessibilityLabel = L("中文标点", "Chinese punctuation")
        for (id, button) in [("symbols", symbolsKey), ("reset", resetKey)] {
            button.accessibilityIdentifier = "keyboard.nineKey.\(id)"
        }
        status.font = .systemFont(ofSize: 13); status.numberOfLines = 3
        for (item, id) in [(toolButton, "buffer.tool"), (runButton, "plugin.run"), (insertButton, "insert"), (sendButton, "send"), (stopButton, "stop"), (backButton, "entries.back"), (globe, "globe"), (spaceKey, "space"), (shiftButton, "shift"), (deleteButton, "delete"), (chordDelete, "delete.chord"), (bottomLanguage, "mode.bottom"), (enter, "enter")] {
            item.accessibilityIdentifier = "keyboard.\(id)"
        }
        NotificationCenter.default.addObserver(self, selector: #selector(hostResigned), name: .NSExtensionHostWillResignActive, object: nil)
        NotificationCenter.default.addObserver(self, selector: #selector(resume), name: .NSExtensionHostDidBecomeActive, object: nil)
        // Load the selected scheme/layout before publishing any height. Startup
        // must not advertise a default layout and correct it after presentation.
        preparePresentation()
        preparedAt = ProcessInfo.processInfo.systemUptime
        awaitingProvisionalHeight = true
        height.isActive = true
    }
    private func preparePresentation() {
        preparingPresentation = true
        reloadPreferences(); choose(preferences.scheme)
        preparingPresentation = false
        render()
    }
    /// Opens the words of the chosen scheme once the keyboard shows. When that fails, choosing it again says why
    /// and falls back.
    private func openWords() {
        guard showing, onscreen, !engine.wake() else { return }
        choose(preferences.scheme)
    }
    override func viewWillAppear(_ animated: Bool) {
        super.viewWillAppear(animated); onscreen = true; showing = true
        gapRecoveryAttempts = 0
        if currentDocument != DocumentIdentity.read(textDocumentProxy) { delivery.abandonMarkedText(); cancelRequest(); buffer = .init() }
        currentDocument = DocumentIdentity.read(textDocumentProxy)
        devices.onChange = { [weak self] in self?.devicesChanged() }
        // viewDidLoad has just loaded the preferences and scheme for this first
        // presentation; loading them again only keeps the host on its provisional
        // height for longer. Later presentations reload as before.
        if let preparedAt, ProcessInfo.processInfo.systemUptime - preparedAt < 1 { openWords(); render() } else { preparePresentation() }
        preparedAt = nil
        // Register the height with the host now, not only once fully presented.
        reassertHeight()
    }
    override func viewDidAppear(_ animated: Bool) {
        super.viewDidAppear(animated)
        #if DEBUG
        SharedStorageDeviceSmoke.keyboard(fullAccess: hasFullAccess)
        #endif
        // Keep the native remote-host sizing registration. This preserves height
        // changes for Buffer and candidates; it does not eliminate iOS cold-start
        // presentation flicker on its own.
        // The provisional height arrives before this point; a later gap (Buffer or
        // candidates closing while the container lags) is an ordinary resize.
        awaitingProvisionalHeight = false
        reassertHeight()
        // The first gap can be laid out before the keyboard is presented. Its
        // height may stay unchanged, so do not wait for another gap callback.
        scheduleGapRecovery()
        releaseEdgeTouchDelay(); surface.feedback.prepare(); metrics.presented(since: initializationStart)
        openDevices()
    }
    /// Registers the content height with the host again, as on first display,
    /// without waiting for a new presentation.
    private func reassertHeight() {
        guard height != nil else { return }
        height.isActive = false
        updateHeight()
        height.isActive = true
        view.invalidateIntrinsicContentSize()
        view.setNeedsLayout()
        view.superview?.setNeedsLayout()
    }
    private func heightGapDidChange(_ gap: CGFloat) {
        gapRecovery?.cancel(); gapRecovery = nil
        answerProvisionalHeight(gap: gap)
        guard gap > 0.5 else { gapRecoveryAttempts = 0; return }
        scheduleGapRecovery()
    }
    /// On a cold start the host first gives the keyboard a provisional height of its
    /// own (it varies by host app and by what was on screen before) and would draw
    /// that for a few frames: a tall empty panel above the keys. Changing the request
    /// at the instant that height arrives makes the host draw its first frame at the
    /// requested size instead. One extra point is enough; it is given back shortly after.
    /// See validation/keyboard-height-20261012.md.
    private func answerProvisionalHeight(gap: CGFloat) {
        guard awaitingProvisionalHeight, onscreen, gap > 0.5, let container = view.superview?.bounds.height,
              container < (view.window?.windowScene?.screen.bounds.height ?? UIScreen.main.bounds.height) - 1 else { return }
        awaitingProvisionalHeight = false
        heightNudge = 1
        updateHeight(); view.setNeedsLayout(); view.superview?.setNeedsLayout()
        DispatchQueue.main.asyncAfter(deadline: .now() + Self.heightNudgeDuration) { [weak self] in
            guard let self, self.heightNudge != 0 else { return }
            self.heightNudge = 0
            self.updateHeight(); self.view.setNeedsLayout(); self.view.superview?.setNeedsLayout()
        }
    }
    /// The container stays taller than the content: the placeholder covers it, and
    /// the height is asked for again a bounded number of times.
    private func scheduleGapRecovery() {
        guard onscreen, gapPlaceholder.gap > 0.5, gapRecovery == nil,
              gapRecoveryAttempts < Self.gapRecoveryDelays.count else { return }
        let work = DispatchWorkItem { [weak self] in
            guard let self else { return }
            self.gapRecovery = nil
            guard self.onscreen, self.gapPlaceholder.gap > 0.5 else { return }
            self.gapRecoveryAttempts += 1
            self.reassertHeight()
            self.scheduleGapRecovery()
        }
        gapRecovery = work
        DispatchQueue.main.asyncAfter(deadline: .now() + Self.gapRecoveryDelays[gapRecoveryAttempts], execute: work)
    }
    /// iOS edge-swipe recognizers above the keyboard hold back touches that start
    /// near the screen edges until a swipe is ruled out, so quick taps on the outer
    /// keys feel dead and long presses land late. Keys own their touches: let them
    /// begin immediately. The system gestures themselves stay enabled.
    private func releaseEdgeTouchDelay() {
        var node: UIView? = view
        while let current = node {
            for recognizer in current.gestureRecognizers ?? [] where recognizer.delaysTouchesBegan { recognizer.delaysTouchesBegan = false }
            node = current.superview
        }
    }
    override func viewWillDisappear(_ animated: Bool) {
        showing = false
        protect(); super.viewWillDisappear(animated)
    }
    @objc private func resume() {
        guard isViewLoaded, view.window != nil else { return }
        onscreen = true; currentDocument = DocumentIdentity.read(textDocumentProxy)
        gapRecoveryAttempts = 0
        reloadPreferences(); choose(preferences.scheme); render()
        scheduleGapRecovery()
        // An app also becomes active with the keyboard hidden. Nothing is opened or fetched for that.
        guard showing else { return }
        surface.feedback.prepare()
        applyPendingPaste()
        openDevices()
    }
    /// The app lost focus for a moment (a system alert, Notification Center): text is still
    /// cleared, but the Buffer and the open plugin stay, so you carry on where you were.
    @objc private func hostResigned() {
        let mode = (bufferEnabled, selectedPlugin)
        var paste = pendingPaste
        protect()
        if paste != nil { paste?.restoreBuffer = true; paste?.expectedRevision = buffer.sourceRevision; pendingPaste = paste }
        bufferEnabled = mode.0; selectedPlugin = mode.1; refreshPluginMenu(); render()
    }
    @objc private func protect() {
        // The owned host proxy is valid only while this keyboard is active.
        // Clear its unfinished mark before deactivation, then stop recovery
        // before cleanup/render can create another height-gap callback.
        delivery.discardMarkedText()
        // Losing focus can also close Buffer and change the gap during render.
        // Stop recovery centrally and mark the keyboard inactive before cleanup
        // so that neither path can enqueue another offscreen height request.
        onscreen = false
        devicesOpening?.cancel(); devicesOpening = nil
        gapRecovery?.cancel(); gapRecovery = nil
        awaitingProvisionalHeight = false; heightNudge = 0
        closeClipboard()
        cancelBufferImport(); pendingPaste = nil
        dismissTypingCard(resume: false)
        breakAssociationChain(); saveAssociationHistory()
        stopDefaultAutoSend(); liveTyping.reset()
        returnKey.cancelTracking(with: nil); pressedReturn = nil
        cancelDeletes(); shiftState = .off; punctuationOpen = false
        metrics.sampleMemory(); metrics.save()
        consentThisSession.removeAll(); speaker.stop(); dictation.cancel(); voiceGroup = nil; handwriting.cancel(); handwritingPanel.reset(); tape.clear(); tapeCommitRequested = false; session.reset(); statsTimer?.invalidate(); statsTimer = nil; surface.retire(); cancelRequest(); engine.suspend(); snapshot = .init(); buffer = .init(); bufferEnabled = false; selectedPlugin = nil; panelOpen = false; status.text = ""; refreshPluginMenu(); render()
    }
    override func viewWillTransition(to size: CGSize, with coordinator: UIViewControllerTransitionCoordinator) { cancelDeletes(); insertButton.cancelPress(); surface.retire(); super.viewWillTransition(to: size, with: coordinator); coordinator.animate(alongsideTransition: { _ in self.resize() }) }
    override func textDidChange(_ textInput: UITextInput?) {
        super.textDidChange(textInput)
        delivery.hostContextDidChange()
        delivery.finishDocumentResetIfNeeded()
        hostTextChanged()
        if currentDocument != DocumentIdentity.read(textDocumentProxy) {
            // A field change within this visible session stops work for the old
            // target, but keeps unsubmitted blocks for another explicit insertion.
            // Hiding/resigning the keyboard ends the session and clears the draft.
            if clipboardPresentation != nil { closeClipboard(); panelOpen = false }
            cancelBufferImport(); pendingPaste = nil
            cancelDeletes(); delivery.abandonMarkedText(); cancelRequest(); engine.clear(); snapshot = .init(); chordPreview = ""; surface.retire()
            dismissTypingCard(resume: false)
            stopDefaultAutoSend(); autoSuspended = true; liveTyping.reset(); breakAssociationChain()
            currentDocument = DocumentIdentity.read(textDocumentProxy); render()
        }
        if !hasFullAccess && selectedPlugin?.isAI == true { cancelRequest(); render() }
        refreshBufferImports()
        // Text the app changes on its own (Paste, Cut, Undo) never passes through render(),
        // so an auto-enabling Return (Send, Search…) would stay as it was until the next key.
        // Some hosts update hasText a turn later, so check again then.
        refreshReturnKey()
        DispatchQueue.main.async { [weak self] in self?.refreshReturnKey() }
    }
    override func selectionDidChange(_ textInput: UITextInput?) {
        super.selectionDidChange(textInput)
        delivery.hostContextDidChange()
        // A caret move without new text starts over from the new position; dictation
        // moves the caret along with its text, so that case keeps tracking.
        if !delivery.isWriting, ProcessInfo.processInfo.systemUptime - lastHostTextChange > 0.3 {
            captureTimer?.invalidate(); captureTimer = nil; hostSnapshot = nil
        }
        if !delivery.isImportingHostText { refreshBufferImports() }
        refreshReturnKey()
    }
    override func selectionWillChange(_ textInput: UITextInput?) {
        if !delivery.isWriting {
            autoClock.pause()
            cancelDeletes(); abandonHostComposition()
        }
        super.selectionWillChange(textInput)
    }
    override func textWillChange(_ textInput: UITextInput?) {
        abandonHostComposition()
        super.textWillChange(textInput)
    }
    // MARK: Dictation into the Buffer
    /// With the Buffer on, text the system writes straight into the app (the dictation
    /// microphone, mainly) is moved into the Buffer once it pauses for a second.
    private func hostTextChanged() {
        captureTimer?.invalidate(); captureTimer = nil
        lastHostTextChange = ProcessInfo.processInfo.systemUptime
        guard !delivery.isImportingHostText else { hostSnapshot = nil; return }
        guard bufferEnabled, onscreen, currentDocument != nil else { hostSnapshot = nil; return }
        let ours = delivery.isWriting || ProcessInfo.processInfo.systemUptime - delivery.lastWriteTime < 0.6
        guard !ours, hostSnapshot != nil else { snapshotHost(); return }
        let timer = Timer(timeInterval: 1.0, repeats: false) { [weak self] _ in self?.captureHostText() }
        captureTimer = timer; RunLoop.main.add(timer, forMode: .common)
    }
    private func captureHostText() {
        captureTimer = nil
        guard bufferEnabled, onscreen, let old = hostSnapshot, let target = currentDocument,
              target == DocumentIdentity.read(textDocumentProxy),
              ProcessInfo.processInfo.systemUptime - delivery.lastWriteTime >= 0.6 else { return }
        let now = textDocumentProxy.documentContextBeforeInput ?? ""
        guard (textDocumentProxy.documentContextAfterInput ?? "") == (hostAfter ?? ""),
              let added = Self.appendedText(before: old, after: now), !added.isEmpty, added.count <= 4000 else { snapshotHost(); return }
        for _ in 0..<added.count { guard delivery.deleteBackward(target: target) else { break } }
        hostSnapshot = nil
        surface.cancel(); settle(); insert(added, ordinaryEdit: false); render()
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.7) { [weak self] in
            guard let self, self.bufferEnabled, self.onscreen, self.hostSnapshot == nil else { return }
            self.snapshotHost()
        }
    }
    private func snapshotHost() {
        hostSnapshot = textDocumentProxy.documentContextBeforeInput ?? ""; hostAfter = textDocumentProxy.documentContextAfterInput ?? ""
    }
    /// Text added at the caret between two readings of the context before it. The proxy
    /// only exposes a window of that context, so an unchanged tail anchors the match.
    static func appendedText(before old: String, after new: String) -> String? {
        if old.isEmpty { return new }
        if new.hasPrefix(old) { return String(new.dropFirst(old.count)) }
        // Longest tail of the earlier text that still appears; the window may have cut its start.
        for length in [16, 12, 8, 6, 4] where length <= old.count {
            if let range = new.range(of: String(old.suffix(length)), options: .backwards) { return String(new[range.upperBound...]) }
        }
        return nil
    }
    private func abandonHostComposition() {
        guard !delivery.isWriting, !bufferEnabled, delivery.hasMarkedText else { return }
        delivery.abandonMarkedText(); engine.clear(); snapshot = .init(); chordPreview = ""
        cancelRequest(); surface.retire(); render()
    }
    private func configure(_ button: KeycapButton, _ title: String, action: @escaping () -> Void) {
        button.setTitle(title, for: .normal)
        button.addAction(UIAction { [weak self] _ in self?.surface.feedback.send(.press) }, for: .touchDown)
        button.addAction(UIAction { _ in action() }, for: .touchUpInside)
    }
    private func button(_ title: String, action: @escaping () -> Void) -> KeycapButton {
        let button = KeycapButton(); configure(button, title, action: action); return button
    }
    /// Picking isaac2026 also switches to the orthogonal grid, the only layout it chords on. The layout is
    /// not forced again afterwards: choosing another layout later keeps the scheme and just stops chording.
    private func pick(_ requested: InputScheme) {
        if requested == .chord && officialPlugins?.isEnabled(legacyID: "chord") == true && preferences.ordinaryLayout != .orthogonal {
            preferences.ordinaryLayout = .orthogonal; customLayoutSnapshot = nil
        }
        preferences.select(requested); preferencesStore.save(preferences)
        choose(requested)
    }
    private func choose(_ requested: InputScheme) {
        chordPluginOn = officialPlugins?.isEnabled(legacyID: "chord") == true
        var value = requested
        chordSchemeOn = requested == .chord && chordPluginOn
        if requested == .chord {
            // isaac2026 types through pinyin or Ziranma. With the plugin off it falls back to that scheme.
            value = config.keyboardChord.outputEncoding == .ziranma ? .ziranma : .pinyin
        }
        cancelDeletes()
        symbolPage = false; punctuationOpen = false
        engine.clear(); snapshot = .init(); chordPreview = ""; surface.cancel()
        var selectedImported = false
        importedKeyboardLayouts = nil; importedNineKeyEngine = false
        if let selection = importedSchemeSelection {
            importedKeyboardLayouts = importedSchemeStore.keyboardLayouts(for: selection)
            let wantsNineKey = preferences.ordinaryLayout == .nineKey && customLayoutSnapshot == nil
            let schemaID = (wantsNineKey ? importedKeyboardLayouts?.nineKeySchemaID : importedKeyboardLayouts?.qwertySchemaID) ?? selection.schemaID
            selectedImported = engine.selectImported(selection, store: importedSchemeStore, schemaID: schemaID)
            importedNineKeyEngine = selectedImported && schemaID == importedKeyboardLayouts?.nineKeySchemaID
            if !selectedImported, schemaID != selection.schemaID {
                // A broken/missing optional variant must not replace the
                // user's imported dictionary with a built-in input scheme.
                selectedImported = engine.selectImported(selection, store: importedSchemeStore)
                importedNineKeyEngine = selectedImported && selection.schemaID == importedKeyboardLayouts?.nineKeySchemaID
                status.text = L("此布局无法加载，已保留原导入方案；请在 App 中重新检查方案包。", "This layout could not load. Kept the imported scheme; check its package in the app.")
            }
            if !selectedImported {
                importedSchemeSelection = nil; saveImportedSchemeChoice()
                status.text = L("导入方案无法加载，已恢复原输入方式；可在 App 中检查方案。", "Imported scheme could not load. Restored the previous input mode; check the scheme in the app.")
            }
        }
        scheme = selectedImported ? .pinyin : value
        var chordProfile = config.keyboardChord
        chordProfile.outputEncoding = scheme == .ziranma ? .ziranma : .fullPinyin
        surface.profile = chordProfile; surface.chordMode = usesChordLayout; surface.chordResolves = chordsResolve; surface.numeric = false
        surface.chordLayout = preferences.chordLayout; surface.englishInput = directEnglish
        if !selectedImported && value != .english {
            let schema = usesNineKeyEngine ? "rimes_pinyin9" : value.schemaID
            if !engine.select(schema: schema) { status.text = L("输入引擎不可用，请切换英文或其他键盘", "Engine unavailable. Switch to English or another keyboard.") }
        }
        shiftState = .off; numbers.setTitle("123", for: .normal)
        refreshMoreMenu()
        openWords()
    }
    private func receive(_ state: EngineSnapshot, renderImmediately: Bool = true) {
        snapshot = state
        if !state.preedit.isEmpty && realtime { cancelRequest() }
        if !state.preedit.isEmpty { associations = [] }
        if !state.commit.isEmpty { insert(state.commit); committed(state.commit, composing: !state.preedit.isEmpty) }
        if renderImmediately { render() }
    }
    // MARK: Associations
    /// Learns `previous → text` for consecutive Chinese commits and, once nothing is
    /// left in composition, offers what usually follows `text`.
    private func committed(_ text: String, composing: Bool) {
        guard onscreen, !directEnglish, Associations.isChinese(text) else { breakAssociationChain(); return }
        if let previous = lastCommitted { learnAssociation(previous: previous, next: text) }
        lastCommitted = text
        associations = composing ? [] : Associations.suggestions(after: text, index: associationIndex, history: loadedAssociationHistory())
    }
    private func chooseAssociation(_ index: Int) {
        guard onscreen, associations.indices.contains(index) else { return }
        let word = associations[index]
        insert(word); committed(word, composing: false); render()
    }
    /// Any key other than a candidate hides associations; edits that are not a
    /// continuation (delete, space, return, cursor, field change) also end learning.
    private func breakAssociationChain() { lastCommitted = nil; associations = [] }
    private func loadedAssociationHistory() -> AssociationHistory {
        if !associationHistoryLoaded || associationHistoryRevision != associationStore.resetRevision {
            associationHistory = associationStore.load(); associationHistoryRevision = associationStore.resetRevision
            associationHistoryLoaded = true
            associationHistoryChanges = 0
        }
        return associationHistory
    }
    private func learnAssociation(previous: String, next: String) {
        _ = loadedAssociationHistory()
        associationHistory.record(previous: previous, next: next); associationHistoryChanges += 1
        if associationHistoryChanges >= 10 { saveAssociationHistory() }
    }
    /// Keyboard-private: never in the App Group, never synced, excluded from backup.
    private func saveAssociationHistory() {
        guard associationHistoryLoaded, associationHistoryChanges > 0 else { return }
        do {
            let saved = try associationStore.save(associationHistory, revision: associationHistoryRevision)
            associationHistoryChanges = 0
            if !saved { associationHistoryLoaded = false; breakAssociationChain() }
        } catch { /* Keep unsaved changes for the next normal save. */ }
    }
    private func applyAssociationReset(_ revision: UUID?) {
        do {
            let cleared = try associationStore.applyReset(revision)
            if cleared || (associationHistoryLoaded && associationHistoryRevision != associationStore.resetRevision) {
                associationHistoryLoaded = false; associationHistoryChanges = 0
                _ = loadedAssociationHistory(); breakAssociationChain()
            }
        } catch { status.text = L("联想记录暂时无法清除，下次打开键盘时会重试", "Could not clear learned associations; will retry when the keyboard reopens") }
    }
    private func commitRawInput() {
        guard !engine.rawInput.isEmpty else { return }
        let text = engine.literalInput
        engine.clear(); snapshot = .init(); chordPreview = ""
        if !text.isEmpty { insert(text) }
        render()
    }
    /// Ordinary iOS Shift: one tap capitalises the next letter (filled arrow), a second
    /// tap within the double-tap window — or holding Shift — locks capitals
    /// (caps-lock arrow), and any tap from there returns to lowercase.
    private enum ShiftState { case off, once, locked }
    private var shiftState = ShiftState.off {
        didSet {
            surface.shifted = shiftState != .off; shiftButton.isSelected = shiftState != .off
            let symbol = switch shiftState { case .off: "shift"; case .once: "shift.fill"; case .locked: "capslock.fill" }
            shiftButton.setImage(UIImage(systemName: symbol), for: .normal)
            shiftButton.accessibilityValue = switch shiftState {
                case .off: L("小写", "Lowercase"); case .once: L("下一个字母大写", "Next letter uppercase"); case .locked: L("大写锁定", "Caps Lock") }
        }
    }
    private var lastShiftTap: TimeInterval = 0
    private static let shiftDoubleTapWindow: TimeInterval = 0.35
    private func toggleShift() {
        cancelDeletes(); surface.cancel()
        let now = ProcessInfo.processInfo.systemUptime
        defer { lastShiftTap = now }
        if shiftState == .off { commitRawInput() }
        // Chord Shift keeps literal capitals active until the next tap. Returning
        // after one letter would unexpectedly start resolving chord input again.
        if surface.chordMode && surface.chordResolves {
            shiftState = shiftState == .off ? .locked : .off
            render(); return
        }
        shiftState = switch shiftState {
            case .off: .once
            case .once: now - lastShiftTap < Self.shiftDoubleTapWindow ? .locked : .off
            case .locked: .off
        }
        render()
    }
    @objc private func shiftHeld(_ gesture: UILongPressGestureRecognizer) {
        guard gesture.state == .began else { return }
        lockCapitals()
    }
    private func lockCapitals() {
        guard onscreen else { return }
        cancelDeletes(); surface.cancel()
        if shiftState == .off { commitRawInput() }
        surface.feedback.send(.press)
        shiftState = .locked; render()
    }
    private func toggleLanguage() {
        guard onscreen else { return }
        cancelDeletes(); surface.cancel(); commitRawInput()
        if importedSchemeSelection != nil {
            importedSchemeEnglish.toggle(); saveImportedSchemeChoice()
        } else {
            preferences.toggleLanguage(); preferencesStore.save(preferences)
            if scheme != preferences.scheme { choose(preferences.scheme) }
        }
        shiftState = .off
        surface.englishInput = directEnglish; render()
    }
    private func changeLayout(_ layout: ChordLayout) {
        cancelDeletes(); insertButton.cancelPress(); surface.retire()
        preferences.chordLayout = layout
        preferencesStore.save(preferences)
        surface.chordLayout = layout; render()
    }
    private func toggleScript() {
        guard onscreen else { return }
        surface.cancel(); insertButton.cancelPress()
        preferences.traditional.toggle(); preferencesStore.save(preferences)
        engine.traditional = preferences.traditional
        snapshot = engine.currentSnapshot
        render()
    }
    private func insert(_ text: String, ordinaryEdit: Bool = true) {
        guard onscreen else { return }
        if bufferEnabled {
            if isDefaultBuffer { liveTyping.noteCommit(characterCount: text.count, at: uptime); session.noteCommit(characterCount: text.count, at: uptime, burst: liveTyping) }
            let previousRevision = buffer.sourceRevision
            cancelRequest(); buffer.insert(text)
            sourceChanged(ordinaryEdit: ordinaryEdit && buffer.sourceRevision != previousRevision)
        } else if let target = currentDocument { _ = delivery.insert(text,target:target) }
    }
    private func type(_ text: String, chord: Bool = false) {
        let start = ProcessInfo.processInfo.systemUptime; defer { metrics.processed(since: start) }
        guard onscreen else { return }; status.text = ""
        if text == "1" && usesNineKey { nineKeyOne(); return }
        // Chinese number-page keys already show what they type, so they bypass the engine.
        if surface.numeric && (chineseNumberPages || usesNineKeyEngine) { typeOnNumberPage(text); return }
        if directEnglish || surface.shifted {
            breakAssociationChain(); insert(surface.shifted ? text.uppercased() : text)
            // A one-shot Shift ends after the letter it capitalised.
            if shiftState == .once, text.rangeOfCharacter(from: .letters) != nil { shiftState = .off }
            render(); return
        }
        guard engine.available else { return }
        for scalar in text.unicodeScalars {
            let (state, handled) = engine.handledKey(Int32(scalar.value), generatedSeparator: chord && scalar.value == 39)
            receive(state, renderImmediately: false)
            if importedSchemeSelection != nil && !engine.lastError.isEmpty {
                status.text = L("方案扩展处理失败，可在 App 的“测试候选”中查看原因。", "Scheme extension failed. Check details with Test candidates in the app.")
            }
            if !handled { insert(String(scalar)) }
            // Publish each scalar in order (including chord-generated commits),
            // once its error and fallback state are final.
            render()
        }
    }
    private func typeOnNumberPage(_ text: String) {
        // Opening 123 just for a sentence mark is a one-shot visit; digits and other marks stay.
        let oneShot = numberPageFresh && PunctuationLayout.returnsToLetters(after: text)
        numberPageFresh = false
        breakAssociationChain(); insert(text)
        if oneShot { symbolPage = false; surface.numeric = false }
        render()
    }
    /// A mark from the nine-key strip settles the composition first, like an alternate.
    private func choosePunctuation(_ index: Int) {
        punctuationOpen = false
        guard Self.nineKeySymbols.indices.contains(index), onscreen,
              currentDocument == DocumentIdentity.read(textDocumentProxy) else { render(); return }
        insertAlternate(Self.nineKeySymbols[index])
    }
    /// Nine-key 1: while composing it separates syllables; otherwise its symbols open in the candidate row.
    private func nineKeyOne() {
        guard onscreen else { return }
        if !engine.rawInput.isEmpty {
            if !engine.rawInput.hasSuffix("'") { type("'") }
            return
        }
        punctuationOpen = true; collapseCandidates(); render()
    }
    private func insertAlternate(_ text: String) {
        guard onscreen, currentDocument == DocumentIdentity.read(textDocumentProxy) else { return }
        // Digits here are literal text, never a candidate-selection shortcut.
        settle()
        if !engine.rawInput.isEmpty { commitRawInput() }
        breakAssociationChain(); insert(text); render()
    }
    private func configureExtraSchemes() {
        for extra in extraPanels {
            extra.isHidden = true
            extra.onPress = { [weak self] in self?.surface.feedback.send(.press) }
            extra.onExit = { [weak self] in self?.selectExtra(nil) }
            extra.globe.addTarget(self, action: #selector(handleInputModeList(from:with:)), for: .allTouchEvents)
            // Handwriting's last row is the writing page; its candidates are the newest cell's.
            extra.onPage = { [weak self] row in guard let self else { return }; self.tape.setHead(min(row, self.tape.cells.count - 1)); self.tapeChanged() }
            extra.ribbon.onCycle = { [weak self] delta in
                guard let self, self.tape.cycle(delta) else { return }
                self.surface.feedback.send(.selection, combination: UUID().uuidString); self.tapeChanged()
            }
            // Space and Return send the whole tape; with nothing on it they act as usual.
            extra.onSpace = { [weak self] in guard let self else { return }; self.prepareTapeCommit(); if self.tape.isEmpty { self.space() } else { self.commitTape() } }
            extra.onReturn = { [weak self] in guard let self else { return }; self.prepareTapeCommit(); if self.tape.isEmpty { self.enter() } else { self.commitTape() } }
        }
        voicePanel.onMic = { [weak self] in self?.toggleDictation() }
        // Delete: while listening, drops this utterance; then the cell under the read head; then the field.
        voicePanel.onDelete = { [weak self] in
            guard let self else { return }
            if self.dictation.state != .idle { self.dictation.cancel(); if let group = self.voiceGroup { self.tape.removeGroup(group) }; self.voiceGroup = nil; self.tapeChanged() }
            else if !self.tape.isEmpty { self.tape.removeHead(); self.tapeChanged() }
            else { self.backspace() }
        }
        dictation.onState = { [weak self] state in
            guard let self else { return }
            if state != .idle, let shown = self.voiceError, self.status.text == shown { self.status.text = ""; self.voiceError = nil }
            if state == .idle { self.voicePanel.level = 0 }
            self.metrics.mark("voice.\(state)")
            self.voicePanel.phase = switch state { case .idle: .idle; case .starting: .starting; case .listening: .listening }
        }
        dictation.onWords = { [weak self] words, isFinal in self?.dictated(words, isFinal: isFinal) }
        dictation.onLevel = { [weak self] level in self?.voicePanel.level = level }
        dictation.onError = { [weak self] message in
            guard let self else { return }
            if let group = self.voiceGroup { self.tape.removeGroup(group); self.voiceGroup = nil }
            // Shown in the keyboard's prompt, like other keyboard problems; the panel stays clean.
            self.status.text = message; self.voiceError = message; self.tapeChanged()
        }
        handwritingPanel.onCharacter = { [weak self] ink, size in self?.wroteCharacter(ink, size: size) }
        handwritingPanel.onRewrite = { [weak self] id, ink, size in self?.rewroteCharacter(id, ink: ink, size: size) }

        handwriting.onMeasured = { [weak self] bytes in self?.metrics.mark("handwriting.afterRecognition", footprintBytes: bytes) }
        handwritingPanel.onDelete = { [weak self] in
            guard let self else { return }
            if self.handwritingPanel.undoStroke() { return }
            if !self.tape.isEmpty { self.tape.removeHead(); self.tapeChanged() } else { self.backspace() }
        }
    }
    /// Shows the active extra scheme's panel over the keys, which stay laid out underneath.
    private func applyExtraScheme() {
        let active = activeExtra
        if active != lastMarkedExtra { lastMarkedExtra = active; metrics.mark("scheme.\(active?.rawValue ?? "keys")") }
        voicePanel.isHidden = active != .voice; handwritingPanel.isHidden = active != .handwriting
        for keys in [surface, bottom] as [UIView] { keys.alpha = active == nil ? 1 : 0; keys.isUserInteractionEnabled = active == nil }
        if active != .voice && dictation.state != .idle { dictation.cancel(); voiceGroup = nil }
    }
    /// Leaving a scheme sends what is already recognized on its tape, like settling a composition.
    private func selectExtra(_ extra: ExtraScheme?) {
        settle()
        if extra != selectedExtra { prepareTapeCommit(); if !tape.isEmpty { commitTape(waiting: false) } }
        if extra != .voice { dictation.cancel(); voiceGroup = nil; if let shown = voiceError, status.text == shown { status.text = "" }; voiceError = nil }
        if extra != .handwriting { handwriting.cancel(); handwritingPanel.reset() }
        selectedExtra = extra
        refreshMoreMenu(); applyExtraScheme(); render(); view.setNeedsLayout()
    }
    /// Ink still on the pad and a live utterance belong on the tape before it is sent.
    private func prepareTapeCommit() {
        if activeExtra == .handwriting { handwritingPanel.flush() }
        if dictation.state != .idle { dictation.finish() }
    }
    /// Sends the tape's text. Cells still being recognized are waited for in the background
    /// (`waiting`), so the user never has to; leaving the scheme sends only what is ready.
    private func commitTape(waiting: Bool = true) {
        if waiting && (tape.hasPending || voiceGroup != nil) { tapeCommitRequested = true; render(); return }
        let text = tape.text
        tape.clear(); tapeCommitRequested = false; voiceGroup = nil; handwriting.cancel()
        if !text.isEmpty { breakAssociationChain(); insert(text) }
        render()
    }
    private func tapeChanged() {
        if tapeCommitRequested && !tape.hasPending && voiceGroup == nil { commitTape(); return }
        render()
    }
    private func wroteCharacter(_ ink: [InkTrace], size: CGSize) {
        guard onscreen, activeExtra == .handwriting else { return }
        let cell = TapeCell(pending: true, ink: ink)
        let context = tape.text
        tape.append(cell); tapeChanged()
        recognize(cell.id, ink: ink, size: size, context: context)
    }
    /// An earlier character written over: recognized again in place, with the text before it.
    private func rewroteCharacter(_ id: UUID, ink: [InkTrace], size: CGSize) {
        guard onscreen, activeExtra == .handwriting else { return }
        if ink.isEmpty { tape.fill(id, with: []); tapeChanged(); return }
        tape.reopen(id, ink: ink); tapeChanged()
        recognize(id, ink: ink, size: size, context: tape.text(before: id))
    }
    private func recognize(_ id: UUID, ink: [InkTrace], size: CGSize, context: String) {
        metrics.mark("handwriting.before")
        handwriting.recognize(ink, in: size, preContext: context) { [weak self] results in
            guard let self else { return }
            self.metrics.mark("handwriting.filled")
            self.tape.fill(id, with: results); self.tapeChanged()
        }
    }
    private func toggleDictation() {
        guard dictation.state == .idle else { dictation.finish(); return }
        guard onscreen, activeExtra == .voice else { return }
        if let shown = voiceError, status.text == shown { status.text = "" }; voiceError = nil
        voiceGroup = UUID()
        metrics.mark("voice.beforeAttach")
        dictation.attach(to: view); metrics.mark("voice.webViewAttached"); dictation.start()
    }
    /// Each result replaces the live utterance's words on the tape; the final one freezes them.
    private func dictated(_ words: [KeyboardDictation.Word], isFinal: Bool) {
        guard onscreen, activeExtra == .voice, let group = voiceGroup else { return }
        metrics.mark(isFinal ? "voice.final" : "voice.partial")
        tape.replaceGroup(group, with: words.map { TapeCell(candidates: [$0.text] + $0.alternatives, group: group) })
        if isFinal { voiceGroup = nil }
        tapeChanged()
    }
    private func settle() {
        guard !snapshot.preedit.isEmpty else { return }
        if !snapshot.candidates.isEmpty { receive(engine.candidate(0)) }
        else { receive(engine.process(key: 0xff0d)) }
    }
    private func space() {
        surface.cancel()
        // Imported schemes own their space semantics, including sentence buffers and top-up.
        if importedSchemeSelection != nil && !directEnglish && !surface.shifted { type(" "); return }
        if !snapshot.preedit.isEmpty { settle() } else { breakAssociationChain(); insert(" "); render() }
    }
    private func enter() {
        guard onscreen, currentDocument == DocumentIdentity.read(textDocumentProxy) else { return }
        let action = returnAction
        surface.cancel(); breakAssociationChain()
        switch action {
        case .confirm:
            // Preserve each engine's existing Return semantics. Confirmation and
            // Buffer delivery always require separate taps.
            if usesNineKey && !engine.rawInput.isEmpty { settle() }
            else if importedSchemeSelection != nil && !directEnglish && !engine.rawInput.isEmpty {
                let (state, handled) = engine.handledKey(0xff0d); receive(state)
                if !handled { commitRawInput() }
            } else { commitRawInput(); render() }
        case .insertBuffer:
            _ = deliver(all: false, activelySent: true)
        case .waiting:
            break
        case .host:
            // UIKit interprets Return according to the host field (Send, Search,
            // or an actual newline). It is never appended to an occupied Buffer.
            if let target = currentDocument { _ = delivery.insert("\n", target: target) }
            render()
        }
    }
    private var hostReturnTitle: String? {
        let type = onscreen ? textDocumentProxy.returnKeyType : nil
        return switch type {
        case .send?: L("发送", "Send")
        case .go?, .google?, .yahoo?, .route?: L("前往", "Go")
        case .search?: L("搜索", "Search")
        case .done?: L("完成", "Done")
        case .next?: L("下一项", "Next")
        case .join?: L("加入", "Join")
        case .continue?: L("继续", "Continue")
        case .emergencyCall?: L("紧急", "SOS")
        default: nil
        }
    }
    /// Short name of the active input scheme, shown on the Space bar.
    private var inputModeName: String {
        if directEnglish { return "EN" }
        if let selection = importedSchemeSelection {
            return importedSchemeLibrary.packages.first { $0.id == selection.packageID }?.schemas.first { $0.id == selection.schemaID }?.name ?? selection.schemaID
        }
        switch scheme {
        case .pinyin, .chord: return usesNineKey ? L("九宫格", "9-key") : L("全拼", "Pinyin")
        case .ziranma: return L("自然码", "Ziranma")
        case .wubi86: return L("五笔 86", "Wubi 86")
        case .lingxiWubi: return L("犀术五笔", "XSIME Wubi")
        case .english: return "EN"
        }
    }
    @objc private func returnHeld(_ gesture: UILongPressGestureRecognizer) {
        if gesture.state == .began { sendEverythingFromReturnHold() }
    }
    private func sendEverythingFromReturnHold() {
        guard returnAction == .insertBuffer, onscreen else { return }
        // The one-second hold: everything in the Buffer goes on screen, and the release that follows is not a tap.
        pressedReturn = nil; holdBar.complete()
        deliver(all: true, activelySent: true)
    }
    /// The Buffer sinks away and closes. Used when a hold has just sent everything, and by the two-finger slide down.
    private func closeBufferAnimated() {
        guard bufferEnabled, !buffer.generating else { return }
        UIView.animate(withDuration: 0.2, delay: 0, options: [.curveEaseIn, .allowUserInteraction], animations: {
            self.bufferPanel.alpha = 0; self.bufferPanel.transform = CGAffineTransform(translationX: 0, y: 16)
        }, completion: { _ in
            if self.bufferEnabled, !self.buffer.generating { self.switchBuffer() }
            self.bufferPanel.alpha = 1; self.bufferPanel.transform = .identity
        })
    }
    private func refreshReturnKey() {
        let title: String, hint: String?
        let selected: Bool, enabled: Bool
        switch returnAction {
        case .confirm:
            title = L("确认", "Confirm")
            hint = bufferEnabled ? L("先确认当前组字，再点上屏", "Confirm composition first, then tap Insert") : L("确认当前输入", "Confirm current input")
            selected = false; enabled = true
        case .insertBuffer:
            title = L("上屏", "Insert")
            hint = L("将下一块内容放入输入框", "Insert the next block into the app")
            selected = true; enabled = true
        case .waiting:
            title = buffer.generating ? L("生成中", "Working") : L("上屏", "Insert")
            hint = L("结果就绪后可上屏", "Insert when the result is ready")
            selected = false; enabled = false
        case .host:
            title = hostReturnTitle ?? L("换行", "return")
            hint = L("使用当前输入框的回车操作", "Use the current field's Return action")
            selected = bufferEnabled || hostReturnTitle != nil
            // Like Apple's keyboard: a field that asks for it keeps Return (Search, Go…) disabled while empty.
            // "Empty" is what the document holds, not what these keys typed: dictation and paste count too.
            enabled = !onscreen || Self.hostReturnEnabled(
                enablesAutomatically: textDocumentProxy.enablesReturnKeyAutomatically == true,
                hasText: textDocumentProxy.hasText,
                before: textDocumentProxy.documentContextBeforeInput, after: textDocumentProxy.documentContextAfterInput,
                composing: !snapshot.preedit.isEmpty || (bufferEnabled && !bufferIsEmpty))
        }
        returnKey.setImage(nil, for: .normal); returnKey.setTitle(title, for: .normal)
        returnKey.accessibilityLabel = title; returnKey.accessibilityHint = hint
        returnKey.isSelected = selected; returnKey.isEnabled = enabled
        for extra in extraPanels { extra.returnTitle = tape.isEmpty ? title : L("上屏", "Insert") }
        // A one-second hold on Insert sends everything; on a host's own Return (Send, Search...) it does nothing special.
        returnHold.isEnabled = returnAction == .insertBuffer && enabled
        if returnAction != .insertBuffer { holdBar.cancel() }
        insertButton.isSelected = bufferEnabled && insertButton.isEnabled
    }
    /// Whether the host's own Return may be pressed. A field with `enablesReturnKeyAutomatically`
    /// disables it only while the document is really empty. Some hosts report `hasText` late or
    /// never for text the system wrote (dictation, paste), so any visible context also counts.
    static func hostReturnEnabled(enablesAutomatically: Bool, hasText: Bool, before: String?, after: String?, composing: Bool) -> Bool {
        guard enablesAutomatically else { return true }
        return composing || hasText || !(before ?? "").isEmpty || !(after ?? "").isEmpty
    }
    private func backspace() {
        guard onscreen, currentDocument == DocumentIdentity.read(textDocumentProxy) else { cancelDeletes(); return }
        surface.cancel(); if usesNineKey && !engine.rawInput.isEmpty { replaceNineKeyInput(NineKeyPinyin.backspacing(engine.rawInput)) }
        else if !engine.rawInput.isEmpty { receive(engine.process(key: 0xff08)) }
        // Default shows its blocks, so Delete removes a whole block; plugin input
        // shows none and keeps character deletion.
        else if bufferEnabled && !bufferIsEmpty {
            let previousRevision = buffer.sourceRevision
            cancelRequest(); if isDefaultBuffer { buffer.deleteBlockBackward() } else { buffer.backspace() }
            sourceChanged(ordinaryEdit: buffer.sourceRevision != previousRevision); render()
        }
        else if let target = currentDocument { _ = delivery.deleteBackward(target:target) }
    }
    private func toggleBuffer(keepingPanel: Bool = false) { if !keepingPanel { closeClipboard() }; cancelBufferImport(); pendingPaste = nil; breakAssociationChain(); stopDefaultAutoSend(); autoSuspended = false; autoAwaitingOrdinaryEdit = false; liveTyping.reset(); cancelDeletes(); surface.cancel(); settle(); bufferEnabled.toggle(); if !keepingPanel { panelOpen = false }
        if !bufferEnabled { cancelRequest(); selectedPlugin = nil; refreshPluginMenu() }
        // The Buffer opens with the tool it had when it was last used.
        else if let tool = toolToRestore {
            cancelRequest(); buffer.invalidateResult(); selectedPlugin = tool
            status.text = tool.isAI ? aiReadinessHint() ?? "" : ""
            refreshPluginMenu(); sourceChanged()
        }
        // A panel kept open is still the user's, under the Buffer as it is now.
        if keepingPanel { clipboardPresentation?.plugin = selectedPlugin; clipboardPresentation?.mayResumeAuto = false }
        render()
    }
    private func render() {
        guard !preparingPresentation else { return }
        if let pending = pendingAIConsent, !isCurrentConsent(pending) { dismissAIConsent() }
        syncCustomLayout()
        surface.chineseNumberPages = chineseNumberPages
        if !usesNineKey { punctuationOpen = false }
        var spellings = usesNineKey ? nineKeySpelling.choices(for: engine.rawInput) : []
        if let best = engine.candidateReadings.first?.split(separator: " ").first.map(String.init),
           let index = spellings.firstIndex(of: best) { spellings.remove(at: index); spellings.insert(best, at: 0) }
        spellingStrip.update(spellings)
        // Nine-key spellings show in their own strip above the candidates whenever there is a choice to make.
        spellingStrip.isHidden = !usesNineKey || spellings.isEmpty
        if onscreen {
            if bufferEnabled { delivery.discardMarkedText() }
            else if let target = currentDocument { delivery.updateMarkedText(compositionText, target: target) }
        }
        candidateStrip.showsChineseMarks = false
        candidateStrip.update(punctuationOpen ? Self.nineKeySymbols : showingAssociations ? associations : snapshot.candidates,
                              comments: punctuationOpen || showingAssociations || usesNineKey ? [] : engine.candidateReadings,
                              context: punctuationOpen ? "punctuation" : showingAssociations ? "associations" : "composition:\(snapshot.preedit)")
        if activeExtra != nil {
            // The candidate row shows the cell under the tape's read head.
            let cell = tape.headCell
            candidateStrip.update(cell.map { $0.pending ? [] : $0.candidates } ?? [], context: "tape:\(cell?.id.uuidString ?? "")")
            candidateStrip.setHighlight(cell.map { $0.pending ? nil : $0.choice } ?? nil)
            for extra in extraPanels where !extra.isHidden { extra.sync(tape) }
        }
        renderHandPreview(); renderShortcuts(); refreshLanguageSwap(); refreshKeyboardSkin(); renderBuffer(); resize()
    }
    private func syncCustomLayout() {
        guard !syncingCustomLayout else { return }
        let desired = !usesChordLayout && !usesNineKey && !surface.numeric && !surface.emojiMode ? customLayoutSnapshot : nil
        let standard: StandardKeyboardMode? = usesChordLayout || surface.emojiMode || desired != nil ? nil
            : surface.numeric ? (symbolPage ? .symbols : .numeric) : usesNineKey ? .nineKey : .qwerty
        guard desired != surface.customLayout || standard != surface.standardMode else { return }
        syncingCustomLayout = true
        defer { syncingCustomLayout = false }
        cancelDeletes(); spaceKey.cancelTracking(with: nil)
        NSLayoutConstraint.deactivate(bottomKeyWidths); spaceMinimumWidth?.isActive = false
        if desired != nil || standard != nil {
            spaceKeys.removeArrangedSubview(spaceKey)
            bottom.removeArrangedSubview(spaceKeys); spaceKeys.removeFromSuperview()
            for button in standardFunctions.values {
                bottom.removeArrangedSubview(button); button.removeFromSuperview()
                button.translatesAutoresizingMaskIntoConstraints = true
                surface.addSubview(button)
                (button as? KeycapButton)?.compactCap = false
            }
            if customGlobeSpacer.superview == nil { bottom.addArrangedSubview(customGlobeSpacer) }
            bottomKeyWidths.first?.isActive = true
            surface.customFunctionViews = customFunctions
            surface.customLayout = desired
            surface.standardFunctionViews = standardFunctions
            surface.standardMode = standard
        } else {
            surface.customLayout = nil; surface.customFunctionViews = [:]; surface.standardMode = nil; surface.standardFunctionViews = [:]
            bottom.removeArrangedSubview(customGlobeSpacer); customGlobeSpacer.removeFromSuperview()
            for button in standardFunctions.values { button.removeFromSuperview(); button.isHidden = false }
            spaceKeys.insertArrangedSubview(spaceKey, at: 0)
            for button in [numbers, shiftButton, spaceKeys, deleteButton, bottomLanguage, returnKey] {
                button.translatesAutoresizingMaskIntoConstraints = false
                bottom.addArrangedSubview(button)
            }
            NSLayoutConstraint.activate(bottomKeyWidths); spaceMinimumWidth?.isActive = true
        }
        surface.setNeedsLayout()
    }
    private func selectNineKeySpelling(_ spelling: String) {
        guard usesNineKey, let raw = nineKeySpelling.selecting(spelling, in: engine.rawInput) else { return }
        replaceNineKeyInput(raw)
    }
    private func replaceNineKeyInput(_ raw: String) {
        engine.clear(); snapshot = .init()
        for scalar in raw.unicodeScalars { snapshot = engine.handledKey(Int32(scalar.value)).0 }
        render()
    }
    private func selectKeyboardTheme(_ theme: StatusSkin) {
        preferences.statusSkin = theme.canonical.rawValue
        preferences.keyboardSkin = theme.keyboardStyle
        preferences.keyboardThemeMigrationVersion = 1
        persistKeyboardTheme()
        preferencesStore.save(preferences)
        render()
    }
    private func persistKeyboardTheme() {
        #if KEYBOARD_LAYOUT_TESTS
        if developmentPreferencesAreIsolated { return }
        #endif
        // Without shared-container writes, the extension still keeps its local choice.
        if let saved = try? KeyboardThemeStore().save(preferences.resolvedTheme) {
            preferences.appliedKeyboardThemeRevision = saved.revision
        }
    }
    private func refreshKeyboardSkin() {
        let theme = preferences.resolvedTheme, skin = theme.keyboardStyle
        let legacy = preferences.keyStyle.drawsLegacy && skin == .system
        let appearance = SkinState(theme: theme, chord: usesChordLayout, nineKey: usesNineKey, legacy: legacy)
        if skinState != appearance {
            skinState = appearance
            surface.legacyKeys = legacy
            surface.theme = theme
            // The legacy keyboard sits on an opaque container; the flat one on the host's translucent glass.
            view.backgroundColor = legacy ? theme.palette.background : .clear; view.tintColor = theme.palette.accent
            gapPlaceholder.backgroundColor = .clear; gapPlaceholder.ink = theme.palette.ink
            panel.backgroundColor = theme.palette.background; panel.selectedInk = theme.palette.accentInk; bufferRibbon.selectedInk = theme.palette.accentInk
            handPreview.theme = theme
            punctuationList.theme = theme; punctuationList.legacyKey = legacy
            for (action, view) in standardFunctions {
                guard let button = view as? KeycapButton else { continue }
                // Nine-key and QWERTY share one function-key style.
                button.legacyKey = legacy; button.theme = theme; button.functionalCap = action != .space
                button.accentCap = action == .enter
                // Sizes measured against Apple's keyboard (iOS 26.5, 3x): its labels are smaller than 18 pt.
                let nativeSize: CGFloat = switch action {
                case .numbers: 15
                case .symbols: usesNineKey ? 16 : 13
                case .reset, .language where usesNineKey: 16
                case .enter, .space: 16
                default: 18
                }
                button.titleLabel?.font = .systemFont(ofSize: !usesChordLayout && (action == .language || skin == .system) ? nativeSize : 14, weight: !usesChordLayout && skin == .system ? .regular : .medium)
                button.setPreferredSymbolConfiguration(.init(pointSize: !usesChordLayout && skin == .system ? 21 : 17, weight: .medium), forImageIn: .normal)
                button.titleHorizontalInset = 2
                // Orthogonal keys keep one label size; the others may shrink a long label. "123" is one beside
                // the Buffer's column of tools, where its key is narrower than its label.
                button.titleLabel?.adjustsFontSizeToFitWidth = !usesChordLayout && (action == .enter || action == .numbers)
                button.titleLabel?.minimumScaleFactor = 0.7
            }
            for button in [backButton, toolButton, insertButton, sendButton, stopButton, runButton, globe, chordDelete] { button.legacyKey = legacy; button.theme = theme }
            for extra in extraPanels { extra.legacyKey = legacy; extra.theme = theme }
            toolButton.accentCap = true; insertButton.accentCap = true; sendButton.accentCap = true
            entries.theme = theme; entries.legacyKey = legacy
            candidateStrip.expandCap.theme = theme; candidateStrip.expandCap.legacyKey = legacy
        }
        symbolsKey.setTitle(surface.numeric ? (symbolPage ? "123" : "#+=") : "符号", for: .normal)
        numbers.setTitle(surface.numeric ? (usesNineKeyEngine && !directEnglish ? "拼音" : "ABC") : "123", for: .normal)
        // The Space bar carries no word; it shows the input mode in grey at its lower right.
        // Nine-key Space follows the reference: a microphone glyph and a superscript 0.
        spaceKey.setImage(usesNineKey && surface.usesStandardLayout ? UIImage(systemName: "mic") : nil, for: .normal); spaceKey.setTitle(nil, for: .normal)
        spaceKey.accessibilityLabel = L("空格", "Space")
        spaceKey.cornerHint = usesNineKey && surface.usesStandardLayout ? "0" : ""
        spaceKey.modeLabel = usesNineKey && surface.usesStandardLayout ? "" : inputModeName
    }
    private func renderHandPreview() {
        let preview = surface.handPreview
        handPreview.update(preview)
        handPreview.isHidden = preview == nil; candidateStrip.isHidden = preview != nil
    }
    /// An empty candidate row shows the four entries.
    private func renderShortcuts() {
        let tapeChoosing = activeExtra != nil && !(tape.headCell?.candidates.isEmpty ?? true)
        let empty = snapshot.preedit.isEmpty && snapshot.candidates.isEmpty && !showingAssociations && !punctuationOpen && !surface.isChordActive && handPreview.isHidden && !tapeChoosing
        let choosing = handPreview.isHidden && !showingAssociations && (!snapshot.preedit.isEmpty || !snapshot.candidates.isEmpty || tapeChoosing)
        // Typing candidates get the whole row, with or without the candidate matrix. Anything else that
        // fills it (associations, the nine-key symbols) leaves the left corner to the key that brings
        // the entries back.
        let showsEntries = empty, showsBack = !choosing && !showsEntries && handPreview.isHidden
        if entries.isHidden == showsEntries { entries.isHidden = !showsEntries }
        if backButton.isHidden == showsBack { backButton.isHidden = !showsBack }
        candidateStrip.controlInsets = showsBack ? .init(top: 0, left: topUnit + Self.topGap, bottom: 0, right: 0) : .zero
        entries.selected = selectedEntry; entries.bufferOn = bufferEnabled; entries.unread = devices.unread
        entries.tool = bufferEnabled ? selectedPlugin.map { .init(symbol: $0.symbol, title: $0.title) } : nil
        bufferRibbon.show(bufferTools, selected: selectedPlugin?.rawValue ?? Self.plainToolID,
                          settings: RibbonItem(id: "settings", title: L("\(selectedPlugin?.title ?? KeyboardEntry.buffer.title) 设置", "\(selectedPlugin?.title ?? KeyboardEntry.buffer.title) settings"), symbol: "gearshape"))
        toolButton.isSelected = selectedPlugin != nil
        bufferRibbon.setEnabled { [weak self] id in id == Self.plainToolID || id == Self.collapseID || self?.enabledShortcutPlugins.contains { $0.rawValue == id } == true }
    }
    // MARK: Entries
    private func chooseEntry(_ entry: KeyboardEntry) {
        guard onscreen else { return }
        let current = selectedEntry
        surface.cancel(); settle(); collapseCandidates()
        switch entry {
        case .buffer:
            // The switch turns the Buffer's lines on or off, and leaves what is below as it is.
            switchBuffer()
        case .keyboard:
            // From 胶囊 or 信箱 it is the keys again. Already on the keys, it opens their settings, and puts
            // them (or the Buffer's) away again.
            if current != .keyboard || panelOpen { closePanel() } else { openKeyboardSettings() }
        case .capsule, .mailbox:
            if current == entry { closePanel(); return }
            mailboxPage = .inbox
            if panelOpen && clipboardPresentation == nil { closePanel() }
            entry == .mailbox ? openInbox() : openClipboard()
        }
    }
    private func holdEntry(_ entry: KeyboardEntry) {
        guard onscreen else { return }
        surface.feedback.send(.press)
        if entry == .keyboard { openKeyboardSettings() } else if entry == .buffer { openSettings(for: selectedPlugin) }
    }
    /// The Buffer's switch, the two-finger slide and the custom Buffer key. 胶囊, 信箱 and the keyboard
    /// settings stay open over the keys; the Buffer's own settings go with it.
    private func switchBuffer() {
        guard onscreen else { return }
        if bufferEnabled, buffer.generating { status.text = L("正在生成，缓冲区暂不关闭", "Still working; the Buffer stays open"); view.setNeedsLayout(); return }
        guard panelOpen, clipboardPresentation != nil || keyboardSettingsOpen else { toggleBuffer(); return }
        toggleBuffer(keepingPanel: true)
        // Nothing in the Buffer goes into the app by itself while the user is in a list.
        if clipboardPresentation != nil { stopDefaultAutoSend(); autoSuspended = true }
    }
    /// What the Buffer's column shows: the plain Buffer, the quick entrance in the user's order, and the
    /// tool in use when it is not on that list (every plugin is in the settings behind the gear).
    private var bufferTools: [RibbonItem] {
        var tools = KeyboardPlugin.entrance(in: config.assistantLibrary)
        if let selectedPlugin, !tools.contains(selectedPlugin) { tools.append(selectedPlugin) }
        return [RibbonItem(id: Self.collapseID, title: L("收起工具栏", "Hide the tools"), symbol: "chevron.left"),
                RibbonItem(id: Self.plainToolID, title: KeyboardEntry.buffer.title, symbol: KeyboardEntry.buffer.symbol)]
            + tools.map { RibbonItem(id: $0.rawValue, title: $0.title, symbol: $0.symbol) }
    }
    private func tool(_ id: String) -> KeyboardPlugin? { id == Self.plainToolID ? nil : allPlugins.first { $0.rawValue == id } }
    /// Opens the column of tools or puts it away. Only its two keys call this, on a finger lifting from
    /// them: the keys change width here, and must never do that under a finger that is typing.
    private func setToolsExpanded(_ expanded: Bool) {
        guard onscreen, bufferEnabled else { return }
        surface.cancel(); settle(); cancelDeletes(); insertButton.cancelPress(); collapseCandidates()
        // The key is on the one-line Buffer under a panel too: the column shows once the panel is away.
        if panelOpen { closePanel() }
        guard expanded != toolsExpanded else { return }
        toolsExpanded = expanded
        #if KEYBOARD_LAYOUT_TESTS
        if !developmentPreferencesAreIsolated { UserDefaults.standard.set(expanded, forKey: "buffer.toolsExpanded") }
        #else
        UserDefaults.standard.set(expanded, forKey: "buffer.toolsExpanded")
        #endif
        render()
        UIAccessibility.post(notification: .layoutChanged, argument: expanded ? bufferRibbon.buttons.first { $0.isSelected } : toolButton)
    }
    @objc private func toolHeld(_ recognizer: UILongPressGestureRecognizer) {
        guard recognizer.state == .began else { return }
        surface.feedback.send(.press); openSettings(for: selectedPlugin)
    }
    /// A tool from the Buffer's column.
    private func pickTool(_ plugin: KeyboardPlugin?) {
        guard onscreen, bufferEnabled else { return }
        surface.cancel(); settle(); breakAssociationChain(); collapseCandidates()
        if plugin != selectedPlugin { selectPlugin(plugin) }
        render()
    }
    /// The left corner key: the row goes back to the entries.
    private func backToEntries() {
        if punctuationOpen { punctuationOpen = false } else { breakAssociationChain() }
        collapseCandidates(); render()
    }
    private func rememberTool(_ plugin: KeyboardPlugin?) {
        lastTool = plugin?.rawValue
        #if KEYBOARD_LAYOUT_TESTS
        if developmentPreferencesAreIsolated { return }
        #endif
        UserDefaults.standard.set(lastTool, forKey: "buffer.lastTool")
    }
    /// The remembered tool, if it can still be opened.
    private var toolToRestore: KeyboardPlugin? {
        guard let lastTool, let plugin = allPlugins.first(where: { $0.rawValue == lastTool }),
              pluginAuthorization(plugin.gateID) != nil else { return nil }
        return plugin
    }
    private func renderBuffer() {
        bufferPanel.isHidden = !bufferEnabled
        // Editing a note ends with its text: what is typed afterwards is not that note.
        if editingNote != nil, !bufferEnabled || buffer.source.isEmpty { editingNote = nil }
        if bufferRibbon.isHidden == showsBufferRibbon { bufferRibbon.isHidden = !showsBufferRibbon }
        statusLight.isHidden = !bufferEnabled || !onscreen || compactBuffer
        defer { refreshMoreMenu(); refreshDefaultBuffer(); renderPanel(); refreshReturnKey() }
        guard bufferEnabled else {
            hostSnapshot = nil; captureTimer?.invalidate(); captureTimer = nil
            // Hidden text must be cleared, but ordinary keystrokes must not build
            // attributed Buffer composition or run its text layout and pet updates.
            if !source.text.isEmpty { source.text = ""; source.setBlocks([], active: nil) }
            if !result.text.isEmpty { result.text = ""; result.setBlocks([], active: nil) }
            source.caretLocation = nil
            result.waiting = false
            insertButton.isEnabled = false; insertButton.cancelPress(); refreshPlane()
            refreshBufferImports()
            return
        }
        if hostSnapshot == nil, captureTimer == nil, onscreen, !delivery.isWriting,
                ProcessInfo.processInfo.systemUptime - delivery.lastWriteTime >= 0.6 { snapshotHost() }
        // Default shows its delivery blocks in the input line (caret block outlined);
        // plugins send their result, so their output line shows those blocks instead.
        let display = BufferComposition(source: buffer.source, cursor: buffer.cursor, preedit: compositionText,
                                        font: .systemFont(ofSize: view.bounds.width > 600 ? 14 : 15),
                                        blocks: isDefaultBuffer ? buffer.blocks : nil, accent: preferences.resolvedTheme.palette.accentText)
        source.setBlocks(display.blockRanges, active: display.activeBlock)
        source.attributedText = display.text; source.caretLocation = display.caretRange.location
        source.scrollRangeToVisible(display.caretRange)
        // Every Buffer mode uses the same two lines: a display-only output line
        // above an input line. Default shows its live typing stats as output.
        // Blocks still deliver their line breaks; the one-line display drops the trailing ones
        // so each poem line reads as its own block, side by side.
        // Thinking arrives tagged; it streams dimmed with no label, then gives way to the answer.
        let thinking = buffer.generating && buffer.preview.hasPrefix(ThinkingText.marker)
        let incoming = (thinking ? String(buffer.preview.dropFirst()) : buffer.preview).split(whereSeparator: \.isNewline).joined(separator: " ")
        if thinking != result.thinking {
            result.thinking = thinking
            // The answer never waits for the thinking: drop the caption and start the answer at once.
            if !thinking { caption.stop(); if buffer.generating { reveal.clear(); reveal.start() } }
        }
        // Still streaming, or the reveal has not yet caught up with what arrived.
        let streaming = !isDefaultBuffer && (buffer.generating || reveal.isActive || (revealGeneration != nil && reveal.isBehind(incoming)))
        let outputBlocks = (isDefaultBuffer || streaming ? [] : (needsPluginResult ? buffer.pluginPending : buffer.pending))
            .map { block in var shown = block; while shown.last?.isNewline == true { shown.removeLast() }; return shown }
        result.setBlocks(BufferBlockStyle.ranges(of: outputBlocks), active: outputBlocks.isEmpty ? nil : 0)
        if streaming {
            // No "working…" words: the status light shows waiting and thinking. The answer is fed
            // through our own buffer and revealed at an even pace (see `StreamReveal`).
            if buffer.generating, buffer.generation != revealGeneration {
                revealGeneration = buffer.generation; reveal.start(); reveal.readable = !realtime
                // AI answers start from an empty line; live translation keeps what still matches.
                if !realtime { reveal.clear() }
            }
            if thinking { reveal.stop(); caption.update(incoming) }
            else if !incoming.isEmpty || !buffer.generating { reveal.feed(incoming, finished: !buffer.generating) }
            // Nothing readable yet (no answer, no thinking sentence): pulsing dots, no words.
            // A translation that is being redone keeps showing the previous one, only dimmed, until the new text
            // starts to arrive: no dots over it and no blanking.
            let keepsPrevious = realtime && buffer.generating && incoming.isEmpty && !result.text.isEmpty
            result.waiting = buffer.generating && !keepsPrevious && (incoming.isEmpty || (thinking && caption.current.isEmpty))
            result.alpha = keepsPrevious ? 0.55 : 1
        } else {
            result.waiting = false; result.alpha = 1
            let text = isDefaultBuffer ? "" : outputBlocks.joined()
            if result.text != text {
                let arriving = revealGeneration != nil
                result.text = text
                // A finished stream glides back to its first block, the one Send inserts,
                // unless the reader has taken over the line.
                if arriving { revealGeneration = nil; if reveal.following { result.setContentOffset(.zero, animated: false) } } else { result.scrollToStart() }
            }
        }
        // For as long as an AI's words, its thinking included, are on the line or on their way to it.
        let written = selectedPlugin?.isAI == true && (buffer.generating || !buffer.pluginPending.isEmpty)
        aiMark.isHidden = !written
        result.trailingAccessoryWidth = written ? aiMark.reservedWidth : 0
        // The tool key goes with the keys: not on the one line the Buffer keeps under 胶囊, 信箱 or the keyboard settings.
        let hidesTool = !bufferEnabled || toolsExpanded || compactBuffer
        if toolButton.isHidden != hidesTool { toolButton.isHidden = hidesTool }
        insertionSlot.isHidden = !bufferEnabled
        statusLight.skin = preferences.resolvedTheme
        statusLight.set(outputState)
        runButton.isHidden = !bufferEnabled || selectedPlugin?.isAI != true
        runButton.isEnabled = !buffer.generating && !buffer.source.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
        stopButton.isHidden = !buffer.generating
        source.placeholder = selectedPlugin?.placeholder ?? ""
        refreshBufferImports()
        let hasOutput = needsPluginResult ? !buffer.pluginPending.isEmpty : !buffer.pending.isEmpty
        insertButton.isEnabled = hasOutput && !buffer.generating && !hasComposition
        if let pressedInsertion, pressedInsertion != insertionContext { insertButton.cancelPress() }
        refreshPlane()
    }
    /// Which of its two jobs the plane key has, and whether it can do it now. Both take the same text.
    private func refreshPlane() {
        guard case .ready(let computers) = computerSending else {
            insertButton.isHidden = buffer.generating; sendButton.isHidden = true; sendButton.isEnabled = false; return
        }
        insertButton.isHidden = true; sendButton.isHidden = buffer.generating
        sendButton.isEnabled = sentMark != nil || (bufferEnabled && insertButton.isEnabled && !computers.isEmpty && !devices.isSending)
        sendButton.isSelected = sendButton.isEnabled
        let targets = SendTargets(computers: computers, direct: computers.count == 1 ? computers[0] : computers.first { $0.id == devices.lastComputer })
        guard targets != sendTargets else { return }
        sendTargets = targets
        sendButton.accessibilityLabel = targets.direct.map { L("发送到“\($0.name)”", "Send to “\($0.name)”") } ?? L("发送到电脑", "Send to computer")
        // Several, and none of them used yet: the first tap asks which.
        sendButton.showsMenuAsPrimaryAction = targets.direct == nil && !computers.isEmpty
        sendButton.menu = computers.isEmpty ? nil : UIMenu(title: L("发送到", "Send to"), children: computers.map { computer in
            UIAction(title: computer.name, image: UIImage(systemName: DevicePlatform.macos.symbol), state: computer == targets.direct ? .on : .off) { [weak self] _ in self?.sendToComputer(computer) }
        })
    }
    /// A tick on the plane key itself: words would cover the keys while the next sentence is being typed.
    private func showSent(_ message: String) {
        sentMark?.cancel()
        let done = DispatchWorkItem { [weak self] in
            guard let self else { return }
            self.sentMark = nil; self.sendButton.setImage(UIImage(systemName: "paperplane"), for: .normal); self.refreshPlane()
        }
        sentMark = done
        sendButton.setImage(UIImage(systemName: "checkmark"), for: .normal)
        UIAccessibility.post(notification: .announcement, argument: message)
        DispatchQueue.main.asyncAfter(deadline: .now() + 1.2, execute: done)
    }
    /// Only the auxiliaries change height. The typing block stays at a fixed offset
    /// from the system's bottom edge, including while a chord is being held.
    private func layoutRows(width: CGFloat) -> [(UIView, CGFloat)] {
        let landscape = width > 600
        bottom.spacing = compactTypingKeys ? 2 : 4
        spaceKeys.spacing = bottom.spacing
        for case let button as KeycapButton in bottom.arrangedSubviews + [spaceKey] where button.compactCap != compactTypingKeys {
            button.compactCap = compactTypingKeys
        }
        // Orthogonal layout: fixed key widths, 1U being a column of the grid above. 123 and Return are 1.5U,
        // Shift and the language key 1U, and Space takes the rest; no width follows a label.
        // Beside the Buffer's column the keys have what is left of the width, and every row scales to it.
        let keysWidth = max(1, width - 10 - keysInset(width: width)), rowWidth = keysWidth
        if compactTypingKeys {
            let unit = rowWidth / 10
            // Same order as the constraints: globe, 123, Shift, Delete (hidden here), language, Return.
            for (constraint, factor) in zip(bottomKeyWidths, [1, 1.5, 1, 1, 1, 1.5] as [CGFloat]) { constraint.constant = factor * unit - rowWidth / 7.5 }
        } else {
            for constraint in bottomKeyWidths { constraint.constant = -5 * bottom.spacing / 7.5 }
        }
        if expanded && !preferences.candidateMatrix { expanded = false }
        candidateStrip.allowsExpansion = preferences.candidateMatrix
        candidateStrip.expanded = expanded; candidateStrip.landscape = landscape
        // The height must not depend on presentation state: `onscreen` only turns
        // true in viewWillAppear, after the first height was already requested.
        globe.isHidden = !onscreen || !needsInputModeSwitchKey
        for extra in extraPanels { extra.showsGlobe = !globe.isHidden }
        bottom.isHidden = surface.usesManagedLayout && !needsInputModeSwitchKey
        let unit: CGFloat = landscape ? 28 : 30, bufferHeight = 2 * unit + Self.topGap
        let customHeight = surface.usesCustomLayout ? surface.customLayout.map { CGFloat($0.geometry(width: Double(keysWidth), landscape: landscape).height) } : nil
        let standardHeight = surface.usesStandardLayout ? StandardKeyboardGeometry.height(landscape: landscape, percent: landscape ? preferences.landscapeHeight : preferences.portraitHeight) : nil
        // Handwriting needs room to write: its pad over the keys is taller than the keys themselves.
        let writingRoom: CGFloat = activeExtra == .handwriting ? (landscape ? 30 : 110) : 0
        return [(bufferPanel, bufferHeight),
                (candidatePanel, max(unit, candidateStrip.fittingHeight(width: max(0, width - 10)))),
                (spellingStrip, 34),
                (surface, writingRoom + (customHeight ?? standardHeight ?? KeyboardGeometry.height(layout: surface.chordLayout, chord: surface.chordMode, numeric: surface.numeric, emoji: surface.emojiMode, landscape: landscape, width: keysWidth, profile: surface.profile))), (bottom, landscape ? 34 : 40)].filter { !$0.0.isHidden }
    }
    /// Everything `viewDidLayoutSubviews` places views from. A keystroke that changes none
    /// of it (most of them) needs no pass over the whole keyboard; see #184.
    private struct LayoutState: Equatable {
        var rows: [String]
        var width: CGFloat
        var status: String?
        var buffer: Bool
        var tools: Bool
        var defaultBuffer: Bool
        var run: Bool
        var extra: ExtraScheme?
        var panel: Bool
        var compact: Bool
        var skin: SkinState?
        /// The candidate row's corner keys are fitted to the container when words appear or go.
        var candidates: Bool
    }
    private var laidOutState: LayoutState?
    /// The Buffer's column of tools shows beside the keys, so not while a panel covers them.
    private var showsBufferRibbon: Bool { bufferEnabled && toolsExpanded && !panelOpen }
    /// 44 pt, like a panel's column; 40 pt on the narrower phones, where the keys need it more. The keys
    /// keep their place under a panel: their height can follow their width, and the keyboard must not
    /// change height because a panel opened.
    private func bufferRibbonWidth(width: CGFloat) -> CGFloat { bufferEnabled && toolsExpanded ? (width <= 375 ? 40 : PanelRibbon.width) : 0 }
    /// What the column takes from the keys: its width less the rows' own 5 pt margin, which it stands in.
    private func keysInset(width: CGFloat) -> CGFloat { max(0, bufferRibbonWidth(width: width) - 5) }
    /// 胶囊, 信箱 and the keyboard settings need the room more than the Buffer needs its second line:
    /// while one of them is open the Buffer is its input line alone. Its own settings leave it whole,
    /// because what they change shows in that line.
    private var compactBuffer: Bool { bufferEnabled && panelOpen && (clipboardPresentation != nil || keyboardSettingsOpen) }
    private func layoutState(rows: [(UIView, CGFloat)]) -> LayoutState {
        LayoutState(rows: rows.map { "\(ObjectIdentifier($0.0).hashValue):\($0.1)" }, width: view.bounds.width,
                    status: status.text, buffer: bufferEnabled, tools: toolsExpanded, defaultBuffer: isDefaultBuffer, run: runButton.isHidden,
                    extra: activeExtra, panel: panelOpen, compact: compactBuffer, skin: skinState, candidates: candidateStrip.count > 0)
    }
    private func resize() {
        updateHeight()
        let changed = layoutState(rows: layoutRows(width: view.bounds.width)) != laidOutState
        if changed { view.setNeedsLayout() }
        #if DEBUG
        if !changed { developmentSkippedLayouts += 1 }
        #endif
    }
    #if DEBUG
    private(set) var developmentSkippedLayouts = 0
    #endif
    private func contentHeight(width: CGFloat) -> CGFloat {
        let rows = layoutRows(width: width)
        return rows.reduce(CGFloat(10)) { $0 + $1.1 } + CGFloat(max(0, rows.count - 1)) * 4 - (compactTypingKeys ? 3 : 0)
    }
    private func updateHeight() {
        guard height != nil else { return }
        // Keep UIKit's original input view: replacing it loses the remote host
        // resize behavior. Compute content height even before bounds are assigned.
        let candidates: [(String, CGFloat)] = [("view", view.bounds.width), ("container", view.superview?.bounds.width ?? 0),
                     ("screen", view.window?.windowScene?.screen.bounds.width ?? UIScreen.main.bounds.width)]
        let measured = candidates.first { $0.1.isFinite && $0.1 > 0 } ?? ("default", 320)
        heightWidthSource = measured.0
        let width = measured.1
        let desired = contentHeight(width: width) + heightNudge
        if height.constant != desired {
            height.constant = desired
            view.invalidateIntrinsicContentSize()
        }
        let size = CGSize(width: width, height: desired)
        if preferredContentSize != size { preferredContentSize = size }
    }
    override func updateViewConstraints() {
        updateHeight()
        super.updateViewConstraints()
    }
    override func viewWillLayoutSubviews() {
        super.viewWillLayoutSubviews()
        // Only the width follows the host; inheriting its provisional height
        // recreates the blank area. The host resizes its container a few frames
        // after each requested height (and passes through a taller provisional
        // one on a cold start), so the content stays on the container's bottom
        // edge: the keys hold their screen position while the container catches
        // up, instead of jumping from its top edge or being cropped below it.
        if let parent = view.superview {
            if hostEdges.first?.secondItem as? UIView !== parent {
                NSLayoutConstraint.deactivate(hostEdges)
                let gapTop = gapPlaceholder.topAnchor.constraint(equalTo: parent.topAnchor)
                hostEdges = [view.widthAnchor.constraint(equalTo: parent.widthAnchor),
                             view.leadingAnchor.constraint(equalTo: parent.leadingAnchor),
                             view.bottomAnchor.constraint(equalTo: parent.bottomAnchor), gapTop]
                // Below required: these must never contend with the content height.
                for edge in hostEdges { edge.priority = .defaultHigh }
                // Below the bottom edge: when the container is shorter than the
                // content the keys keep the bottom edge and the placeholder collapses.
                gapTop.priority = UILayoutPriority(500)
            }
            NSLayoutConstraint.activate(hostEdges)
        } else {
            NSLayoutConstraint.deactivate(hostEdges); hostEdges = []
        }
        // Resolve the current width before UIKit lays out the input view, including
        // first attachment, rotation and presentations that only change the height.
        updateHeight()
    }
    #if KEYBOARD_LAYOUT_TESTS
    /// Passes over the whole keyboard. A layout that asks for itself again never stops counting.
    private(set) var developmentLayoutPasses = 0
    #endif
    override func viewDidLayoutSubviews() {
        super.viewDidLayoutSubviews()
        #if KEYBOARD_LAYOUT_TESTS
        developmentLayoutPasses += 1
        #endif
        let rows = layoutRows(width: view.bounds.width)
        // Apple's standard keys end about 2 pt lower than a flat 5 pt inset puts ours (3x measurements).
        var y = view.bounds.height - (surface.usesStandardLayout ? 3 : 5)
        // Measured from Apple's portrait keyboard: keys sit 6.5 pt from each side.
        let scale = max(1, traitCollection.displayScale)
        let keyMargin: CGFloat = view.bounds.width > 600 ? 5 : (6.5 * scale).rounded(.up) / scale
        // The rows keep their heights, so the keyboard keeps its own: with the Buffer on one line, the rows
        // between it and the keys move up by the line it gave up, and the panel takes that room.
        // Each view gets its frame once in a pass. A frame set and then corrected is two changes of size,
        // and each asks for another pass: in a host that never ends, and the system ends the keyboard.
        let compact = compactBuffer, lift = compact ? topUnit + Self.topGap : 0
        let ribbonWidth = bufferRibbonWidth(width: view.bounds.width), inset = keysInset(width: view.bounds.width)
        for (item, rowHeight) in rows.reversed() {
            let margin = item === surface ? keyMargin : 5
            // The key rows start right of the Buffer's column; the rows above them keep the full width.
            let left = item === surface || item === bottom ? inset : 0
            y -= rowHeight
            var frame = CGRect(x: margin + left, y: y, width: max(0, view.bounds.width - 2 * margin - left), height: rowHeight)
            if compact {
                if item === bufferPanel { frame.size.height = topUnit }
                else if item !== surface && item !== bottom { frame.origin.y -= lift }
            }
            item.frame = frame
            y -= item === bottom && compactTypingKeys ? 1 : 4
        }
        let keys = bottom.isHidden ? surface.frame : surface.frame.union(bottom.frame)
        bufferRibbon.frame = CGRect(x: 0, y: keys.minY, width: ribbonWidth, height: keys.height)
        // The prompt floats over the middle of the keys; it owns no row.
        let promptWidth = view.bounds.width - 40
        let promptSize = status.sizeThatFits(CGSize(width: promptWidth, height: .greatestFiniteMagnitude))
        let width = min(promptSize.width, promptWidth)
        status.frame = CGRect(x: (view.bounds.width - width) / 2, y: surface.frame.midY - promptSize.height / 2, width: width, height: promptSize.height)
        let landscape = view.bounds.width > 600
        if bufferEnabled {
            // One unit for every top row and both side columns: [key] [line] [key].
            let unit = topUnit, side = unit + Self.topGap, width = bufferPanel.bounds.width
            let topLine = CGRect(x: side, y: 0, width: max(0, width - 2 * side), height: unit)
            typingStats.fontSize = landscape ? 11 : 12
            // The upper line has the status light on its left and Send on its right. The lower line runs
            // the whole width, less the tool key while the column of tools is put away, and Run for an AI plugin.
            statusLight.frame = CGRect(x: 0, y: 0, width: unit, height: unit)
            insertionSlot.frame = CGRect(x: width - unit, y: 0, width: unit, height: unit)
            // With 胶囊, 信箱 or the keyboard settings over the keys the Buffer is one line: [input] [Run] [Send].
            toolButton.frame = CGRect(x: 0, y: side, width: unit, height: unit)
            let toolWidth: CGFloat = toolsExpanded || compact ? 0 : side
            runButton.frame = compact ? CGRect(x: width - unit - side, y: 0, width: unit, height: unit) : CGRect(x: width - unit, y: side, width: unit, height: unit)
            let runWidth: CGFloat = runButton.isHidden ? 0 : side
            let bottomLine = CGRect(x: toolWidth, y: side, width: max(0, width - toolWidth - runWidth), height: unit)
            // Default sends what you type, so the input line sits beside Send and the typing
            // readout drops below it. Plugins send their output, which stays on top.
            result.isHidden = compact
            if compact { source.frame = CGRect(x: toolWidth, y: 0, width: max(0, width - toolWidth - side - runWidth), height: unit) }
            else if isDefaultBuffer { source.frame = topLine; result.frame = bottomLine } else { result.frame = topLine; source.frame = bottomLine }
            typingStats.frame = CGRect(x: 8, y: 0, width: max(0, result.bounds.width - 16), height: unit)
            aiMark.frame = compact ? .zero : CGRect(x: result.frame.maxX - aiMark.reservedWidth, y: result.frame.minY, width: aiMark.reservedWidth, height: unit)
            // The hold line lives on the input box alone, clipped to its rounded corners.
            holdBar.frame = source.frame; holdBar.layer.cornerRadius = source.layer.cornerRadius
            holdBar.tintColor = preferences.resolvedTheme.palette.accent; bufferPanel.bringSubviewToFront(holdBar)
            result.font = .systemFont(ofSize: landscape ? 14 : 15)
        }
        let unit = topUnit, side = unit + Self.topGap
        candidateStrip.frame = candidatePanel.bounds
        (candidatePanel as? CandidatePanelView)?.expandReachWidth = candidateStrip.expandReachWidth
        backButton.frame = CGRect(x: 0, y: 0, width: unit, height: unit)
        handPreview.frame = CGRect(x: side, y: 0, width: max(0, candidatePanel.bounds.width - 2 * side), height: unit)
        entries.frame = CGRect(x: 0, y: 0, width: candidatePanel.bounds.width, height: unit)
        handPreview.landscape = landscape
        bottom.layoutIfNeeded()
        for button in [insertButton, sendButton, stopButton] { button.frame = insertionSlot.bounds }
        fitCornerKeys(topRow: rows.first?.0)
        // Settings cover the keys only, so the Buffer lines stay visible while choosing.
        let panelHeight = panel.bounds.height
        var cover = keys.insetBy(dx: -5, dy: 0)
        cover.origin.x -= inset; cover.size.width += inset
        cover.origin.y -= lift; cover.size.height += lift
        panel.frame = cover
        // What a panel shows is cut to its height.
        if panelOpen, panel.bounds.height != panelHeight { renderPanel() }
        for extra in extraPanels { extra.frame = keys }
        applyExtraScheme()
        metrics.laidOut(width: view.bounds.width, height: view.bounds.height, requestedHeight: height.constant,
            containerHeight: Double(view.superview?.bounds.height ?? 0), topInset: Double(rows.first?.0.frame.minY ?? 0))
        diagnoseHeight(topInset: Double(rows.first?.0.frame.minY ?? 0))
        laidOutState = layoutState(rows: rows)
    }
    /// Logs (never text) whenever the laid-out or container height differs from the requested one.
    private func diagnoseHeight(topInset: Double) {
        guard let container = view.superview?.bounds.height else { return }
        let sample = KeyboardHeightDiagnostic.Sample(
            requested: Double(height.constant), laidOut: Double(view.bounds.height), container: Double(container),
            topInset: topInset, width: Double(view.bounds.width), widthSource: heightWidthSource,
            landscape: view.bounds.width > 600, buffer: bufferEnabled && !bufferPanel.isHidden,
            candidates: !candidatePanel.isHidden, expanded: expanded, spellings: !spellingStrip.isHidden,
            heightNudge: Double(heightNudge), extra: activeExtra?.rawValue ?? (panelOpen ? "settings" : "none"),
            provisional: awaitingProvisionalHeight, recoveries: gapRecoveryAttempts)
        if let message = heightDiagnostic.report(sample) {
            Self.heightLog.notice("\(message, privacy: .public)")
            lastHeightMismatch = message
        }
    }
    /// The last height mismatch reported, for tests and development builds.
    private(set) var lastHeightMismatch: String?
    /// The keys at either end of the top row sit in the container's rounded corners;
    /// their outer corner follows the container's so neither pokes into the curve.
    private func fitCornerKeys(topRow: UIView?) {
        let container = view.superview.map { view.convert($0.bounds, from: $0) } ?? view.bounds
        // The expand key's frame comes from the strip's own layout; settle it before measuring.
        candidateStrip.layoutIfNeeded()
        func fit(_ corner: UIRectCorner, _ key: UIView, in row: UIView) -> KeycapStyle.OuterCorner? {
            guard topRow === row else { return nil }
            return .fitting(corner, keyFrame: key.convert(key.bounds, to: view), in: container)
        }
        backButton.outerCorner = fit(.topLeft, backButton, in: candidatePanel)
        entries.layoutIfNeeded()
        entries.setOuterCorner(right: fit(.topRight, entries.button(.mailbox), in: candidatePanel))
        candidateStrip.expandCap.outerCorner = fit(.topRight, candidateStrip.expandCap, in: candidatePanel)
        statusLight.outerCorner = fit(.topLeft, statusLight, in: bufferPanel)
        insertButton.outerCorner = fit(.topRight, insertButton, in: bufferPanel)
        sendButton.outerCorner = insertButton.outerCorner
        stopButton.outerCorner = fit(.topRight, stopButton, in: bufferPanel)
    }
    private func cancelDeletes() { deleteButton.cancelPress(); chordDelete.cancelPress() }
    /// Height of every row above the keys and width of their side keys.
    private var topUnit: CGFloat { view.bounds.width > 600 ? 28 : 30 }
    private static let topGap: CGFloat = 4
    private func swapLanguages() {
        let old = preferences.sourceLanguage
        preferences.sourceLanguage = preferences.targetLanguage; preferences.targetLanguage = old; languageChanged()
    }
    private func refreshLanguageSwap() {
        let swapped = compactTypingKeys
        if deleteButton.isHidden != swapped { deleteButton.isHidden = swapped }
        if bottomLanguage.isHidden == swapped { bottomLanguage.isHidden = !swapped }
        if swapped { deleteButton.cancelPress() } else { chordDelete.cancelPress() }
        bottomLanguage.setTitle(surface.englishInput ? "EN" : "中", for: .normal)
        bottomLanguage.isSelected = surface.englishInput
        bottomLanguage.accessibilityLabel = surface.englishInput ? L("英文，切换中文", "English; switch to Chinese") : L("中文，切换英文", "Chinese; switch to English")
        if surface.usesCustomLayout {
            let actions = Set(surface.customLayout?.rows.flatMap { $0 }.map(\.action) ?? [])
            for (action, button) in customFunctions { button.isHidden = !actions.contains(action) }
            customBufferKey.isSelected = bufferEnabled
        } else if surface.usesStandardLayout, let mode = surface.standardMode {
            let actions = Set(StandardKeyboardGeometry.make(width: max(1, surface.bounds.width), mode: mode, landscape: view.bounds.width > 600, numericNineGrid: preferences.numericNineGrid).controls.keys)
            for (action, button) in standardFunctions { button.isHidden = !actions.contains(action) }
            bottomLanguage.setTitle(usesNineKey ? "中/英" : (directEnglish ? "中" : "英"), for: .normal)
        }
    }
    /// Space hold starts caret movement only when nothing is being composed.
    /// Selecting works only in the Buffer: iOS gives keyboards no way to select
    /// host text, so there the left Space moves the caret like the right Space.
    private func beginCaretDrag() -> Bool {
        guard onscreen, !hasComposition, engine.rawInput.isEmpty else { return false }
        if !bufferEnabled { guard let target = currentDocument, target == DocumentIdentity.read(textDocumentProxy) else { return false } }
        cancelDeletes(); insertButton.cancelPress(); surface.cancel(); breakAssociationChain()
        surface.feedback.send(.press); render(); return true
    }
    private func moveCaret(_ steps: Int) {
        guard onscreen, steps != 0 else { return }
        if bufferEnabled {
            let before = buffer.cursor
            buffer.moveCursor(steps)
            guard buffer.cursor != before else { return }
            render()
        } else {
            guard let target = currentDocument, delivery.moveCaret(by: steps, target: target) else { return }
        }
        caretSteps += 1; surface.feedback.send(.selection, combination: String(caretSteps))
    }
    // MARK: Space-bar gestures
    private var sweepRange = 0...0
    /// Sweeping: the finger's place across Space maps onto the visible words.
    private func beginSweep() -> Bool {
        guard onscreen, !candidateStrip.isHidden, candidateStrip.count > 0 else { return false }
        surface.cancel()
        let first = candidateStrip.firstVisibleIndex ?? 0
        sweepRange = first...max(first, candidateStrip.lastVisibleIndex ?? candidateStrip.count - 1)
        highlightIndex = nil
        return true
    }
    private func moveSweep(_ place: CGFloat) {
        let span = sweepRange.upperBound - sweepRange.lowerBound
        let index = sweepRange.lowerBound + Int((place * CGFloat(span)).rounded())
        guard index != highlightIndex, candidateStrip.buttons.indices.contains(index) else { return }
        highlightIndex = index; candidateStrip.setHighlight(index)
        caretSteps += 1; surface.feedback.send(.selection, combination: "sweep-\(caretSteps)")
    }
    private func endSweep(commit: Bool) {
        let index = highlightIndex; highlightIndex = nil; candidateStrip.setHighlight(nil)
        guard commit, let index, candidateStrip.buttons.indices.contains(index) else { return }
        candidateStrip.onSelect?(index)
    }
    /// Rolling: sliding up or down turns the candidate lines (the drum shows) with no word selected.
    private func beginRoller() -> Bool {
        guard onscreen, !candidateStrip.isHidden, candidateStrip.count > 0 else { return false }
        surface.cancel()
        if !expanded { candidateStrip.beginWheel(at: candidateStrip.middleVisibleIndex ?? 0, highlighted: false) }
        return true
    }
    private func rollCandidateLines(_ direction: Int) {
        guard onscreen, candidateStrip.count > 0 else { return }
        if expanded { candidateStrip.scrollRows(direction) }
        else if candidateStrip.isWheelActive { candidateStrip.turnWheel(direction) }
        else { candidateStrip.turnPage(direction) }
        surface.feedback.send(.selection, combination: "roll-\(direction)-\(caretSteps)")
        caretSteps += 1
    }
    /// Two fingers sliding up open the Buffer; sliding down close it. A Buffer that is still generating stays open, since
    /// closing would cancel the answer on its way.
    private func slideBuffer(open: Bool) {
        guard onscreen else { return }
        if open {
            guard !bufferEnabled else { return }
            switchBuffer()
            // It rises into place, so the slide reads as bringing the Buffer up.
            bufferPanel.layoutIfNeeded()
            bufferPanel.alpha = 0; bufferPanel.transform = CGAffineTransform(translationX: 0, y: 22)
            UIView.animate(withDuration: 0.36, delay: 0, usingSpringWithDamping: 0.8, initialSpringVelocity: 0.5, options: [.allowUserInteraction]) {
                self.bufferPanel.alpha = 1; self.bufferPanel.transform = .identity
            }
        } else if bufferEnabled {
            if buffer.generating { status.text = L("正在生成，缓冲区暂不关闭", "Still working; the Buffer stays open"); return }
            // It sinks away first and the Buffer closes as it goes, so the slide reads as putting the Buffer down.
            closeBufferAnimated()
        }
    }
    /// Pinching two fingers from the sides to the middle puts the field's text straight into the Buffer: no
    /// confirmation, the Buffer opens if needed, and anything already in it is replaced.
    private func pinchHostTextIntoBuffer() {
        guard onscreen else { return }
        if hasComposition { surface.cancel(); engine.clear(); snapshot = .init() }
        let wasOpen = bufferEnabled, covers = wasOpen && !buffer.source.isEmpty
        if !wasOpen { toggleBuffer() }
        guard bufferEnabled else { return }
        if covers { cancelRequest(); buffer = .init(); sourceChanged(); render() }
        // A Buffer that has just opened or emptied is still asking the field for its text.
        if wasOpen && !covers { importHostText() }
        else { DispatchQueue.main.asyncAfter(deadline: .now() + 0.3) { [weak self] in self?.importHostText() } }
    }
    /// Expanded candidates are a one-shot view: choosing or typing returns to one row.
    private func collapseCandidates() {
        guard expanded else { return }
        expanded = false; candidateStrip.setNeedsLayout(); resize()
    }
    private func noteTypingKey(backspace: Bool = false) {
        if punctuationOpen { punctuationOpen = false; render() }
        // A key press hides associations; Delete also ends the learning chain.
        if backspace { breakAssociationChain() } else { associations = [] }
        if !backspace { collapseCandidates() }
        guard isDefaultBuffer else { return }
        liveTyping.noteKey(at: uptime, isRepeat: false, isBackspace: backspace); session.noteKey(at: uptime)
    }
    private func stopDefaultAutoSend() {
        autoTimer?.invalidate(); autoTimer = nil; autoClock.reset(); autoTarget = nil
    }
    private func setDefaultDelay(_ delay: Double) {
        stopDefaultAutoSend(); defaultDelay = delay; autoSuspended = false; autoAwaitingOrdinaryEdit = false
        UserDefaults.standard.set(delay, forKey: "defaultBuffer.autoDelay")
    }
    /// The Default readout: live speed (still falling while you pause), keys per character,
    /// keys per second, and how long you have paused. Tap it to sign the app's text.
    private func updateTypingStats() {
        let now = uptime
        // Icons and numerals only, so the figures need no translation. Icons: speedometer = characters a minute,
        // keyboard = keys a character (code length), bolt = keys a second, hourglass = idle, timer = auto-send.
        typealias Item = TypingStatsView.Item
        let cpm = Item(symbol: "speedometer", value: "", spoken: L("每分钟字数", "Characters per minute"))
        let code = Item(symbol: "keyboard", value: "", spoken: L("每字击键数", "Keys per character"))
        let rate = Item(symbol: "bolt", value: "", spoken: L("每秒击键数", "Keys per second"))
        func with(_ item: Item, _ value: String) -> Item { var copy = item; copy.value = value; return copy }
        var items: [Item] = []
        if let value = liveTyping.charactersPerMinute(at: now) { items.append(with(cpm, "\(Int(value.rounded()))")) }
        if let value = liveTyping.codeLength { items.append(with(code, String(format: "%.2f", value))) }
        if let value = liveTyping.keysPerSecond { items.append(with(rate, String(format: "%.1f", value))) }
        if items.isEmpty { items = [with(cpm, "—"), with(code, "—"), with(rate, "—")] }
        if !liveTyping.isEmpty, let idle = liveTyping.idleSeconds(at: now), idle >= 1 {
            items.append(Item(symbol: "hourglass", value: "\(Int(idle))s", spoken: L("停顿秒数", "Idle seconds")))
        }
        let enabled = [1.0, 2, 3, 5].contains(defaultDelay) && !autoSuspended
        if enabled { items.append(Item(symbol: "timer", value: String(format: "%.1fs", max(0, defaultDelay - autoClock.headAge)), spoken: L("自动上屏倒计时", "Auto-send countdown"))) }
        typingStats.update(items)
    }
    private func refreshDefaultBuffer() {
        typingStats.isHidden = !isDefaultBuffer
        guard isDefaultBuffer, onscreen else { statsTimer?.invalidate(); statsTimer = nil; stopDefaultAutoSend(); return }
        updateTypingStats()
        if statsTimer == nil {
            let timer = Timer(timeInterval: 0.5, repeats: true) { [weak self] _ in
                guard let self, self.isDefaultBuffer, self.onscreen else { self?.statsTimer?.invalidate(); self?.statsTimer = nil; return }
                self.updateTypingStats()
            }
            statsTimer = timer; RunLoop.main.add(timer, forMode: .common)
        }
        let enabled = [1.0, 2, 3, 5].contains(defaultDelay) && !autoSuspended
        guard typingCardPreview == nil, enabled, !buffer.pending.isEmpty, buffer.retainedResults.isEmpty, buffer.result == nil, let target = currentDocument,
              target == DocumentIdentity.read(textDocumentProxy) else { stopDefaultAutoSend(); return }
        guard !autoAwaitingOrdinaryEdit else { stopDefaultAutoSend(); return }
        if autoTarget != target { stopDefaultAutoSend(); autoTarget = target }
        autoClock.synchronize(buffer.pending)
        if hasComposition || buffer.generating { autoClock.pause() }
        #if KEYBOARD_LAYOUT_TESTS
        // A fixture with an injected clock advances explicitly. A wall-clock
        // timer would consume the next block while awaiting proxy callbacks.
        if developmentManualAutoTicks { autoTimer?.invalidate(); autoTimer = nil; return }
        #endif
        guard autoTimer == nil else { return }
        let timer = Timer(timeInterval: 0.1, repeats: true) { [weak self] _ in self?.tickDefaultBuffer() }
        autoTimer = timer; RunLoop.main.add(timer, forMode: .common)
    }
    private func tickDefaultBuffer() {
        guard typingCardPreview == nil, onscreen, isDefaultBuffer, !autoSuspended,
              !autoAwaitingOrdinaryEdit, let target = autoTarget,
              target == currentDocument, target == DocumentIdentity.read(textDocumentProxy) else { stopDefaultAutoSend(); return }
        autoClock.synchronize(buffer.pending)
        if autoClock.tick(at: uptime, lifetime: defaultDelay, canAge: !hasComposition && !buffer.generating && !insertButton.isHighlighted) {
            if !deliver(all: false) { stopDefaultAutoSend(); autoSuspended = true }
        }
        refreshDefaultBuffer()
    }
    private func refreshMoreMenu() {
        let state = MenuState(scheme: scheme, chordScheme: chordSchemeOn, chordPlugin: chordPluginOn, imported: importedSchemeSelection,
            importedLayouts: importedKeyboardLayouts, nineKeyEngine: usesNineKeyEngine,
            schemas: importedSchemeLibrary.packages.flatMap { package in
                package.schemas.flatMap { [package.id, $0.id, $0.name] }
            }, haptics: preferences.haptics, hapticStrength: preferences.hapticStrength,
            sounds: preferences.keySounds, traditional: preferences.traditional, theme: preferences.resolvedTheme,
            layout: preferences.ordinaryLayout, customLayout: customLayoutSnapshot != nil,
            directSwipeSymbols: preferences.directSwipeSymbols, swipeSymbols: preferences.longPressSwipeSymbols, english: directEnglish,
            utilityCells: surface.hasUtilityCells, language: Locale.preferredLanguages.first)
        guard state != menuState else { return }
        menuState = state
        let levels: [(String, HapticStrength?)] = [(L("关闭", "Off"), nil), (L("轻", "Light"), .light), (L("强", "Strong"), .strong), (L("更强", "Stronger"), .strongest)]
        let haptics = UIMenu(title: L("按键震动", "Key haptics"), image: UIImage(systemName: "iphone.radiowaves.left.and.right"), children: levels.map { title, strength in
            UIAction(title: title, state: (strength == nil ? !preferences.haptics : preferences.haptics && preferences.hapticStrength == strength) ? .on : .off) { [weak self] _ in
                guard let self else { return }
                self.preferences.haptics = strength != nil
                if let strength { self.preferences.hapticStrength = strength }
                self.preferencesStore.save(self.preferences)
                self.surface.feedback.enabled = self.preferences.haptics
                self.surface.feedback.strength = self.preferences.hapticStrength
                self.surface.feedback.send(.commit); self.refreshMoreMenu()
            }
        })
        var schemeActions: [UIMenuElement] = InputScheme.allCases.filter { $0 != .chord || chordPluginOn }.map { value in
            UIAction(title: value.title, state: activeExtra == nil && importedSchemeSelection == nil && (value == .chord ? chordSchemeOn : value == scheme && !chordSchemeOn) ? .on : .off) { [weak self] _ in
                guard let self else { return }
                self.selectExtra(nil)
                self.settle(); self.importedSchemeSelection = nil; self.saveImportedSchemeChoice()
                self.pick(value); self.render()
            }
        }
        for package in importedSchemeLibrary.packages {
            for imported in package.schemas {
                let selection = RimeSchemeSelection(packageID: package.id, schemaID: imported.id)
                schemeActions.append(UIAction(title: imported.name, state: activeExtra == nil && selection == importedSchemeSelection ? .on : .off) { [weak self] _ in
                    guard let self else { return }
                    self.selectExtra(nil)
                    self.settle(); self.importedSchemeSelection = selection; self.saveImportedSchemeChoice()
                    self.importedSchemeEnglish = false; self.saveImportedSchemeChoice()
                    self.preferNativeImportedLayout(selection)
                    self.choose(self.preferences.scheme); self.render()
                })
            }
        }
        for extra in ExtraScheme.allCases where extra.isEnabled {
            let blocked = extra == .voice && !hasFullAccess
            schemeActions.append(UIAction(title: extra.title, subtitle: blocked ? L("需要完全访问", "Needs Full Access") : nil, image: UIImage(systemName: extra.symbol),
                                          attributes: blocked ? .disabled : [], state: activeExtra == extra ? .on : .off) { [weak self] _ in self?.selectExtra(extra) })
        }
        let schemes = UIMenu(title: L("输入方案", "Input scheme"), image: UIImage(systemName: "keyboard"), children: schemeActions)
        let keySounds = UIAction(title: L("按键音效", "Key sounds"), image: UIImage(systemName: "speaker.wave.2"), state: preferences.keySounds ? .on : .off) { [weak self] _ in
            guard let self else { return }
            self.preferences.keySounds.toggle(); self.preferencesStore.save(self.preferences)
            self.surface.feedback.soundEnabled = self.preferences.keySounds
            self.refreshMoreMenu()
        }
        let matrix = UIAction(title: L("候选矩阵（展开按钮）", "Candidate matrix (expand key)"), image: UIImage(systemName: "square.grid.2x2"), state: preferences.candidateMatrix ? .on : .off) { [weak self] _ in
            guard let self else { return }
            self.preferences.candidateMatrix.toggle(); self.preferencesStore.save(self.preferences)
            if !self.preferences.candidateMatrix { self.expanded = false }
            self.refreshMoreMenu(); self.render()
        }
        let traditional = UIAction(title: L("繁体输出", "Traditional Chinese output"), image: UIImage(systemName: "character.book.closed"), state: preferences.traditional ? .on : .off) { [weak self] _ in self?.toggleScript() }
        var items: [UIMenuElement] = [schemes, keySounds, matrix, traditional]
        let themes = UIMenu(title: L("宠物与配色", "Pet & colors"), image: UIImage(systemName: "paintpalette"), children: StatusSkin.themes.map { theme in
            UIAction(title: theme.title, image: theme.usesDot ? UIImage(systemName: "circle.fill") : nil,
                     state: preferences.resolvedTheme == theme ? .on : .off) { [weak self] _ in self?.selectKeyboardTheme(theme) }
        })
        items.insert(themes, at: 2)
        // Keep the remembered nine-key preference for built-in Pinyin, but show QWERTY selected
        // while the current schema cannot use nine-key. Orthogonal is a layout of its own.
        let selectedLayout: OrdinaryKeyboardLayout = usesChordLayout ? .orthogonal : usesNineKeyEngine ? .nineKey : .qwerty
        let layouts = UIMenu(title: L("键位布局", "Key layout"), image: UIImage(systemName: "square.grid.3x3"), children: OrdinaryKeyboardLayout.allCases.map { layout in
            let supported = layout == .orthogonal ? true : importedSchemeSelection == nil
                ? layout != .nineKey || scheme == .pinyin
                : (layout == .nineKey ? importedKeyboardLayouts?.nineKeySchemaID : importedKeyboardLayouts?.qwertySchemaID) != nil
            return UIAction(title: layout == .qwerty ? "26 键 · QWERTY" : layout == .nineKey ? "9 键 · 全拼" : L("正交 · Orthogonal", "Orthogonal grid"),
                     subtitle: !supported && importedSchemeSelection != nil ? L("方案包未提供此布局的编码", "The package does not include an encoder for this layout")
                         : layout == .orthogonal && !chordsResolve ? chordPluginOn ? L("按键输入；并击需要 isaac2026 方案", "Tap typing; chords need the isaac2026 scheme") : L("按键输入；并击需要开启并击插件", "Tap typing; chords need the chord plugin") : nil,
                     attributes: supported ? [] : .disabled,
                     state: selectedLayout == layout && (customLayoutSnapshot == nil || usesNineKeyEngine || usesChordLayout) ? .on : .off) { [weak self] _ in
                guard let self else { return }; self.settle(); self.customLayoutSnapshot = nil
                self.preferences.overriddenCustomLayoutRevision = CustomLayoutStore().load().revision
                self.preferences.ordinaryLayout = layout; self.preferencesStore.save(self.preferences)
                self.choose(self.preferences.scheme); self.render()
            }
        })
        items.append(layouts)
        var swipes: UIMenu?, typing: [UIMenuElement] = []
        if !usesChordLayout {
            let menu = UIMenu(title: L("上滑数字和符号", "Swipe symbols"), image: UIImage(systemName: "arrow.up.square"), children: [
                (L("关闭", "Off"), 0), (L("长按后上滑", "Hold then swipe"), 1), (L("直接上滑", "Swipe directly"), 2)
            ].map { title, mode in
                UIAction(title: title, state: (preferences.longPressSwipeSymbols ? (preferences.directSwipeSymbols ? 2 : 1) : 0) == mode ? .on : .off) { [weak self] _ in
                    guard let self else { return }
                    self.preferences.longPressSwipeSymbols = mode != 0; self.preferences.directSwipeSymbols = mode == 2
                    self.preferencesStore.save(self.preferences)
                    self.surface.longPressSwipeSymbols = mode != 0; self.surface.directSwipeSymbols = mode == 2
                    self.refreshMoreMenu(); self.render()
                }
            })
            items.append(menu); swipes = menu
        }
        closingSettingActions = []; oneShotSettingActions = []
        if !surface.hasUtilityCells {
            let language = UIAction(title: directEnglish ? L("切换中文", "Switch to Chinese") : L("切换英文", "Switch to English"), image: UIImage(systemName: "globe")) { [weak self] _ in self?.toggleLanguage() }
            let emoji = UIAction(title: L("表情", "Emoji"), image: UIImage(systemName: "face.smiling")) { [weak self] _ in self?.surface.showEmoji() }
            items += [language, emoji]; typing = [language, emoji]
            // The emoji page takes the place of the keys this panel lies over.
            closingSettingActions = [ObjectIdentifier(emoji)]; oneShotSettingActions = [ObjectIdentifier(language), ObjectIdentifier(emoji)]
        }
        items.append(haptics)
        // One list of settings, shown two ways: the panel's ribbon pages, and a menu with the same entries.
        keyboardMenu = UIMenu(children: items)
        keyboardSettingsPages = [
            .init(item: .init(id: "scheme", title: schemes.title, symbol: "keyboard"), elements: [schemes]),
            .init(item: .init(id: "layout", title: layouts.title, symbol: "square.grid.3x3"), elements: [layouts] + (swipes.map { [$0] } ?? [])),
            .init(item: .init(id: "look", title: themes.title, symbol: "paintpalette"), elements: [themes]),
            .init(item: .init(id: "keys", title: L("按键反馈", "Key feedback"), symbol: "hand.tap"), elements: [haptics, keySounds]),
            .init(item: .init(id: "typing", title: L("候选与输出", "Candidates & output"), symbol: "text.cursor"), elements: [matrix, traditional] + typing),
        ]
    }
    /// `activelySent` is a person's tap or hold, as opposed to the auto-send timer; when it leaves the Buffer with nothing
    /// in it, the Buffer closes.
    @discardableResult private func deliver(all: Bool, activelySent: Bool = false) -> Bool {
        if let selectedPlugin, pluginAuthorization(selectedPlugin.gateID) == nil || pluginAuthorization(selectedPlugin.gateID) != resultPluginAuthorization {
            cancelRequest(); buffer.invalidateResult(); return false
        }
        surface.cancel(); if !snapshot.preedit.isEmpty { settle(); return false }
        guard onscreen, !buffer.generating, currentDocument == DocumentIdentity.read(textDocumentProxy) else { return false }
        let blocks = needsPluginResult ? buffer.pluginPending : buffer.pending
        let text = all ? blocks.joined() : blocks.first ?? ""
        guard !text.isEmpty, let target = currentDocument, delivery.insert(text, target: target) else { return false }
        // Read aloud exactly what was sent: one block per tap, everything on a hold.
        if realtime && preferences.speakTranslation { speaker.speak(text, language: preferences.targetLanguage) }
        let sent = finishDelivery(all: all)
        if sent, activelySent, buffer.source.isEmpty, (needsPluginResult ? buffer.pluginPending : buffer.pending).isEmpty { closeBufferAnimated() }
        return sent
    }
    /// The status row opens all export formats without inserting anything yet.
    private func showTypingCard() {
        guard typingCardPreview == nil, onscreen, isDefaultBuffer,
              currentDocument == DocumentIdentity.read(textDocumentProxy) else { return }
        guard let snapshot = TypingCardSnapshot(session: session) else {
            status.text = L("先打几个字，再点这里分享统计", "Type a little, then tap here to share stats"); render(); return
        }
        do {
            let png = try TypingStatsCard.render(snapshot)
            let preview = TypingCardPreview(png: png, fullAccess: canExportTypingCard,
                                            blockText: TypingStatsText.matrix(snapshot), plainText: typingSignature() ?? "")
            cancelDeletes(); surface.cancel(); stopDefaultAutoSend()
            typingCardPNG = png; typingCardFigures = snapshot; typingCardPreview = preview
            preview.onClose = { [weak self] in self?.dismissTypingCard() }
            preview.onCopy = { [weak self] in self?.copyTypingCard() }
            preview.onSave = { [weak self] in self?.saveTypingCard() }
            preview.onPhotos = { [weak self] in self?.saveTypingCardToPhotos() }
            preview.onText = { [weak self] text in self?.dismissTypingCard(resume: false); self?.appendTypingSignature(text: text) }
            preview.onCopyText = { [weak self] text in self?.copyTypingStatsText(text) }
            preview.translatesAutoresizingMaskIntoConstraints = false; view.addSubview(preview)
            NSLayoutConstraint.activate([
                preview.leadingAnchor.constraint(equalTo: view.leadingAnchor), preview.trailingAnchor.constraint(equalTo: view.trailingAnchor),
                preview.topAnchor.constraint(equalTo: view.topAnchor), preview.bottomAnchor.constraint(equalTo: view.bottomAnchor)
            ])
            UIAccessibility.post(notification: .screenChanged, argument: preview)
        } catch { status.text = error.localizedDescription; render() }
    }
    private func dismissTypingCard(resume: Bool = true) {
        typingCardPreview?.removeFromSuperview(); typingCardPreview = nil; typingCardPNG = nil; typingCardFigures = nil
        if resume { refreshDefaultBuffer() }
    }
    private func copyTypingCard() {
        guard canExportTypingCard else { typingCardPreview?.showMessage(L("复制图片需要完全访问。", "Copying images needs Full Access.")); return }
        guard let png = typingCardPNG else { return }
        do { try TypingStatsCard.copy(png); typingCardPreview?.showMessage(L("图片已复制；若聊天不支持粘贴图片，请使用保存到相册。", "Copied. If your chat cannot paste images, use Save to Photos.")) }
        catch { typingCardPreview?.showMessage(error.localizedDescription) }
    }
    private func saveTypingCard() {
        guard canExportTypingCard else { typingCardPreview?.showMessage(L("保存到 App 需要完全访问。", "Saving to the app needs Full Access.")); return }
        guard let png = typingCardPNG else { return }
        do { try typingCardStore.save(png, figures: typingCardFigures); typingCardPreview?.showMessage(L("已保存到 \(ProductBrand.name) → 打字统计卡片，可从那里保存到相册。", "Saved to \(ProductBrand.name) → Typing stats card, where you can save to Photos.")) }
        catch { typingCardPreview?.showMessage(error.localizedDescription) }
    }
    private func saveTypingCardToPhotos() {
        guard canExportTypingCard else { typingCardPreview?.showMessage(L("键盘保存图片需要完全访问。", "Saving from the keyboard needs Full Access.")); return }
        guard !typingCardSavingPhoto, let png = typingCardPNG, let preview = typingCardPreview else { return }
        // Keep the explicitly exported PNG available if the system permission prompt dismisses the keyboard.
        do { try typingCardStore.save(png, figures: typingCardFigures) } catch { preview.showMessage(error.localizedDescription); return }
        typingCardSavingPhoto = true; preview.setSaving(true)
        preview.showMessage(L("请允许添加照片，正在保存…", "Allow adding photos to save the image…"))
        Task { [weak self, weak preview] in
            let message: String
            do { try await TypingCardPhotos().save(png); message = L("已保存到相册，可在聊天中选择这张照片。", "Saved to Photos. Select this image in your chat.") }
            catch { message = error.localizedDescription }
            self?.typingCardSavingPhoto = false
            preview?.setSaving(false); preview?.showMessage(message)
        }
    }
    private func copyTypingStatsText(_ text: String) {
        guard canExportTypingCard else { typingCardPreview?.showMessage(L("复制文字需要完全访问，也可直接追加到输入框。", "Copying needs Full Access. You can insert the text instead.")); return }
        UIPasteboard.general.setItems([[UTType.utf8PlainText.identifier: text]], options: [.localOnly: true])
        typingCardPreview?.showMessage(L("文字已复制。", "Text copied."))
    }
    /// Appends only the explicitly selected text through the normal delivery path.
    private func appendTypingSignature(text: String? = nil) {
        guard onscreen, let target = currentDocument, target == DocumentIdentity.read(textDocumentProxy) else { return }
        guard let line = text ?? typingSignature() else { status.text = L("先打几个字，再点这里附上打字数据", "Type a little first, then tap here to add your typing stats"); render(); return }
        surface.cancel(); settle()
        // The proxy only sees a window of text after the caret: walk it to the end.
        for _ in 0..<64 {
            guard let after = textDocumentProxy.documentContextAfterInput, !after.isEmpty,
                  delivery.moveCaret(by: after.count, target: target) else { break }
        }
        let before = textDocumentProxy.documentContextBeforeInput ?? ""
        let gap = before.isEmpty ? "" : before.hasSuffix("\n\n") ? "" : before.hasSuffix("\n") ? "\n" : "\n\n"
        guard delivery.insert(gap + line, target: target) else { return }
        // Signed and sent: the next signature starts from zero, and the readout clears now.
        session.reset(); liveTyping.reset(); updateTypingStats()
        surface.feedback.send(.commit); status.text = L("已在末尾附上打字数据", "Typing stats added at the end"); render()
    }
    func typingSignature() -> String? {
        guard !session.isEmpty else { return nil }
        var figures = [L("共 \(session.characters) 字", "\(session.characters) characters")]
        if let cpm = session.charactersPerMinute { figures.append(L("平均 \(Int(cpm.rounded())) 字/分", "avg \(Int(cpm.rounded())) cpm")) }
        if session.peakCharactersPerMinute > 0 { figures.append(L("最快 \(Int(session.peakCharactersPerMinute.rounded())) 字/分", "peak \(Int(session.peakCharactersPerMinute.rounded())) cpm")) }
        if let code = session.codeLength { figures.append(String(format: L("码长 %.2f 触/字", "%.2f keys/char"), code)) }
        if let keys = session.keysPerSecond { figures.append(String(format: L("击键 %.1f 触/秒", "%.1f keys/s"), keys)) }
        return "—\n" + figures.joined(separator: " · ") + "\n" + L("来自 \(ProductBrand.name) 免费开源输入法", "Sent from \(ProductBrand.name), the free open-source input method")
    }
    private func refreshBufferImports() {
        let visible = bufferEnabled && onscreen
        let canOffer = visible && buffer.source.isEmpty && !hasComposition && !buffer.generating && hostImportTask == nil
        let beganOffering = canOffer && !wasOfferingHostText
        wasOfferingHostText = canOffer
        if beganOffering, let target = currentDocument {
            delivery.requestHostContext(target: target)
            let epoch = bufferImportEpoch
            DispatchQueue.main.asyncAfter(deadline: .now() + 0.15) { [weak self] in
                guard let self, self.bufferImportEpoch == epoch, self.currentDocument == target else { return }
                self.refreshBufferImports()
            }
        }
        offeredHostText = canOffer ? currentDocument.flatMap { delivery.hostTextSnapshot(target: $0) }.flatMap { $0.text.isEmpty ? nil : $0 } : nil
        source.placeholder = selectedPlugin?.placeholder ?? ""
        source.caretLocation = visible ? BufferComposition(source: buffer.source, cursor: buffer.cursor, preedit: compositionText, font: source.font).caretRange.location : nil
    }
    private func cancelBufferImport() {
        bufferImportEpoch = UUID(); hostImportTask?.cancel(); hostImportTask = nil
        wasOfferingHostText = false
        offeredHostText = nil
    }
    private func importHostText() {
        guard onscreen, bufferEnabled, buffer.source.isEmpty, !hasComposition,
              hostImportTask == nil, let offered = offeredHostText else { return }
        // Hand off browsing before the import owns its temporary pause. Otherwise
        // completion could restore the browser's pause after it was dismissed.
        if clipboardPresentation != nil {
            closeClipboard(restoringAuto: true); panelOpen = false
        }
        let epoch = bufferImportEpoch, plugin = selectedPlugin
        let wasSuspended = autoSuspended
        surface.feedback.send(.press); cancelDeletes(); surface.cancel(); cancelRequest()
        captureTimer?.invalidate(); captureTimer = nil; hostSnapshot = nil
        stopDefaultAutoSend(); autoSuspended = true
        hostImportTask = Task { [weak self] in
            guard let self else { return }
            let outcome = await self.delivery.importHostText(offered, valid: {
                self.onscreen && self.bufferEnabled && self.bufferImportEpoch == epoch && self.selectedPlugin == plugin
            }, keep: { text in
                guard self.buffer.source.isEmpty, !self.hasComposition else { return false }
                self.buffer.insert(text); self.render()
                return true
            })
            guard self.bufferImportEpoch == epoch else { return }
            self.hostImportTask = nil; self.autoSuspended = wasSuspended; self.snapshotHost()
            switch outcome {
            case .moved: self.status.text = L("已移入缓冲区", "Moved into Buffer")
            case .copied: self.status.text = L("已复制可读取的文字，输入框原文保留", "Readable text copied; the original stays in the input field")
            case .retained: self.status.text = L("文字已存入缓冲区，输入框剩余文字保留", "Text saved in Buffer; remaining text stays in the input field")
            case .changed: self.status.text = L("输入框已变化，请重新点击导入", "The input field changed; tap to import again")
            }
            self.sourceChanged(); self.render()
        }
        refreshBufferImports()
    }
    private func explainClipboardAccess() {
        status.text = L("读取剪贴板需要为 \(ProductBrand.name) 开启“完全访问”", "Pasting needs Full Access for \(ProductBrand.name)"); render()
    }
    private func beginPaste(collectOnly: Bool = false) -> Bool {
        guard onscreen, bufferEnabled, pendingPaste == nil, hostImportTask == nil, let target = currentDocument,
              target == DocumentIdentity.read(textDocumentProxy) else { return false }
        guard canReadClipboard else { explainClipboardAccess(); return false }
        surface.feedback.send(.press); surface.cancel(); settle(); cancelDeletes()
        pendingPaste = PendingPaste(target: target, plugin: selectedPlugin, savedBuffer: buffer, expectedRevision: buffer.sourceRevision)
        pendingPaste?.collectOnly = collectOnly
        refreshBufferImports()
        return true
    }
    private func pasteIntoBuffer(itemProviders: [NSItemProvider], collectOnly: Bool = false) {
        guard let provider = itemProviders.first(where: { $0.canLoadObject(ofClass: NSString.self) }), beginPaste(collectOnly: collectOnly),
              let request = pendingPaste?.id else { return }
        // UIPasteControl supplies the provider for this explicit tap. Retain the
        // draft while loading it, including a host's first-paste permission alert.
        _ = provider.loadObject(ofClass: NSString.self) { [weak self] object, _ in
            let text = object as? String ?? ""
            Task { @MainActor [weak self] in
                guard let self, self.pendingPaste?.id == request else { return }
                self.pendingPaste?.text = text
                self.applyPendingPaste()
            }
        }
    }
    private func applyPendingPaste() {
        guard onscreen, let paste = pendingPaste, let text = paste.text else { return }
        pendingPaste = nil
        guard canReadClipboard, bufferEnabled, selectedPlugin == paste.plugin, currentDocument == paste.target,
              DocumentIdentity.read(textDocumentProxy) == paste.target, buffer.sourceRevision == paste.expectedRevision else { refreshBufferImports(); return }
        if paste.restoreBuffer { buffer = paste.savedBuffer; buffer.cancel() }
        guard !text.isEmpty else { status.text = L("剪贴板里没有可粘贴的文字", "No clipboard text is available to paste"); render(); return }
        if paste.collectOnly {
            do {
                clipboardEntries = try clipboardStore.collect(text)
                clipboardMessage = L("已收录于本机", "Saved on this device")
                status.text = clipboardMessage
            } catch TextClipboardStore.Failure.invalidText {
                clipboardMessage = L("文字超过 16 KiB，未收录", "Text exceeds 16 KiB; nothing saved")
                status.text = clipboardMessage
            } catch {
                clipboardMessage = L("无法保存剪贴板，原文未改变", "Could not save clipboard text; the original is unchanged")
                status.text = clipboardMessage
            }
            render(); return
        }
        // Only the clipboard history collects text now; the Buffer's own input line has no paste control.
    }
    private func readOutputBlock(_ index: Int) {
        guard onscreen, needsPluginResult, selectedPlugin != .art, !buffer.generating, buffer.pluginPending.indices.contains(index) else { return }
        surface.feedback.send(.press)
        speaker.replay(buffer.pluginPending[index], language: realtime ? preferences.targetLanguage : nil)
    }
    private func finishDelivery(all: Bool) -> Bool {
        if needsPluginResult { buffer.consumePlugin(all: all) } else { autoClock.consumed(all: all); buffer.consumed(all: all) }
        // Delivery is not a source edit: never schedule a translation of a remainder.
        surface.feedback.send(.commit); render(); return true
    }
    private func deliverSource() {
        surface.cancel(); if !snapshot.preedit.isEmpty { settle(); return }
        guard onscreen, !buffer.generating, !buffer.source.isEmpty,
              let target = currentDocument, delivery.insert(buffer.source, target: target) else { return }
        cancelRequest(); buffer.consumeSource(); surface.feedback.send(.commit); render()
    }
    private func cancelRequest() { dismissAIConsent(); insertButton.cancelPress(); pressedInsertion = nil; lastRunFailed = false; runner.cancel(); buffer.cancel(); reveal.stop(); caption.stop(); revealGeneration = nil }
    private var outputState: StatusLight.State {
        if buffer.generating { return buffer.preview.isEmpty ? .waiting : .streaming }
        if lastRunFailed { return .failed }
        return (needsPluginResult ? buffer.pluginPending : buffer.pending).isEmpty ? .idle : .ready
    }
    private func reloadPreferences() {
        #if KEYBOARD_LAYOUT_TESTS
        // Keep explicit test fixtures across appearance callbacks without reading
        // or rewriting the app's installed schemes and active custom layout.
        if developmentPreferencesAreIsolated { return }
        #endif
        config = store.load(); preferences = preferencesStore.load()
        offersDevices = ServiceFeature.isEnabled() && config.serviceNote.signedIn; devices.reload()
        exchangeTranslationChoice()
        if let plugin = selectedPlugin, pluginAuthorization(plugin.rawValue) == nil {
            cancelRequest(); buffer.invalidateResult(); selectedPlugin = nil
        }
        applyAssociationReset(config.associationResetRevision)
        let appearance = KeyboardAppearanceStore().load()
        if let revision = appearance.revision, revision != preferences.appliedKeyboardAppearanceRevision {
            preferences.ordinaryLayout = appearance.layout
            if preferences.keyboardThemeMigrationVersion == 0 { preferences.keyboardSkin = appearance.skin }
            preferences.appliedKeyboardAppearanceRevision = revision; preferencesStore.save(preferences)
        }
        if let revision = appearance.longPressSwipeSymbolsRevision, revision != preferences.appliedLongPressSwipeSymbolsRevision {
            preferences.longPressSwipeSymbols = appearance.longPressSwipeSymbols
            preferences.directSwipeSymbols = appearance.directSwipeSymbols
            preferences.appliedLongPressSwipeSymbolsRevision = revision
        }
        surface.longPressSwipeSymbols = preferences.longPressSwipeSymbols
        surface.directSwipeSymbols = preferences.directSwipeSymbols
        if let revision = appearance.layoutOptionsRevision, revision != preferences.appliedLayoutOptionsRevision {
            preferences.portraitHeight = appearance.portraitHeight; preferences.landscapeHeight = appearance.landscapeHeight
            preferences.numericNineGrid = appearance.numericNineGrid; preferences.appliedLayoutOptionsRevision = revision
        }
        surface.numericNineGrid = preferences.numericNineGrid
        if let revision = appearance.keyStyleRevision, revision != preferences.appliedKeyStyleRevision {
            preferences.keyStyle = appearance.keyStyle; preferences.appliedKeyStyleRevision = revision; preferencesStore.save(preferences)
        }
        let savedTheme = KeyboardThemeStore().load()
        let explicitAppTheme = savedTheme.revision != nil && savedTheme.revision != preferences.appliedKeyboardThemeRevision
        preferences.reconcileTheme(savedTheme)
        // Load once at presentation, never in response to an in-progress key gesture.
        let customLibrary = CustomLayoutStore().load()
        customLayoutSnapshot = preferences.overriddenCustomLayoutRevision == customLibrary.revision ? nil : customLibrary.active
        importedSchemeLibrary = importedSchemeStore.load()
        if let data = UserDefaults.standard.data(forKey: "imported-rime-choice-v1"),
           let choice = try? JSONDecoder().decode(KeyboardRimeSchemeChoice.self, from: data),
           choice.appRevision == importedSchemeLibrary.revision {
            importedSchemeSelection = choice.selection; importedSchemeEnglish = choice.englishInput
        } else {
            importedSchemeSelection = importedSchemeLibrary.active
            importedSchemeEnglish = false
            if let selection = importedSchemeSelection { preferNativeImportedLayout(selection) }
            saveImportedSchemeChoice()
        }
        let schemeBefore = preferences.scheme
        preferences.reconcile(scheme: config.scheme, revision: config.schemeSelectionRevision)
        if preferences.scheme == .chord && schemeBefore != .chord, officialPlugins?.isEnabled(legacyID: "chord") == true { preferences.ordinaryLayout = .orthogonal }
        // A rotation picked in the RIMES app applies once, then the keyboard's own edits stand.
        if let revision = config.statusSkinsRevision, revision != preferences.appliedSkinRevision {
            preferences.statusSkinRotation = config.statusSkins ?? []; preferences.appliedSkinRevision = revision
            let rotation = StatusSkin.rotation(preferences.statusSkinRotation)
            if !explicitAppTheme && !rotation.contains(preferences.resolvedTheme) { preferences.statusSkin = rotation[0].rawValue }
        }
        preferences.keyboardSkin = preferences.resolvedTheme.keyboardStyle
        if savedTheme.revision == nil || savedTheme.selection != preferences.resolvedTheme { persistKeyboardTheme() }
        preferencesStore.save(preferences); surface.feedback.enabled = preferences.haptics; surface.feedback.strength = preferences.hapticStrength
        surface.feedback.soundEnabled = preferences.keySounds
        engine.traditional = preferences.traditional
        refreshPluginMenu(); render()
    }
    private func saveImportedSchemeChoice() {
        let choice = KeyboardRimeSchemeChoice(appRevision: importedSchemeLibrary.revision, selection: importedSchemeSelection, englishInput: importedSchemeEnglish)
        if let data = try? JSONEncoder().encode(choice) { UserDefaults.standard.set(data, forKey: "imported-rime-choice-v1") }
    }
    /// Explicitly choosing a native T9 schema starts on nine keys. Later layout
    /// preferences can switch its matching full-pinyin sibling back to QWERTY.
    private func preferNativeImportedLayout(_ selection: RimeSchemeSelection) {
        guard importedSchemeStore.keyboardLayouts(for: selection)?.nineKeySchemaID == selection.schemaID else { return }
        preferences.ordinaryLayout = .nineKey; customLayoutSnapshot = nil
        preferences.overriddenCustomLayoutRevision = CustomLayoutStore().load().revision
        preferencesStore.save(preferences)
    }
    private func refreshPluginMenu() {
        chordPluginOn = officialPlugins?.isEnabled(legacyID: "chord") == true
        let library = config.assistantLibrary
        // A preset deleted in the app while it is open closes with it.
        if let open = selectedPlugin, open.isPreset, !library.presets.contains(where: { $0.entryID == open.rawValue }) {
            cancelRequest(); buffer.invalidateResult(); selectedPlugin = nil; panelOpen = false
        }
        allPlugins = KeyboardPlugin.all(in: library)
        enabledShortcutPlugins = Set(allPlugins.filter { pluginAuthorization($0.gateID) != nil })
        toolButton.symbol(selectedPlugin?.symbol ?? KeyboardEntry.buffer.symbol, label: L("工具：\(selectedPlugin?.title ?? KeyboardEntry.buffer.title)", "Tool: \(selectedPlugin?.title ?? KeyboardEntry.buffer.title)"))
        refreshMoreMenu()
    }
    private func selectPlugin(_ plugin: KeyboardPlugin?) {
        if let plugin, pluginAuthorization(plugin.gateID) == nil {
            status.text = L("请在 \(ProductBrand.name) App 的“插件 → 缓冲区 → 官方插件”里重新添加。", "Add it again in \(ProductBrand.name): Plugins → Buffer → Official plugins.")
            return
        }
        closeClipboard(); cancelBufferImport(); pendingPaste = nil
        cancelRequest(); buffer.invalidateResult(); selectedPlugin = plugin
        if bufferEnabled { rememberTool(plugin) }
        if plugin != .translate { speaker.stop() }
        status.text = plugin?.isAI == true ? aiReadinessHint() ?? "" : ""
        refreshPluginMenu(); sourceChanged(); render()
    }
    private func aiReadinessHint() -> String? {
        if !canRunAI { return L("AI 插件需要在系统设置中为 \(ProductBrand.name) 开启“完全访问”", "AI plugins need Full Access for \(ProductBrand.name) in Settings") }
        guard config.provider == nil else { return nil }
        // A keyboard may not open its app, so this says where to go instead of offering a button.
        if !ServiceFeature.isEnabled() || config.serviceNote.signedIn {
            return L("还没有可用的 AI 服务：打开 \(ProductBrand.name) App，在“设置 → AI 服务”里添加", "No AI service yet: in the \(ProductBrand.name) app, add one under Settings → AI services")
        }
        return L("登录后就能用：打开 \(ProductBrand.name) App，在首页点“登录或注册”；也可以在“设置 → AI 服务”里用自己的服务",
                 "Sign in to use this: open the \(ProductBrand.name) app and tap Sign in or register on Home, or add your own service under Settings → AI services")
    }
    private var usesBuiltInAI: Bool { config.provider?.id == BuiltInAI.providerID }
    private var showsChinese: Bool { L("zh", "en") == "zh" }
    /// The service and the model behind it on one line, for the panel; the user's own provider names its model itself.
    private func providerLine(_ provider: ProviderConfiguration) -> String {
        guard provider.id == BuiltInAI.providerID else { return "\(provider.name) · \(provider.model)" }
        return "\(provider.name) · \(ServiceText.modelNotice(config.serviceNote.shownModel, chinese: showsChinese))"
    }
    // MARK: Settings panel
    private func isCurrentClipboard(_ id: UUID) -> Bool {
        guard let current = clipboardPresentation, current.id == id else { return false }
        return onscreen && currentDocument == current.target
            && DocumentIdentity.read(textDocumentProxy) == current.target && selectedPlugin == current.plugin
    }
    private func openClipboard() { openBrowser(inbox: false) }
    private func openInbox() { openBrowser(inbox: true) }
    /// The clipboard history or 信箱, over the keys.
    private func openBrowser(inbox: Bool) {
        // If it is the other one that is open, it closes as by the user's own hand.
        if let open = clipboardPresentation, open.showsInbox != inbox { closeClipboard(restoringAuto: true); panelOpen = false }
        guard onscreen, clipboardPresentation == nil, !hasComposition, pendingPaste == nil, hostImportTask == nil,
              let target = currentDocument, DocumentIdentity.read(textDocumentProxy) == target else { return }
        dismissAIConsent(); surface.cancel(); cancelDeletes(); insertButton.cancelPress(); cancelRequest()
        // 信箱 opens on what was received, whichever page it was left on.
        if inbox { mailboxPage = .inbox }
        let presentation = ClipboardPresentation(target: target, revision: buffer.sourceRevision, plugin: selectedPlugin,
            wasAutoSuspended: autoSuspended, fullAccess: canReadClipboard, autoDelay: defaultDelay, showsInbox: inbox)
        collapseCandidates(); stopDefaultAutoSend(); autoSuspended = true
        keyboardSettingsOpen = false
        clipboardPresentation = presentation; clipboardMessage = ""
        if inbox {
            inboxView.onOther = { [weak self] id in self?.selectInboxText(id, presentation: presentation.id, other: true) }
            inboxView.onKeep = { [weak self] id in
                guard let self, self.isCurrentClipboard(presentation.id), let item = self.devices.items.first(where: { $0.id == id }) else { return }
                guard let text = self.devices.inbox.text(item) else { self.clipboardMessage = L("这条读不出来。", "This one cannot be read."); self.render(); return }
                self.keepAsNote(text)
            }
            inboxView.bufferOn = { [weak self] in self?.bufferEnabled == true }
            inboxView.onSelect = { [weak self] id in self?.selectInboxText(id, presentation: presentation.id) }
            inboxView.onDelete = { [weak self] id in self?.deleteInboxText(id, presentation: presentation.id) }
            // The app may have taken texts in, or deleted some, since the keyboard came up.
            devices.reload(); panelOpen = true; seeInbox(); render()
            devices.refresh()
            return
        }
        clipboardEntries = clipboardStore.load()
        clipboardView.collect.onPaste = { [weak self] providers in
            guard let self, self.isCurrentClipboard(presentation.id) else { return }
            self.pasteIntoBuffer(itemProviders: providers, collectOnly: true)
        }
        clipboardView.collect.onNeedsAccess = { [weak self] in
            guard let self, self.isCurrentClipboard(presentation.id) else { return }
            self.clipboardMessage = L("收录当前文字需要开启“完全访问”；已保存的本地历史仍可使用。", "Collecting current text needs Full Access. Saved local history remains available.")
            self.render()
        }
        clipboardView.onSelect = { [weak self] id in self?.selectClipboard(id, presentation: presentation.id) }
        clipboardView.onOther = { [weak self] id in self?.selectClipboard(id, presentation: presentation.id, other: true) }
        clipboardView.onKeep = { [weak self] id in
            guard let self, self.isCurrentClipboard(presentation.id), let entry = self.clipboardEntries.first(where: { $0.id == id }) else { return }
            self.keepAsNote(entry.text)
        }
        clipboardView.bufferOn = { [weak self] in self?.bufferEnabled == true }
        notesView.bufferOn = { [weak self] in self?.bufferEnabled == true }
        notesView.onSelect = { [weak self] id in self?.selectNote(id, presentation: presentation.id) }
        notesView.onOther = { [weak self] id in self?.selectNote(id, presentation: presentation.id, other: true) }
        notesView.onEdit = { [weak self] id in self?.editNote(id, presentation: presentation.id) }
        notesView.onDelete = { [weak self] id in self?.deleteNote(id, presentation: presentation.id) }
        notesView.onSave = { [weak self] in guard let self, self.isCurrentClipboard(presentation.id) else { return }; self.saveBufferAsNote() }
        if capsulePage == .notes { notes = noteStore.items() }
        clipboardView.onDelete = { [weak self] id in self?.deleteClipboard(id, presentation: presentation.id) }
        clipboardView.onClear = { [weak self] in self?.clearClipboard(presentation: presentation.id) }
        panelOpen = true; render()
    }
    private func closeClipboard(restoringAuto: Bool = false) {
        // Only an unchanged, explicit dismissal may resume the previous mode.
        // Existing text stays idle; a later ordinary edit may start a fresh clock.
        if restoringAuto, let current = clipboardPresentation, current.mayResumeAuto,
           isCurrentClipboard(current.id), buffer.sourceRevision == current.revision,
           canReadClipboard == current.fullAccess, defaultDelay == current.autoDelay, autoSuspended {
            stopDefaultAutoSend(); autoSuspended = current.wasAutoSuspended
            autoAwaitingOrdinaryEdit = true
        }
        clipboardPresentation = nil; clipboardEntries = []; clipboardMessage = ""; clipboardView.redact()
        notes = []; notesView.redact()
        freshTexts = []; inboxView.redact(); dropFetched()
        if pendingPaste?.collectOnly == true { pendingPaste = nil }
    }
    /// A tap on a text of 胶囊 or 信箱 follows the Buffer's switch: into the Buffer while it is on, straight
    /// into the app while it is off. `other` is the item's menu asking for the one a tap would not do.
    private func selectClipboard(_ id: UUID, presentation: UUID, other: Bool = false) {
        guard isCurrentClipboard(presentation), pendingPaste == nil,
              let entry = clipboardEntries.first(where: { $0.id == id }) else { return }
        take(entry.text, intoBuffer: bufferEnabled != other)
    }
    @discardableResult private func take(_ text: String, intoBuffer: Bool) -> Bool {
        guard intoBuffer else { return insertIntoApp(text) }
        guard text.utf8.count <= Self.maximumBufferBytes else {
            clipboardMessage = L("这段有 \(text.count) 字，缓冲区放不下。", "This text has \(text.count) characters, more than the Buffer holds.")
            render(); return false
        }
        if !bufferEnabled { switchBuffer() }
        guard bufferEnabled else { return false }
        return addToBuffer(text)
    }
    /// The user's own tap on a text, with the Buffer off: it goes into the app once, as typed text does.
    /// The panel stays, for the next one.
    private func insertIntoApp(_ text: String) -> Bool {
        guard onscreen, !hasComposition, let target = currentDocument, DocumentIdentity.read(textDocumentProxy) == target else { return false }
        guard delivery.insert(text, target: target) else {
            clipboardMessage = L("没能上屏，请重试", "Could not insert; try again"); render(); return false
        }
        surface.feedback.send(.press); clipboardMessage = ""
        UIAccessibility.post(notification: .announcement, argument: L("已上屏", "Inserted"))
        render(); return true
    }
    private static let maximumBufferBytes = 16 * 1024
    /// Adds a text the user picked at the cursor. Only they insert it into the app.
    @discardableResult private func addToBuffer(_ text: String) -> Bool {
        guard buffer.source.utf8.count + text.utf8.count <= Self.maximumBufferBytes else {
            clipboardMessage = L("缓冲区已满，请先插入或清空", "Buffer is full. Insert or clear it first."); render(); return false
        }
        cancelRequest(); stopDefaultAutoSend(); autoSuspended = true
        buffer.insert(text); buffer.invalidateResult()
        closeClipboard(); panelOpen = false
        status.text = L("已加入缓冲区，确认后再上屏", "Added to Buffer. Insert when ready."); render()
        return true
    }
    // MARK: 胶囊 › 笔记
    private func selectNote(_ id: UUID, presentation: UUID, other: Bool = false) {
        guard isCurrentClipboard(presentation), pendingPaste == nil else { return }
        guard let note = noteStore.note(id) else {
            notes = noteStore.items(); clipboardMessage = L("这条读不出来。", "This one cannot be read."); render(); return
        }
        take(note.text, intoBuffer: bufferEnabled != other)
    }
    private func deleteNote(_ id: UUID, presentation: UUID) {
        guard isCurrentClipboard(presentation) else { return }
        do { try noteStore.remove(id); clipboardMessage = ""; if editingNote == id { editingNote = nil } }
        catch { clipboardMessage = L("删除未完成，请重试", "Could not delete; try again") }
        notes = noteStore.items(); render()
    }
    /// A note is edited where everything is typed on this keyboard: in the Buffer. Saving the Buffer's
    /// text then writes the note back. The Buffer must be empty first, so that nothing in it is lost.
    private func editNote(_ id: UUID, presentation: UUID) {
        guard isCurrentClipboard(presentation), pendingPaste == nil else { return }
        guard let note = noteStore.note(id) else {
            notes = noteStore.items(); clipboardMessage = L("这条读不出来。", "This one cannot be read."); render(); return
        }
        guard buffer.source.isEmpty, !buffer.generating else {
            clipboardMessage = L("缓冲区里有文字，先上屏或清空再编辑。", "The Buffer has text. Insert or clear it first."); render(); return
        }
        if !bufferEnabled { switchBuffer() }
        guard bufferEnabled else { return }
        // Plain text is edited plainly; the tool is the user's again next time.
        if let tool = selectedPlugin { selectPlugin(nil); rememberTool(tool) }
        guard selectedPlugin == nil, addToBuffer(note.text) else { return }
        editingNote = id
        status.text = L("改好后按住“缓冲区”，选“存回笔记”", "When done, hold Buffer and choose Save back to note"); render()
    }
    private var noteSaveTitle: String { editingNote == nil ? L("存当前缓冲区文字", "Keep the Buffer's text") : L("存回笔记", "Save back to note") }
    /// Keeps what is in the Buffer: as a new note, or back into the one being edited, which also ends the editing.
    private func saveBufferAsNote() {
        let text = buffer.source
        guard !text.isEmpty else { return }
        if let id = editingNote {
            do {
                let old = noteStore.note(id)
                try noteStore.update(id, text: text, title: old?.title ?? "")
                editingNote = nil; cancelRequest(); buffer = .init(); sourceChanged()
                noteSaved(L("已存回笔记", "Saved back to the note"))
            } catch CapsuleNoteStore.Failure.missing { editingNote = nil; keepAsNote(text) }
            catch { noteFailed(error) }
            return
        }
        keepAsNote(text)
    }
    private func keepAsNote(_ text: String) {
        do { try noteStore.add(text); noteSaved(L("已存进胶囊", "Kept in Capsule")) } catch { noteFailed(error) }
    }
    private func noteSaved(_ message: String) {
        surface.feedback.send(.press); clipboardMessage = ""
        if clipboardPresentation != nil { notes = noteStore.items() }
        status.text = message; UIAccessibility.post(notification: .announcement, argument: message); render()
    }
    private func noteFailed(_ error: Error) {
        let message: String
        switch error as? CapsuleNoteStore.Failure {
        case .full: message = L("笔记满了（\(CapsuleNoteStore.maximumNotes) 条），删掉一些再存。", "Notes are full (\(CapsuleNoteStore.maximumNotes)). Delete some first.")
        case .invalidText: message = L("这段太长或是空的，存不进笔记。", "This text is too long or empty to keep.")
        default: message = hasFullAccess ? L("没能存下，请重试", "Could not keep it; try again") : L("存笔记需要开启“完全访问”。", "Keeping notes needs Full Access.")
        }
        if clipboardPresentation != nil { clipboardMessage = message } else { status.text = message }
        render()
    }
    private func deleteClipboard(_ id: UUID, presentation: UUID) {
        guard isCurrentClipboard(presentation), pendingPaste == nil else { return }
        do { clipboardEntries = try clipboardStore.remove(id); clipboardMessage = "" }
        catch { clipboardMessage = L("删除未完成，请重试", "Could not delete; try again") }
        render()
    }
    private func clearClipboard(presentation: UUID) {
        guard isCurrentClipboard(presentation), pendingPaste == nil else { return }
        do { try clipboardStore.clear(); clipboardEntries = []; clipboardMessage = "" }
        catch { clipboardMessage = L("清空未完成，请重试", "Could not clear; try again") }
        render()
    }
    // MARK: Text from and to the user's other devices
    /// Asks for what is waiting, once the keyboard is up and can be typed on.
    private func openDevices() {
        devicesOpening?.cancel()
        let work = DispatchWorkItem { [weak self] in
            guard let self, self.onscreen else { return }
            self.devicesOpening = nil
            self.devices.open(isAllowed: self.offersDevices && self.canUseDevices)
        }
        devicesOpening = work
        DispatchQueue.main.asyncAfter(deadline: .now() + 0.4, execute: work)
    }
    private func devicesChanged() {
        guard onscreen else { return }
        seeInbox(); renderShortcuts(); refreshMoreMenu(); refreshPlane(); renderPanel()
    }
    private func seeInbox() {
        guard clipboardPresentation?.showsInbox == true, mailboxPage == .inbox else { return }
        freshTexts.formUnion(devices.markSeen(isAllowed: canUseDevices))
    }
    private func selectInboxText(_ id: String, presentation: UUID, other: Bool = false) {
        guard isCurrentClipboard(presentation), let item = devices.items.first(where: { $0.id == id }) else { return }
        guard let text = devices.inbox.text(item) else {
            devices.reload()
            clipboardMessage = devices.items.contains(item) ? L("这条读不出来。", "This one cannot be read.") : L("这条已经删除了。", "This one has been deleted.")
            render(); return
        }
        let intoBuffer = bufferEnabled != other
        guard !intoBuffer || text.utf8.count <= Self.maximumBufferBytes else {
            clipboardMessage = L("这段有 \(text.count) 字，缓冲区放不下。可以在 App 的“插件 → 信箱”里打开，复制全文。",
                                 "This text has \(text.count) characters, more than the Buffer holds. Open it in the app under Plugins → Inbox to copy it.")
            render(); return
        }
        // Taken, it is no longer new.
        if take(text, intoBuffer: intoBuffer), freshTexts.remove(id) != nil { renderPanel() }
    }
    private func deleteInboxText(_ id: String, presentation: UUID) {
        guard isCurrentClipboard(presentation) else { return }
        clipboardMessage = devices.delete(id) ? "" : L("删除未完成，请重试", "Could not delete; try again")
        render()
    }
    private var mailboxRibbon: [RibbonItem] {
        [.init(id: MailboxPage.inbox.rawValue, title: L("收件", "Received"), symbol: "tray.full"),
         .init(id: MailboxPage.computers.rawValue, title: L("电脑", "Computers"), symbol: DevicePlatform.macos.symbol)]
    }
    private func renderInbox(_ browser: ClipboardPresentation) {
        panel.setRibbon(mailboxRibbon, selected: mailboxPage.rawValue)
        guard mailboxPage == .inbox else {
            panel.show(title: L("电脑", "Computers"), sections: computerSections()); return
        }
        inboxView.update(devices.items, in: devices.inbox, fresh: freshTexts, canDelete: canUseDevices, note: inboxNote, empty: emptyInboxNote)
        let height = max(110, panel.bounds.height - 56)
        panel.show(title: L("收件", "Received"), sections: [
            PanelSection(title: "", custom: inboxView, customHeight: height, customKey: "\(browser.id)|\(height)")
        ])
    }
    /// 信箱 › 电脑: where the plane key sends, or else why it cannot.
    private func computerSections() -> [PanelSection] {
        let title = ""
        switch computerSending {
        case .hidden: return [PanelSection(title: title, note: DeviceLinkText.signInFirst(chinese: showsChinese))]
        case .blocked(_, let full): return [PanelSection(title: title, note: full)]
        case .ready(let computers):
            guard !computers.isEmpty else { return [PanelSection(title: title, note: L("正在读取设备…", "Loading devices…"))] }
            let direct = computers.count == 1 ? computers[0] : computers.first { $0.id == devices.lastComputer }
            // A computer that is no longer paired takes its list with it.
            fetched = fetched.filter { entry in computers.contains { $0.id == entry.key } }
            computersView.bufferOn = { [weak self] in self?.bufferEnabled == true }
            computersView.onSend = { [weak self] computer in
                guard let self else { return }
                // With the Buffer off there is nothing to send yet: it opens, for the text to be written.
                guard self.bufferEnabled else { self.closePanel(); self.switchBuffer(); return }
                guard !self.textForComputer.isEmpty else {
                    self.status.text = L("缓冲区里还没有要发的文字", "Nothing in the Buffer to send yet"); self.view.setNeedsLayout(); return
                }
                self.sendToComputer(computer)
            }
            computersView.onFetch = { [weak self] computer in self?.fetchClipboard(of: computer) }
            computersView.onSelect = { [weak self] id in self?.selectFetched(id) }
            computersView.onOther = { [weak self] id in self?.selectFetched(id, other: true) }
            computersView.onKeep = { [weak self] id in guard let self, let text = self.fetchedText(id) else { return }; self.keepAsNote(text) }
            computersView.update(computers.map { .init(computer: $0, fetch: fetched[$0.id] ?? .idle, isDirect: $0 == direct) },
                                 canSend: !devices.isSending, canFetch: true, note: clipboardMessage)
            let height = max(110, panel.bounds.height - 56)
            return [PanelSection(title: title, custom: computersView, customHeight: height, customKey: "computers|\(clipboardPresentation?.id.uuidString ?? "")|\(height)")]
        }
    }
    /// 取剪贴板, tapped: that computer is asked once for the text on its clipboard. Nothing else asks: not
    /// the page when it opens, not a timer, and not this again after a failure.
    private func fetchClipboard(of computer: KeyboardDevices.Computer) {
        guard onscreen, canUseDevices, clipboardPresentation?.showsInbox == true, mailboxPage == .computers, fetched[computer.id] != .waiting else { return }
        surface.feedback.send(.press)
        fetched[computer.id] = .waiting; clipboardMessage = ""
        let round = fetchRound, devices = devices, chinese = showsChinese
        render()
        Task { [weak self] in
            let result = await devices.clipboard(of: computer)
            // The page may be gone, and its list with it: then the answer is dropped.
            guard let self, self.fetchRound == round, self.fetched[computer.id] == .waiting else { return }
            self.fetched[computer.id] = .init(result, chinese: chinese)
            self.render()
        }
    }
    private func dropFetched() {
        fetched = [:]; fetchRound += 1; computersView.redact()
    }
    private func fetchedText(_ id: DeviceComputersPanel.TextID) -> String? {
        guard clipboardPresentation?.showsInbox == true, mailboxPage == .computers, case .texts(let texts) = fetched[id.computer], texts.indices.contains(id.index) else { return nil }
        return texts[id.index].text
    }
    /// A text a computer gave is taken like any other: into the Buffer while it is on, into the app while it is off.
    private func selectFetched(_ id: DeviceComputersPanel.TextID, other: Bool = false) {
        guard let text = fetchedText(id) else { return }
        take(text, intoBuffer: bufferEnabled != other)
    }
    /// The keyboard asks the service when it comes up and when 信箱 opens, and never by itself after that.
    private func deviceNote(_ problem: DeviceLinkProblem) -> String {
        if case .service(let error) = problem { return DeviceLinkText.service(error, retries: false, chinese: showsChinese) }
        return DeviceLinkText.problem(problem, chinese: showsChinese)
    }
    private var inboxNote: String {
        if !clipboardMessage.isEmpty { return clipboardMessage }
        if devices.inbox.isFull(devices.items) { return L("信箱满了。删掉一些才能继续收。", "The inbox is full. Delete some to receive more.") }
        if !canUseDevices { return L("没开“完全访问”，这里只有 App 已经收下的文字。", "Without Full Access, this shows only what the app has already received.") }
        if let problem = devices.state.problem { return deviceNote(problem) }
        return ""
    }
    private var emptyInboxNote: String {
        if !offersDevices { return DeviceLinkText.signInFirst(chinese: showsChinese) }
        if !canUseDevices {
            return L("键盘要有“完全访问”才能收取文字。可以在系统设置里为 \(ProductBrand.name) 开启，也可以打开 App，在“插件 → 信箱”里收取。",
                     "The keyboard needs Full Access to fetch text. Turn it on for \(ProductBrand.name) in Settings, or open the app and look under Plugins → Inbox.")
        }
        if let problem = devices.state.problem { return deviceNote(problem) }
        if devices.state.isLoaded, devices.computers.isEmpty { return pairFirstNote }
        return L("还没有收到文字。在电脑的缓冲区里点“发送到手机”，文字就会出现在这里。", "Nothing yet. Choose Send to phone in your computer's Buffer, and the text appears here.")
    }
    private var pairFirstNote: String {
        L("还没有配对电脑。打开 \(ProductBrand.name) App，在“我的 → 我的设备”里扫码配对。", "No computer is paired yet. Open the \(ProductBrand.name) app and pair one under Me → My devices.")
    }
    private var computerSending: ComputerSending {
        guard offersDevices else { return .hidden }
        func blocked(_ short: String, _ full: String? = nil) -> ComputerSending { .blocked(short: short, full: full ?? short) }
        guard canUseDevices else {
            return blocked(L("需要完全访问", "Needs Full Access"),
                           L("键盘要有“完全访问”才能联网发送。可以在系统设置里为 \(ProductBrand.name) 开启。", "The keyboard needs Full Access to send. Turn it on for \(ProductBrand.name) in Settings."))
        }
        let state = devices.state
        // That takes a moment when the keyboard comes up. The plane key must not do one thing now and another then.
        guard state.isLoaded else { return devices.couldSend ? .ready([]) : blocked(L("正在读取设备…", "Loading devices…")) }
        guard state.isSignedIn else { return blocked(DeviceLinkText.service(.signedOut, chinese: showsChinese)) }
        guard state.canSend else { return blocked(DeviceLinkText.membersOnly(chinese: showsChinese)) }
        guard !devices.computers.isEmpty else {
            if let problem = state.problem, problem == .storage || problem == .newerData { return blocked(DeviceLinkText.problem(problem, chinese: showsChinese)) }
            return blocked(L("先在 App 里配对电脑", "Pair a computer in the app first"), pairFirstNote)
        }
        return .ready(devices.computers)
    }
    /// All that Return held down would insert.
    private var textForComputer: String {
        guard bufferEnabled, !buffer.generating else { return "" }
        return (needsPluginResult ? buffer.pluginPending : buffer.pending).joined()
    }
    /// Sends all of the Buffer to one of the user's computers, where it waits to be confirmed. The
    /// Buffer lets go of it only once it has been handed over.
    private func sendToComputer(_ computer: KeyboardDevices.Computer) {
        guard onscreen, !devices.isSending else { return }
        surface.cancel(); settle(); cancelDeletes(); insertButton.cancelPress()
        let text = textForComputer, isAnswer = needsPluginResult
        guard !text.isEmpty else { render(); return }
        let title = isAnswer && selectedPlugin?.isAI == true ? L("AI 生成", "AI-generated") : ""
        closeClipboard(); panelOpen = false
        // Nothing of it may go into the app by itself meanwhile.
        let wasSuspended = autoSuspended
        stopDefaultAutoSend(); autoSuspended = true
        surface.feedback.send(.press); render()
        let slow = Task { [weak self] in
            try await Task.sleep(nanoseconds: 1_000_000_000)
            // The answer may have come while this waited for its turn.
            guard !Task.isCancelled, let self, self.onscreen else { return }
            self.status.text = L("正在发送到“\(computer.name)”…", "Sending to “\(computer.name)”…"); self.view.setNeedsLayout()
        }
        devices.send(text, title: title, to: computer) { [weak self] outcome, message in
            slow.cancel()
            guard let self, self.onscreen else { return }
            if self.autoSuspended { self.autoSuspended = wasSuspended; self.autoAwaitingOrdinaryEdit = true }
            // Not if the user has gone on writing.
            if outcome != .refused, self.textForComputer == text {
                if isAnswer { self.buffer.consumePlugin(all: true) } else { self.buffer.consumed(all: true) }
                self.surface.feedback.send(.commit)
            }
            // The Buffer stays open, since one sentence for the computer is often followed by another.
            if outcome == .sent { self.status.text = ""; self.showSent(message) } else { self.status.text = message }
            self.render()
        }
    }
    /// Opens the panel for a plugin (nil for Buffer), turning the Buffer on first.
    private func openSettings(for plugin: KeyboardPlugin?) {
        guard onscreen else { return }
        dismissAIConsent()
        closeClipboard(restoringAuto: plugin == selectedPlugin)
        surface.cancel(); settle(); cancelDeletes(); insertButton.cancelPress(); collapseCandidates()
        keyboardSettingsOpen = false
        if !bufferEnabled { stopDefaultAutoSend(); autoSuspended = false; liveTyping.reset(); bufferEnabled = true }
        if plugin != selectedPlugin { selectPlugin(plugin) }
        // Only if the plugin opened: a prompt says why when it did not.
        guard plugin == selectedPlugin else { render(); return }
        panelOpen = true; bufferSettingsPage = "tool"; render()
    }
    /// The keyboard's own settings: what the gear menu held. Plain typing stays plain underneath.
    private func openKeyboardSettings() {
        guard onscreen else { return }
        if panelOpen { closePanel() }
        surface.cancel(); settle(); cancelDeletes(); insertButton.cancelPress(); collapseCandidates(); breakAssociationChain()
        guard !hasComposition else { return }
        refreshMoreMenu()
        panelOpen = true; keyboardSettingsOpen = true; render()
    }
    /// Puts the panel away: the keys are back, and the Buffer is as it was.
    private func closePanel() {
        closeClipboard(restoringAuto: true); dismissAIConsent(); panelOpen = false
        render()
    }
    private func turnRibbon(to id: String) {
        guard panelOpen else { return }
        if let browser = clipboardPresentation {
            if browser.showsInbox {
                guard let page = MailboxPage(rawValue: id) else { return }
                // Leaving 电脑 forgets what the computers gave.
                if page != mailboxPage { dropFetched() }
                mailboxPage = page; clipboardMessage = ""; seeInbox()
            } else {
                guard let page = CapsulePage(rawValue: id) else { return }
                capsulePage = page; clipboardMessage = ""
                if page == .notes { notes = noteStore.items() }
            }
        } else if keyboardSettingsOpen { keyboardSettingsPage = id } else { bufferSettingsPage = id }
        render()
    }
    /// A page of keyboard settings, from the same entries as the menu: a submenu is a titled row of
    /// choices, and loose entries share one row.
    private func keyboardSettingsSections(_ page: KeyboardSettingsPage) -> [PanelSection] {
        func section(_ title: String, _ actions: [UIAction]) -> PanelSection {
            // What a menu shows under an entry, such as why it cannot be chosen.
            let notes = actions.compactMap { action in action.subtitle.map { "\(action.title)：\($0)" } }
            let items = actions.enumerated().map { index, action in
                PanelItem(id: "\(index)", title: action.title, selected: action.state == .on,
                          role: oneShotSettingActions.contains(ObjectIdentifier(action)) ? .action : .choice,
                          enabled: !action.attributes.contains(.disabled))
            }
            return PanelSection(title: title, note: notes.isEmpty ? nil : notes.joined(separator: "\n"), items: items) { [weak self] id in
                guard let self, let index = Int(id), actions.indices.contains(index) else { return }
                let action = actions[index], closes = self.closingSettingActions.contains(ObjectIdentifier(action))
                if closes { self.closePanel() }
                action.performWithSender(nil, target: nil)
                self.refreshMoreMenu(); self.renderPanel()
            }
        }
        var sections: [PanelSection] = [], loose: [UIAction] = []
        for element in page.elements {
            // The page's own name is already above it.
            if let menu = element as? UIMenu { sections.append(section(menu.title == page.item.title ? "" : menu.title, menu.children.compactMap { $0 as? UIAction })) }
            else if let action = element as? UIAction { loose.append(action) }
        }
        if !loose.isEmpty { sections.append(section(sections.isEmpty ? "" : L("其他", "More"), loose)) }
        return sections
    }
    private func renderPanel() {
        panel.isHidden = !panelOpen
        guard panelOpen else { return }
        view.bringSubviewToFront(panel)
        if let clipboard = clipboardPresentation {
            guard isCurrentClipboard(clipboard.id) else { closeClipboard(); panelOpen = false; panel.isHidden = true; return }
            if clipboard.showsInbox { renderInbox(clipboard); return }
            if canReadClipboard != clipboard.fullAccess { clipboardPresentation?.mayResumeAuto = false }
            clipboardView.update(clipboardEntries, fullAccess: canReadClipboard, enabled: pendingPaste == nil)
            panel.setRibbon([.init(id: CapsulePage.clipboard.rawValue, title: L("剪贴板", "Clipboard"), symbol: "doc.on.clipboard"),
                             .init(id: CapsulePage.notes.rawValue, title: L("笔记", "Notes"), symbol: "note.text")], selected: capsulePage.rawValue)
            if capsulePage == .notes {
                let canSave = !buffer.source.isEmpty && bufferEnabled
                notesView.update(notes, saveTitle: canSave || notes.isEmpty ? noteSaveTitle : nil, saveEnabled: canSave, empty: L("还没有笔记", "No notes yet"))
                panel.show(title: L("笔记", "Notes"), sections: [
                    PanelSection(title: "", note: clipboardMessage.isEmpty ? nil : clipboardMessage,
                        custom: notesView, customHeight: max(110, min(260, panel.bounds.height - (clipboardMessage.isEmpty ? 56 : 92))),
                        customKey: "notes\(panel.bounds.height)" + clipboard.id.uuidString)
                ])
                return
            }
            panel.show(title: L("剪贴板", "Clipboard"), sections: [
                PanelSection(title: "", note: clipboardMessage.isEmpty ? nil : clipboardMessage,
                    custom: clipboardView, customHeight: max(110, min(260, panel.bounds.height - (clipboardMessage.isEmpty ? 56 : 92))),
                    customKey: "\(panel.bounds.height)" + clipboard.id.uuidString + clipboardEntries.map { $0.id.uuidString }.joined() + "\(pendingPaste != nil)|\(canReadClipboard)")
            ])
            return
        }
        if let pending = pendingAIConsent {
            panel.setRibbon([], selected: nil)
            panel.show(title: L("发送到 AI 服务", "Send to AI service"), sections: [
                PanelSection(title: pending.provider.name,
                    note: pending.provider.consentIdentity + "\n\n" + L("仅发送当前缓冲区原文，不读取宿主全文。接收方的数据政策适用。", "Only the current Buffer text will be sent. Host documents are not read. The recipient's data policy applies."),
                    items: [PanelItem(id: "cancel", title: L("取消", "Cancel"), symbol: "xmark"),
                            PanelItem(id: "agree", title: L("同意并发送", "Agree and send"), symbol: "paperplane")],
                    customKey: pending.id.uuidString, pinned: true) { [weak self] id in
                    self?.resolveAIConsent(pending.id, agreed: id == "agree")
                }
            ])
            return
        }
        if keyboardSettingsOpen {
            if !keyboardSettingsPages.contains(where: { $0.item.id == keyboardSettingsPage }) { keyboardSettingsPage = keyboardSettingsPages.first?.item.id ?? "" }
            guard let page = keyboardSettingsPages.first(where: { $0.item.id == keyboardSettingsPage }) else { panelOpen = false; panel.isHidden = true; return }
            panel.setRibbon(keyboardSettingsPages.map(\.item), selected: page.item.id)
            panel.show(title: page.item.title, sections: keyboardSettingsSections(page))
            return
        }
        // The Buffer's settings: its tool now, every plugin, and the pets.
        let tool = selectedPlugin?.title ?? KeyboardEntry.buffer.title
        let pages = [RibbonItem(id: "tool", title: tool, symbol: "slider.horizontal.3"),
                     RibbonItem(id: "plugins", title: L("插件", "Plugins"), symbol: "square.grid.2x2"),
                     RibbonItem(id: "pets", title: L("宠物与配色", "Pet & colors"), symbol: "pawprint")]
        let page = pages.first { $0.id == bufferSettingsPage } ?? pages[0]
        panel.setRibbon(pages, selected: page.id)
        panel.show(title: page.id == "tool" ? L("\(tool) 设置", "\(tool) settings") : page.title, sections: panelSections(page.id))
    }
    private func panelSections(_ page: String) -> [PanelSection] {
        var sections: [PanelSection] = []
        if page == "plugins" {
            let plugins = [PanelItem(id: "default", title: KeyboardEntry.buffer.title, symbol: "square.stack.3d.up", selected: selectedPlugin == nil)]
                + allPlugins.map { PanelItem(id: $0.rawValue, title: $0.title, symbol: $0.symbol, selected: selectedPlugin == $0) }
            return [PanelSection(title: "", items: plugins) { [weak self] id in self?.selectPlugin(self?.allPlugins.first { $0.rawValue == id }) }]
        }
        if page == "pets" { return [petSection()] }
        switch selectedPlugin?.rawValue {
        case nil:
            let delays = [0.0, 1, 2, 3, 5].map { PanelItem(id: "\($0)", title: $0 == 0 ? L("关闭", "Off") : "\(Int($0)) s", selected: defaultDelay == $0) }
            sections.append(PanelSection(title: L("自动上屏", "Automatic insertion"), note: L("停止输入达到所选时长后，自动插入最前面的一块。", "Inserts the first block after you pause for the chosen time."), items: delays) { [weak self] id in
                self?.setDefaultDelay(Double(id) ?? 0); self?.render()
            })
        case KeyboardPlugin.translate.rawValue:
            refreshLanguageRows()
            sections.append(PanelSection(title: L("Apple 本地翻译", "Apple on-device translation"),
                                         note: L("使用本机 Apple 语言包。AI 服务用于快问、润色、作诗和字符画。", "Uses Apple's on-device language packs. Your AI service powers Q&A, polish, poems and text art."), custom: languageRow, customHeight: 102,
                                         customKey: "\(preferences.sourceLanguage)>\(preferences.targetLanguage)|\(languages.count)"))
            speakRow.toggle.setOn(preferences.speakTranslation, animated: false)
            sections.append(PanelSection(title: L("朗读", "Read aloud"), note: L("开启后，发送时朗读发出的块。不开启也可以点按输出块来听。", "When on, blocks are read as you send them. Tap an output block to hear it any time."),
                                         custom: speakRow, customHeight: 36, customKey: "\(preferences.speakTranslation)"))
        case KeyboardPlugin.art.rawValue:
            let art = preferences.art
            func change(_ edit: @escaping (inout TextArtOptions, String) -> Void) -> (String) -> Void {
                { [weak self] id in guard let self else { return }; edit(&self.preferences.art, id); self.preferencesStore.save(self.preferences); self.render() }
            }
            sections.append(PanelSection(title: L("画法", "Style"), note: L("每行固定同样多的字符，逐行发送不散架。彩色方块在任何应用里都等宽；任意字符可用汉字、符号、emoji，全角字符对得最齐。", "Every row has the same number of characters, so rows sent one by one keep the frame. Colour blocks are equal width everywhere; any characters allows Chinese, symbols and emoji, and full-width ones line up best."),
                                         items: TextArtStyle.allCases.map { PanelItem(id: $0.rawValue, title: $0.title, selected: art.style == $0) }, action: change { value, id in value.style = TextArtStyle(rawValue: id) ?? .blocks }))
            sections.append(PanelSection(title: L("画框（宽 × 高）", "Frame (width × height)"), items: TextArtOptions.sizes.map { PanelItem(id: "\($0)", title: "\($0) × \($0)", selected: art.width == $0 && art.height == $0) },
                                         action: change { value, id in let size = Int(id) ?? 10; value.width = size; value.height = size }))
        case KeyboardPlugin.poem.rawValue:
            let options = preferences.poem, library = config.poemLibrary
            func change(_ edit: @escaping (inout PoemOptions, String) -> Void) -> (String) -> Void {
                { [weak self] id in guard let self else { return }; edit(&self.preferences.poem, id); self.preferencesStore.save(self.preferences); self.render() }
            }
            sections.append(PanelSection(title: L("模式", "Mode"), items: PoemMode.allCases.map { PanelItem(id: $0.rawValue, title: $0.title, selected: options.mode == $0) }, action: change { value, id in value.mode = PoemMode(rawValue: id) ?? .improvise }))
            sections.append(PanelSection(title: L("每句字数", "Characters per line"), items: PoemLineLength.allCases.map { PanelItem(id: "\($0.rawValue)", title: $0.title, selected: options.lineLength == $0) }, action: change { value, id in value.lineLength = Int(id).flatMap(PoemLineLength.init(rawValue:)) ?? .free }))
            sections.append(PanelSection(title: L("句式", "Pattern"), items: library.allPatterns.map { PanelItem(id: $0.id, title: $0.name, selected: options.patternID == $0.id) }, action: change { value, id in value.patternID = id }))
            sections.append(PanelSection(title: L("词卡", "Word cards"), note: library.cards.isEmpty ? L("在 \(ProductBrand.name) App 的“AI 作诗”中添加词卡。", "Add word cards under AI Poem in the \(ProductBrand.name) app.") : nil,
                                         items: library.cards.map { PanelItem(id: $0.id.uuidString, title: $0.name, selected: options.cardIDs.contains($0.id)) }, action: change { value, id in
                guard let card = UUID(uuidString: id) else { return }
                if value.cardIDs.contains(card) { value.cardIDs.removeAll { $0 == card } } else { value.cardIDs.append(card) }
            }))
        default:
            sections.append(PanelSection(title: L("AI 服务", "AI service"), note: config.provider.map(providerLine) ?? aiReadinessHint(), items: []) { _ in })
        }
        if selectedPlugin?.isAI == true {
            sections.append(PanelSection(title: L("思考深度", "Thinking depth"),
                                         note: L("越低越快。模型仍然想得太久时选“关闭”；服务不支持的写法会自动跳过。", "Lower is faster. If the model still thinks too long, choose Off; settings a service doesn't support are skipped automatically."),
                                         items: AIThinking.allCases.map { PanelItem(id: $0.rawValue, title: $0.title, selected: preferences.thinking == $0) }) { [weak self] id in
                guard let self, let level = AIThinking(rawValue: id) else { return }
                self.preferences.thinking = level; self.preferencesStore.save(self.preferences); self.render()
            })
        }
        sections.append(PanelSection(title: L("缓冲区", "Buffer"), items: [
            PanelItem(id: "source", title: L("插入原文", "Insert source"), role: .action, enabled: !buffer.source.isEmpty && !buffer.generating),
            PanelItem(id: "note", title: editingNote == nil ? TakenTextMenu.keepTitle : L("存回笔记", "Save back to note"), symbol: "square.and.arrow.down", role: .action, enabled: !buffer.source.isEmpty && !buffer.generating),
            PanelItem(id: "clear", title: L("清空缓冲区", "Clear Buffer"), role: .destructive, enabled: !buffer.source.isEmpty || !buffer.pluginPending.isEmpty),
        ]) { [weak self] id in
            guard let self else { return }
            if id == "source" { self.deliverSource() }
            else if id == "note" { self.saveBufferAsNote() }
            else { self.surface.cancel(); self.cancelRequest(); self.engine.clear(); self.snapshot = .init(); self.buffer = .init(); self.status.text = ""; self.render() }
        })
        return sections
    }
    private func petSection() -> PanelSection {
        let skin = preferences.resolvedTheme
        let rotation = StatusSkin.rotation(preferences.statusSkinRotation)
        return PanelSection(title: "",
                                     note: L("轻点宠物，在选中的主题间轮换，键盘配色同步改变（当前：\(skin.title)）。动画宠物来自 Google Noto Animated Emoji（CC BY 4.0）。",
                                             "Tap the pet to rotate through themes and keyboard colors (now: \(skin.title)). Animated pets: Google Noto Animated Emoji (CC BY 4.0)."),
                                     items: StatusSkin.themes.map { PanelItem(id: $0.rawValue, title: $0.title, selected: rotation.contains($0)) }) { [weak self] id in
            guard let self, let chosen = StatusSkin(rawValue: id) else { return }
            var next = StatusSkin.rotation(self.preferences.statusSkinRotation)
            if next.contains(chosen) { if next.count > 1 { next.removeAll { $0 == chosen } } } else { next.append(chosen) }
            self.preferences.statusSkinRotation = StatusSkin.themes.filter(next.contains).map(\.rawValue)
            // Removing the current theme selects the first remaining one; adding a pet selects it.
            if !next.contains(self.preferences.resolvedTheme) || !rotation.contains(chosen) {
                self.selectKeyboardTheme(next.contains(chosen) ? chosen : next[0])
            } else { self.preferencesStore.save(self.preferences); self.render() }
        }
    }
    private var languageChoices: [Locale.Language] {
        languages.isEmpty ? [Locale.Language(identifier: "zh-Hans"), Locale.Language(identifier: "en")] : languages
    }
    private func configureLanguageRows() {
        speakRow.label.text = L("发送时朗读", "Read when sending")
        speakRow.toggle.accessibilityIdentifier = "keyboard.panel.speak"
        speakRow.toggle.addAction(UIAction { [weak self] _ in
            guard let self else { return }
            self.surface.feedback.send(.press)
            self.preferences.speakTranslation = self.speakRow.toggle.isOn; self.preferencesStore.save(self.preferences); self.shareTranslationChoice()
            if !self.preferences.speakTranslation { self.speaker.stop() }
            self.render()
        }, for: .valueChanged)
        for (drum, isSource) in [(languageRow.source, true), (languageRow.target, false)] {
            drum.onTick = { [weak self] in self?.surface.feedback.send(.selection, combination: UUID().uuidString) }
            drum.onChange = { [weak self] index in
                guard let self, self.languageChoices.indices.contains(index) else { return }
                let id = self.languageChoices[index].minimalIdentifier
                if isSource { self.preferences.sourceLanguage = id } else { self.preferences.targetLanguage = id }
                self.languageChanged()
            }
        }
        languageRow.swap.addAction(UIAction { [weak self] _ in
            self?.surface.feedback.send(.press); self?.swapLanguages()
        }, for: .touchUpInside)
    }
    private func refreshLanguageRows() {
        let values = languageChoices
        let names = values.map { Locale.current.localizedString(forIdentifier: $0.minimalIdentifier) ?? $0.minimalIdentifier }
        // The system lists Chinese as zh and zh-TW; what is stored may say zh-Hans and zh-Hant.
        let identifiers = values.map { TranslationChoice.language($0.minimalIdentifier) }
        func index(_ id: String) -> Int { identifiers.firstIndex(of: TranslationChoice.language(id)) ?? 0 }
        languageRow.source.set(items: names, selected: index(preferences.sourceLanguage))
        languageRow.target.set(items: names, selected: index(preferences.targetLanguage))
    }
    private func languageChanged() {
        preferencesStore.save(preferences); shareTranslationChoice(); cancelRequest(); buffer.invalidateResult(); sourceChanged(); render()
    }
    /// The last choice taken over from the app, or told to it. Settings sync runs in the app only.
    private var appliedTranslationChoice: UUID? {
        get { UserDefaults.standard.string(forKey: "translation-choice-applied-v1").flatMap(UUID.init) }
        set { UserDefaults.standard.set(newValue?.uuidString, forKey: "translation-choice-applied-v1") }
    }
    private func exchangeTranslationChoice() {
        let applied = appliedTranslationChoice
        let next = TranslationChoiceStore().exchange(with: &preferences, applied: applied, canWrite: hasFullAccess)
        if next != applied { appliedTranslationChoice = next }
    }
    /// The user has just chosen here: that stands, whatever sync brought meanwhile.
    private func shareTranslationChoice() {
        #if KEYBOARD_LAYOUT_TESTS
        if developmentPreferencesAreIsolated { return }
        #endif
        guard hasFullAccess, let revision = try? TranslationChoiceStore().save(TranslationChoice(preferences)) else { return }
        appliedTranslationChoice = revision
    }
    private func sourceChanged(ordinaryEdit: Bool = false) {
        if ordinaryEdit { autoAwaitingOrdinaryEdit = false }
        guard realtime, bufferEnabled, onscreen, snapshot.preedit.isEmpty, !buffer.source.isEmpty else { return }
        run(appleTranslation, delay: 400_000_000)
    }
    private func pluginAuthorization(_ legacyID: String) -> String? {
        guard let store = officialPlugins, store.isEnabled(legacyID: legacyID),
              let entry = store.entry(legacyID: legacyID) else { return nil }
        return store.state(entry.id)?.installationID
    }
    private func run(_ plugin: any BufferPlugin, delay: UInt64) {
        guard let authorization = pluginAuthorization(plugin.descriptor.id) else { return }
        cancelRequest(); resultPluginAuthorization = authorization; status.text = ""
        let revision = buffer.sourceRevision, id = buffer.begin()
        let networkPlugin = plugin.descriptor.id.hasPrefix("ai.")
        var options = ["source": preferences.sourceLanguage, "target": preferences.targetLanguage]
        // Translation works clause by clause so its output comes back as matching blocks.
        if plugin === appleTranslation { options["blocks"] = DefaultBlockSegmenter.segments(from: buffer.source).joined(separator: AppleTranslationPlugin.blockSeparator) }
        let request = BufferPluginRequest(source: buffer.source, revision: revision, options: options)
        runner.submit(plugin: plugin, request: request, delayNanoseconds: delay, preview: { [weak self] text in
            guard let self, self.onscreen else { return }
            guard self.pluginAuthorization(plugin.descriptor.id) == authorization else { self.cancelRequest(); self.render(); return }
            if networkPlugin && !self.hasFullAccess { self.cancelRequest(); self.render(); return }; self.buffer.receive(text, id: id); self.renderBuffer(); self.resize()
        }, completion: { [weak self] result in
            guard let self, self.onscreen, self.buffer.sourceRevision == revision, self.buffer.generation == id else { return }
            guard self.pluginAuthorization(plugin.descriptor.id) == authorization else { self.cancelRequest(); self.render(); return }
            if networkPlugin && !self.hasFullAccess { self.cancelRequest(); self.render(); return }
            switch result {
            case .success(let output):
                guard output.revision == revision else { return }; self.buffer.finish(output.text, id: id, blocks: output.blocks)
            case .failure(let error):
                self.buffer.cancel(); self.reveal.stop(); self.caption.stop(); self.revealGeneration = nil; self.lastRunFailed = true; self.status.text = (error as? LocalizedError)?.errorDescription ?? L("请求未完成，原文已保留", "Request failed; source preserved")
            }
            self.metrics.sampleMemory(); self.metrics.save(); self.render()
        })
        render()
    }
    private func runSelectedPlugin() {
        guard let plugin = selectedPlugin else { return }
        if plugin == .translate { settle(); if !buffer.source.isEmpty { run(appleTranslation, delay: 0) }; render(); return }
        generate(plugin)
    }
    private func generate(_ plugin: KeyboardPlugin) {
        defer { render() }
        surface.cancel(); settle()
        guard onscreen, bufferEnabled, selectedPlugin == plugin, plugin.isAI,
              let authorization = pluginAuthorization(plugin.gateID),
              let target = currentDocument, target == DocumentIdentity.read(textDocumentProxy) else { return }
        if let hint = aiReadinessHint() { status.text = hint; return }
        guard !buffer.source.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty, let provider = config.provider else {
            status.text = L("先在输入行写下内容", "Write something in the input line first"); return
        }
        let instruction: String
        do {
            if let own = plugin.presetInstruction { instruction = own }
            else {
                guard let store = officialPlugins, let entry = store.entry(legacyID: plugin.gateID) else { throw OfficialPluginStateError.unavailable }
                let content = try store.package(entry.id).instruction()
                switch plugin {
                case .poem: instruction = content + "\n" + (try PoemPrompt.instruction(source: buffer.source, options: preferences.poem, library: config.poemLibrary))
                case .art: instruction = content + "\n" + TextArt.instruction(options: preferences.art)
                default: instruction = content
                }
            }
        } catch let error as PoemError { status.text = error.message; return }
        catch { status.text = error.localizedDescription; return }
        let identity = provider.consentIdentity
        guard !provider.needsConsent || config.consents.contains(identity) || consentThisSession.contains(identity) else {
            // Keyboard extensions cannot present UIAlertController on newer iOS.
            // Keep consent inside the existing key-area panel without resizing the host.
            dismissAIConsent()
            pendingAIConsent = PendingAIConsent(provider: provider, plugin: plugin, authorization: authorization,
                                                revision: buffer.sourceRevision, target: target)
            collapseCandidates(); panelOpen = true; return
        }
        #if KEYBOARD_LAYOUT_TESTS
        if let developmentAuthorizedAIRequest {
            developmentAuthorizedAIRequest(buffer.source, provider, plugin); return
        }
        #endif
        do {
            // The built-in AI has no key: it is asked as the signed-in account.
            let key = usesBuiltInAI ? "" : try secrets.read(provider.id)
            guard usesBuiltInAI || !key.isEmpty else { status.text = L("请在 App 中保存 API Key", "Save your API Key in the app"); return }
            cancelRequest(); buffer.invalidateResult(); status.text = ""
            // Text art is forced onto its grid, one row per block, so rows sent one by one keep the frame.
            let art = preferences.art
            let shape: ((String) -> [String])? = plugin == .art ? { reply in
                let rows = TextArt.normalize(reply, options: art)
                return rows.enumerated().map { $0.offset == rows.count - 1 ? $0.element : $0.element + "\n" }
            } : nil
            if usesBuiltInAI {
                run(BuiltInAIPlugin(id: plugin.gateID, title: plugin.title, account: serviceAccount, provider: provider, consent: identity,
                                    instruction: instruction, thinking: preferences.thinking, shape: shape), delay: 0)
            } else {
                run(AITextPlugin(id: plugin.gateID, title: plugin.title, provider: provider, key: key, consent: identity, instruction: instruction,
                                 thinking: preferences.thinking, shape: shape), delay: 0)
            }
        } catch { status.text = (error as? CoreError)?.localizedDescription ?? L("无法读取 AI 配置", "Unable to read AI configuration") }
    }
    private func isCurrentConsent(_ pending: PendingAIConsent) -> Bool {
        onscreen && bufferEnabled && canRunAI && selectedPlugin == pending.plugin && config.provider == pending.provider
            && !hasComposition && engine.rawInput.isEmpty
            && buffer.sourceRevision == pending.revision && currentDocument == pending.target
            && DocumentIdentity.read(textDocumentProxy) == pending.target
            && pluginAuthorization(pending.plugin.gateID) == pending.authorization
    }
    private func dismissAIConsent() {
        guard pendingAIConsent != nil else { return }
        // Retired controls must reject a held touch even if the panel has already
        // opened another confirmation with the same provider and button labels.
        for chip in panel.chips {
            chip.cancelTracking(with: nil)
            var item = chip.item; item.enabled = false; chip.item = item
        }
        pendingAIConsent = nil; panelOpen = false
    }
    private func resolveAIConsent(_ id: UUID, agreed: Bool) {
        guard let pending = pendingAIConsent, pending.id == id else { return }
        let valid = isCurrentConsent(pending)
        dismissAIConsent()
        if agreed && valid {
            consentThisSession.insert(pending.provider.consentIdentity)
            generate(pending.plugin)
        } else { render() }
    }
    #if KEYBOARD_LAYOUT_TESTS
    func developmentClipboardHistory(root: URL) { clipboardStore = TextClipboardStore(root: root) }
    func developmentOpenClipboard() { openClipboard() }
    var developmentClipboardPanel: TextClipboardPanel? { clipboardPresentation?.showsInbox == false ? clipboardView : nil }
    func developmentCollectClipboard() {
        guard clipboardPresentation != nil, beginPaste(collectOnly: true) else { return }
        let text = developmentReadClipboard?() ?? ""
        pendingPaste?.text = text; applyPendingPaste()
    }
    func developmentSelectClipboard(_ id: UUID) {
        guard let presentation = clipboardPresentation else { return }; selectClipboard(id, presentation: presentation.id)
    }
    func developmentDevices(_ value: KeyboardDevices, signedIn: Bool = true, opened: Bool = true) {
        devices = value; offersDevices = signedIn; devices.onChange = { [weak self] in self?.devicesChanged() }
        if opened { devices.open(isAllowed: signedIn && canUseDevices) }
        render()
    }
    func developmentOpenInbox() { openInbox() }
    var developmentInboxPanel: DeviceInboxPanel? { clipboardPresentation?.showsInbox == true ? inboxView : nil }
    /// 信箱 › 电脑 while it lists computers.
    var developmentComputersPanel: DeviceComputersPanel? {
        clipboardPresentation?.showsInbox == true && mailboxPage == .computers && computersView.superview != nil ? computersView : nil
    }
    /// What the computers gave, as the controller holds it.
    var developmentFetched: [DeviceID: DeviceComputersPanel.Fetch] { fetched }
    func developmentSendToComputer(_ computer: KeyboardDevices.Computer) { sendToComputer(computer) }
    /// The plane key while it sends.
    var developmentSendKey: KeycapButton { sendButton }
    func developmentWaitForBufferImport() async { await hostImportTask?.value }
    func developmentResume() { resume() }
    var layoutViews: (buffer: UIView, candidates: CandidateStrip, keys: KeySurface, back: KeycapButton, bottom: UIStackView, source: SingleLineTextView, insert: InsertKeycapButton, globe: KeycapButton, result: SingleLineTextView, stop: KeycapButton) {
        (bufferPanel, candidateStrip, surface, backButton, bottom, source, insertButton, globe, result, stopButton)
    }
    var developmentHeightGap: (height: CGFloat, wordmark: String, wordmarkVisible: Bool, recoveryAttempts: Int, recoveryScheduled: Bool) {
        (gapPlaceholder.bounds.height, HeightGapPlaceholder.wordmark, gapPlaceholder.wordmarkVisible, gapRecoveryAttempts, gapRecovery != nil)
    }
    /// For fixtures that check other sizing behaviour against exact heights.
    func developmentSkipProvisionalHeightAnswer() { awaitingProvisionalHeight = false }
    func developmentType(_ text: String) { type(text) }
    func developmentResetPreferences(bundledData: @escaping (OfficialPluginCatalog.Entry) throws -> Data = OfficialPluginCatalog.bundledData) {
        developmentPreferencesAreIsolated = true
        if developmentPluginRoot == nil {
            let root = FileManager.default.temporaryDirectory.appendingPathComponent("Keyboard-Plugins-\(UUID())")
            developmentPluginRoot = root
            if let catalog = try? OfficialPluginCatalog.bundled() {
                officialPlugins = OfficialPluginStore(root: root, platform: "ios", hostVersion: "1.1.0", catalog: catalog, legacyProfile: true, bundledData: bundledData)
                try? officialPlugins?.bootstrap()
            }
        }
        config = .init(); preferences = .init(); engine.traditional = false; lastTool = nil; toolsExpanded = false
        capsulePage = .clipboard; editingNote = nil
        noteStore = CapsuleNoteStore(root: FileManager.default.temporaryDirectory.appendingPathComponent("Keyboard-Notes-\(UUID())"))
        importedSchemeSelection = nil; importedSchemeEnglish = false; importedSchemeLibrary = .init(); customLayoutSnapshot = nil
        refreshPluginMenu(); choose(.pinyin); render()
    }
    /// Mirrors the scheme menu: only isaac2026 changes the layout (to orthogonal); other schemes keep it.
    func developmentChoose(_ value: InputScheme) {
        importedSchemeSelection = nil; pick(value); render()
    }
    func developmentChooseImported(_ selection: RimeSchemeSelection, store: RimeSchemeStore? = nil) { if let store { importedSchemeStore = store }; importedSchemeSelection = selection; preferNativeImportedLayout(selection); choose(preferences.scheme); render() }
    var developmentImportedSelection: RimeSchemeSelection? { importedSchemeSelection }
    func developmentSetCustomLayout(_ layout: CustomKeyboardLayout?) {
        customLayoutSnapshot = layout.flatMap { try? $0.validated() }; render(); view.setNeedsLayout(); view.layoutIfNeeded()
    }
    func developmentOrdinaryAppearance(layout: OrdinaryKeyboardLayout, skin: KeyboardSkin = .system) {
        preferences.ordinaryLayout = layout; preferences.keyboardSkin = skin
        preferences.statusSkin = (skin == .system ? StatusSkin.apple : .rhino).rawValue
        choose(preferences.scheme); render(); view.layoutIfNeeded()
    }
    func developmentSwipeSymbols(_ enabled: Bool) {
        preferences.longPressSwipeSymbols = enabled; surface.longPressSwipeSymbols = enabled
        refreshMoreMenu(); view.layoutIfNeeded()
    }
    func developmentSelectNineKeySpelling(_ value: String) { selectNineKeySpelling(value) }
    var developmentStandardFunctions: [StandardKeyControl: UIView] { standardFunctions }
    func developmentChord(_ text: String) { type(text, chord: true) }
    var developmentHandPreview: ChordHandPreviewView { handPreview }
    var developmentBufferRibbon: PanelRibbon { bufferRibbon }
    var developmentSelectedPlugin: KeyboardPlugin? { selectedPlugin }
    var developmentRunKey: KeycapButton { runButton }
    var developmentBufferOn: Bool { bufferEnabled }
    /// The received texts that 信箱 marks as new while it shows.
    var developmentFreshTexts: Set<String> { freshTexts }
    /// 胶囊 › 笔记 while it shows.
    var developmentNotesPanel: CapsuleNotesPanel? { clipboardPresentation?.showsInbox == false && capsulePage == .notes ? notesView : nil }
    func developmentNotes(_ store: CapsuleNoteStore) { noteStore = store; notes = clipboardPresentation == nil ? [] : store.items() }
    var developmentEditingNote: UUID? { editingNote }
    func developmentSaveBufferAsNote() { saveBufferAsNote() }
    var developmentToolKey: KeycapButton { toolButton }
    var developmentToolsExpanded: Bool { toolsExpanded }
    var developmentEntries: KeyboardEntryBar { entries }
    var developmentSelectedEntry: KeyboardEntry { selectedEntry }
    /// The keyboard settings as a menu: the same entries the settings panel shows page by page.
    var developmentKeyboardMenu: UIMenu? { keyboardMenu }
    func developmentTurnRibbon(_ id: String) { turnRibbon(to: id) }
    var developmentLastTool: String? { lastTool }
    func developmentHostResigned() { hostResigned() }
    func developmentAIProvider(_ provider: ProviderConfiguration) {
        config.providers = [provider]; config.selectedProvider = provider.id; config.consents = []; render()
    }
    func developmentAssistantLibrary(_ library: AssistantLibrary) { config.assistantLibrary = library; refreshPluginMenu(); render(); view.layoutIfNeeded() }
    func developmentPreview(_ text: String) { if let id = buffer.generation { buffer.receive(text, id: id); render() } }
    /// Opens a plugin with sample text, optionally a finished output or a running request.
    func developmentPlugin(_ plugin: KeyboardPlugin?, source: String, output: String? = nil, blocks: [String]? = nil, generating: Bool = false) {
        resultPluginAuthorization = plugin.flatMap { pluginAuthorization($0.gateID) }
        cancelRequest(); buffer = .init(); bufferEnabled = true; selectedPlugin = plugin; panelOpen = false; breakAssociationChain()
        buffer.edit(source)
        if let output { let id = buffer.begin(); buffer.finish(output, id: id, blocks: blocks) }
        if generating { _ = buffer.begin() }
        status.text = ""; refreshPluginMenu(); render()
    }
    func developmentSkin(_ skin: StatusSkin) { preferences.statusSkin = skin.canonical.rawValue; render() }
    func developmentOpenSettings() { openSettings(for: selectedPlugin) }
    func developmentClosePanel() { closePanel() }
    func developmentClearAssociations() { breakAssociationChain(); render() }
    func developmentFinish(_ output: String) { if let id = buffer.generation { buffer.finish(output, id: id); render() } }
    var developmentPanel: KeyboardPanel? { panelOpen ? panel : nil }
    var developmentSpaceKey: SpaceCursorButton { spaceKey }
    func developmentWaitForDelivery() async {
        for _ in 0..<100 {
            guard delivery.hasPendingWrites else { return }
            await withCheckedContinuation { continuation in
                DispatchQueue.main.async { continuation.resume() }
            }
        }
    }
    var developmentAssociations: [String] { showingAssociations ? associations : [] }
    func developmentClearAssociationHistory() { applyAssociationReset(UUID()); render() }
    func developmentApplyAssociationReset(_ revision: UUID?) { applyAssociationReset(revision); render() }
    func developmentAssociationStore(_ store: AssociationHistoryStore) {
        associationStore = store; associationHistoryLoaded = false; associationHistoryChanges = 0; breakAssociationChain()
    }
    func developmentSaveAssociationHistory() { associationHistoryChanges = max(1, associationHistoryChanges); saveAssociationHistory() }
    var developmentStatus: String { status.text ?? "" }
    var developmentHoldBar: HoldProgressBar { holdBar }
    var developmentReturnHold: UILongPressGestureRecognizer { returnHold }
    func developmentReturnHeld() { sendEverythingFromReturnHold() }
    /// The send button held for its second.
    func developmentHoldInsertButton() { insertButton.onPressBegan?(); insertButton.onInsert?(.all) }
    func developmentImportHostText() { importHostText() }
    var developmentOffersHostText: Bool { offeredHostText != nil }
    func developmentReleaseEdgeTouchDelay() { releaseEdgeTouchDelay() }
    func developmentNumeric() { numbers.sendActions(for: .touchUpInside) }
    var developmentBufferCursor: Int { buffer.cursor }
    func developmentShift() { toggleShift() }
    func developmentLanguage() { toggleLanguage() }
    func developmentTapShift() { shiftButton.sendActions(for: .touchUpInside) }
    func developmentHoldShift() { lockCapitals() }
    var developmentShiftState: String { "\(shiftState)" }
    func developmentEnter() { enter() }
    func developmentSpace() { space() }
    func developmentBackspace() { backspace() }
    func developmentHostTextChanged() { hostTextChanged() }
    func developmentCaptureHostText() { captureHostText() }
    var developmentCapturePending: Bool { captureTimer != nil }
    func developmentAutoDelay(_ delay: Double, manualTicks: Bool = false) {
        developmentManualAutoTicks = manualTicks; setDefaultDelay(delay); render()
    }
    func developmentAutoTick() { tickDefaultBuffer() }
    var developmentTypingMetrics: BufferLiveTypingMetrics { liveTyping }
    var developmentTypingSession: TypingSessionTotals { session }
    func developmentRefreshTypingStats() { updateTypingStats() }
    func developmentAppendSignature() { appendTypingSignature() }
    func developmentShowTypingCard() { showTypingCard() }
    func developmentCloseTypingCard() { dismissTypingCard() }
    func developmentSaveTypingCard(store: TypingCardStore) { typingCardStore = store; saveTypingCard() }
    var developmentTypingCardPNG: Data? { typingCardPNG }
    var developmentDelete: RepeatKeycapButton { deleteButton }
    var developmentRaw: String { engine.rawInput }
    func developmentSetLayout(_ value: ChordLayout) { changeLayout(value) }
    /// The candidate matrix is off by default; tests of the expand key turn it on.
    func developmentSetCandidateMatrix(_ on: Bool) { preferences.candidateMatrix = on; if !on { expanded = false }; render(); view.setNeedsLayout() }
    func developmentBufferCursor(_ cursor: Int) { buffer.moveCursor(cursor - buffer.cursor); render() }
    var developmentBufferSource: (text: String, revision: UUID) { (buffer.source, buffer.sourceRevision) }
    func developmentContent(preedit: String = "", candidates: [String] = []) {
        snapshot = .init(preedit: preedit, candidates: candidates); render()
    }
    func developmentRevokePlugin(_ plugin: KeyboardPlugin) throws {
        guard let store = officialPlugins, let entry = store.entry(legacyID: plugin.rawValue) else { throw OfficialPluginStateError.unavailable }
        try store.setEnabled(false, id: entry.id)
        try store.setEnabled(true, id: entry.id)
    }
    /// Switched off in the app, and left off.
    func developmentDisablePlugin(_ plugin: KeyboardPlugin) throws {
        guard let store = officialPlugins, let entry = store.entry(legacyID: plugin.rawValue) else { throw OfficialPluginStateError.unavailable }
        try store.setEnabled(false, id: entry.id)
        refreshPluginMenu(); render()
    }
    func developmentBuffer(_ text: String?, plugin: Bool = false, output: String? = nil, generating: Bool = false) {
        resultPluginAuthorization = plugin ? pluginAuthorization(KeyboardPlugin.translate.rawValue) : nil
        buffer = .init(); bufferEnabled = text != nil; selectedPlugin = plugin ? .translate : nil
        if let text { buffer.edit(text) }
        if let output { let id = buffer.begin(); buffer.finish(output, id: id) }
        if generating { _ = buffer.begin() }
        refreshPluginMenu(); render()
    }
    #endif
    #if DEBUG
    /// Hosted rendering test only; never called by an installed keyboard session.
    func developmentLayout(bufferText: String?, expanded: Bool, chord: Bool) -> (UIView, UIView, KeySurface) {
        loadViewIfNeeded(); preferences = .init(); pick(chord ? .chord : .pinyin)
        self.expanded = expanded; bufferEnabled = bufferText != nil
        if let bufferText {
            selectedPlugin = .translate; buffer.edit(bufferText); let id = buffer.begin(); buffer.finish("Hello, this is the translation preview.", id: id); refreshPluginMenu()
        }
        snapshot = .init(preedit: "nihao", candidates: ["你好", "您好", "你们好", "你好世界", "拟好", "倪皓"])
        render(); return (bufferPanel, candidateStrip, surface)
    }
    #endif

}

/// Our own buffer between a stream and the output line. Tokens come in bursts; the line reveals
/// them at an even pace that speeds up with the backlog (so it never lags far behind) and
/// follows the newest text smoothly, until the reader drags the line themselves.
@MainActor final class StreamReveal: NSObject {
    private weak var line: SingleLineTextView?
    private let settled: () -> Void
    private var target: [Character] = []
    private var shown: Double = 0
    private var finished = false
    private var link: CADisplayLink?
    private var last: CFTimeInterval = 0
    private(set) var following = true
    /// Readable pace for answers; quick catch-up otherwise.
    var readable = true
    /// True while characters are still being revealed.
    var isActive: Bool { link != nil }
    init(line: SingleLineTextView, settled: @escaping () -> Void) { self.line = line; self.settled = settled }
    /// A new stream: follow it. What is already shown stays, so a revised text continues from
    /// the part that still matches.
    func start() { link?.invalidate(); link = nil; following = true; finished = false; line?.scrollToStart() }
    func isBehind(_ text: String) -> Bool { Int(shown) < text.count }
    /// Empty line, nothing pending.
    func clear() { stop(); line?.text = "" }
    func stop() { link?.invalidate(); link = nil; target = []; shown = 0; finished = false }
    func feed(_ text: String, finished done: Bool) {
        let next = Array(text)
        if done {
            // The whole answer has arrived: no pacing, no gliding. Show it at once.
            link?.invalidate(); link = nil
            target = next; shown = Double(next.count); finished = true
            if let line, line.text != text { line.text = text }
            settled(); return
        }
        if !next.starts(with: target) { shown = min(shown, Double(zip(next, target).prefix { $0 == $1 }.count)) }
        target = next; finished = done
        guard link == nil else { return }
        guard Int(shown) < target.count else { if done { settled() }; return }
        last = CACurrentMediaTime()
        let link = CADisplayLink(target: self, selector: #selector(tick(_:))); link.add(to: .main, forMode: .common)
        self.link = link
    }
    @objc private func tick(_ link: CADisplayLink) {
        guard let line else { stop(); return }
        let now = link.timestamp, dt = min(0.1, max(0, now - last)); last = now
        let backlog = Double(target.count) - shown
        // Answers stream at a readable 25–90 characters a second, even when they arrive in one
        // burst; live translation still clears any backlog in ~0.45 s.
        let rate = readable ? min(90, max(25, backlog / 1.2)) : max(28, backlog / 0.45)
        shown = min(Double(target.count), shown + rate * dt)
        let text = String(target.prefix(Int(shown)))
        if line.text != text { line.text = text }
        if line.isTracking || line.isDragging { following = false }
        if following {
            line.layoutIfNeeded()
            // Ease towards the end of the text rather than jumping to it.
            let end = max(0, line.contentSize.width - line.bounds.width), gap = end - line.contentOffset.x
            if gap > 0.5 { line.contentOffset.x += max(0.5, gap * 0.2) }
        }
        guard Int(shown) >= target.count else { return }
        // Caught up: rest until more arrives, or hand over to the finished blocks.
        self.link?.invalidate(); self.link = nil
        if finished { settled() }
    }
}

/// The model's thinking as subtitles: the newest complete sentence, faded in and held long
/// enough to read. If thinking outpaces reading, older sentences are skipped — the caption is
/// never behind, and never delays the answer.
@MainActor final class ThinkingCaption {
    static let dwell: CFTimeInterval = 1.1
    private weak var line: SingleLineTextView?
    private var latest = "", shown = ""
    private var lastChange: CFTimeInterval = 0
    private var timer: Timer?
    init(line: SingleLineTextView) { self.line = line }
    var current: String { shown }
    func update(_ reasoning: String) {
        latest = Self.caption(reasoning)
        guard !latest.isEmpty else { return }
        if shown.isEmpty || CACurrentMediaTime() - lastChange >= Self.dwell { show() }
        guard timer == nil else { return }
        let timer = Timer(timeInterval: 0.2, repeats: true) { [weak self] _ in
            MainActor.assumeIsolated {
                guard let self, self.latest != self.shown, CACurrentMediaTime() - self.lastChange >= Self.dwell else { return }
                self.show()
            }
        }
        RunLoop.main.add(timer, forMode: .common); self.timer = timer
    }
    func stop() { timer?.invalidate(); timer = nil; latest = ""; shown = "" }
    private func show() {
        guard let line, latest != shown else { return }
        shown = latest; lastChange = CACurrentMediaTime()
        let fade = CATransition(); fade.type = .fade; fade.duration = 0.25
        line.layer.add(fade, forKey: "caption")
        line.text = shown; line.layoutIfNeeded()
        // A sentence wider than the line shows its newest words.
        line.contentOffset.x = max(0, line.contentSize.width - line.bounds.width)
    }
    /// The last finished sentence; before the first one finishes, a long enough unfinished tail.
    static func caption(_ text: String) -> String {
        let enders: Set<Character> = ["。", "！", "？", ".", "!", "?", "；", ";", "…"]
        var sentences: [String] = [], current = ""
        for c in text {
            current.append(c)
            if enders.contains(c) {
                let s = current.trimmingCharacters(in: .whitespaces); if s.count > 1 { sentences.append(s) }; current = ""
            }
        }
        let tail = current.trimmingCharacters(in: .whitespaces)
        if let last = sentences.last, tail.count < 24 { return String(last.suffix(80)) }
        return tail.count >= 10 ? String(tail.suffix(80)) : ""
    }
}

/// Branded fill for the part of the host's keyboard container that sits above the
/// content when the container stays taller than the height the keyboard asked for.
/// Its height is exactly that gap, so it is invisible once the heights agree, and it
/// stays invisible for gaps that close within a few frames.
final class HeightGapPlaceholder: UIView {
    /// The unified English product and architecture name; the view uses localized branding.
    static let wordmark = "XSIME"
    /// Provisional and lagging host frames last well under this; a gap that outlives it is real.
    static let revealDelay: TimeInterval = 0.15
    private(set) var gap: CGFloat = 0
    private(set) var revealed = false
    private var reveal: DispatchWorkItem?
    var onGapChange: ((CGFloat) -> Void)?
    var ink: UIColor = .label { didSet { label.textColor = ink.withAlphaComponent(0.3) } }
    var wordmarkVisible: Bool { revealed && bounds.height > 0 && !label.isHidden }
    private let label = UILabel()
    override init(frame: CGRect) {
        super.init(frame: frame)
        translatesAutoresizingMaskIntoConstraints = false
        clipsToBounds = true; isUserInteractionEnabled = false; alpha = 0
        isAccessibilityElement = false; accessibilityElementsHidden = true
        label.attributedText = NSAttributedString(string: ProductBrand.name, attributes: [.kern: 1.5])
        let base = UIFont.systemFont(ofSize: 17, weight: .semibold)
        label.font = base.fontDescriptor.withDesign(.rounded).map { UIFont(descriptor: $0, size: 17) } ?? base
        label.textColor = ink.withAlphaComponent(0.3)
        addSubview(label)
    }
    required init?(coder: NSCoder) { fatalError("init(coder:) is not supported") }
    override func layoutSubviews() {
        super.layoutSubviews()
        label.sizeToFit()
        label.center = CGPoint(x: bounds.midX, y: bounds.midY)
        // A sliver of gap shows only the fill, never a clipped word.
        label.isHidden = bounds.height < label.bounds.height + 8
        guard abs(bounds.height - gap) > 0.5 else { return }
        let appeared = gap <= 0.5 && bounds.height > 0.5
        gap = bounds.height
        if gap <= 0.5 {
            reveal?.cancel(); reveal = nil
            revealed = false; layer.removeAllAnimations(); alpha = 0
        } else if appeared {
            // Invisible at first: a gap that closes within a few frames is never seen.
            revealed = false; alpha = 0
            let work = DispatchWorkItem { [weak self] in
                guard let self, self.gap > 0.5 else { return }
                self.revealed = true
                UIView.animate(withDuration: 0.12) { self.alpha = 1 }
            }
            reveal = work
            DispatchQueue.main.asyncAfter(deadline: .now() + Self.revealDelay, execute: work)
        }
        onGapChange?(gap)
    }
}
