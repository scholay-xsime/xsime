#pragma once
#include <bitset>
#include <condition_variable>
#include <deque>
#include <functional>
#include <filesystem>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

#include "../core/control.hpp"
#include "../engine/rime_snapshot.hpp"
#include "model.hpp"
#include "buffer_placement.hpp"
#include "provider.hpp"
#include "reference_writer.hpp"
#include "official_plugins.hpp"
#include "metrics.hpp"
#include "buffer_metrics.hpp"
#include "buffer_auto_send.hpp"
#include "../../../../../Shared/InputHabits/rime_options.hpp"
#include "../plugin_core/stream_core.hpp"
namespace rimes::windows::workbench {
class UserLexiconService;
class LexiconReview;
class Runtime {
 public:
  std::function<std::vector<xsime::input::Switch>(const std::string&)> input_option_provider;
  std::function<bool(std::string*)> restart_broker;
  // Set before UI startup from the effective Broker engine configuration.
  std::filesystem::path log_directory, user_data_directory;
  std::shared_ptr<UserLexiconService> user_lexicon;
  std::shared_ptr<LexiconReview> lexicon_review;  // ends before anything it asks
  bool PluginEnabled(const std::string& id) { return !plugins_.Grant(id).empty(); }
  using APIGenerator = std::function<bool(const Settings&, const Generation&,
      const std::function<bool(const std::string&)>&, const std::function<bool()>&, std::string*)>;
  // What the plug-ins ask, for the others that ask a text AI.
  const APIGenerator& Generator() const { return generate_; }
  struct TranslationResources {
    std::function<bool()> ready;
    std::function<bool(const std::function<bool()>&, std::string*)> prepare;
  };
  // `certain`: whether "not ready" is an answer, or there was none.
  struct Readiness { bool ready = false; std::string message; bool certain = true; };
  using ReadinessProbe = std::function<Readiness(const Settings&, const std::function<bool()>&)>;
  explicit Runtime(APIGenerator generate = GenerateText, TranslationResources resources = {},
                   std::function<std::uint64_t()> clock = [] { return GetTickCount64(); },
                   std::function<std::uint32_t()> foreground = ForegroundProcess, ReadinessProbe readiness = {});
  static std::uint32_t ForegroundProcess() {
    DWORD process = 0; GetWindowThreadProcessId(GetForegroundWindow(), &process); return process;
  }
  ~Runtime();
  Target Register(std::uint32_t process, std::uint64_t session,
                  std::uint64_t context);
  void Remove(Target target);
  void Focus(Target target);
  bool Capturing(Target target);
  unsigned InputRoute(Target target);
  bool IsSendChord(const core::KeyEvent& key);
  int PluginCycleDirection(const core::KeyEvent& key);
  bool PluginShortcut(std::uint32_t foreground_process, unsigned key, unsigned modifiers);
  bool BeforeKey(Target target, const core::KeyEvent& key, bool composing);
  void Capture(Target target, engine::EngineSnapshot* snapshot,
               bool direct_input = false);
  // Called only on the owning engine connection. Validate the pending UI action
  // before touching Rime; callback must not re-enter Runtime.
  bool CompleteBufferTransition(Target target, std::uint64_t request,
      const std::function<bool(engine::EngineSnapshot*)>& settle);
  core::Json Control(const core::Json& message, std::uint32_t process);
  core::Json Snapshot();
  Target PlacementTarget();
  std::optional<BufferRect> PlacementCaret(Target target);
  void CancelOpeningPlacement();
  Settings Configuration();
  // What the account's service offers as its AI. Called when that is known; may
  // take as long as a look at the current connector, so never on the UI thread.
  void ServiceAiOffered(const std::optional<std::string>& offer);
  bool UseServiceAi();  // the user's choice; false when it is not offered
  // What can be asked, for a connector of the user's own.
  static Readiness ConnectorReadiness(const Settings&, const std::function<bool()>& cancelled);
  std::uint64_t ConfigurationRevision();
  void AppearanceChanged();
  void SetImportedSchema(std::string schema, std::string package = "imported");
  bool Configure(Settings value, const std::wstring& key, bool replace_key,
                 std::string* error, const std::map<std::string, std::wstring>& secrets = {});
  void Toggle(std::uint32_t foreground_process);
  void Bind(std::uint32_t foreground_process);
  // A settings window takes keyboard focus without closing the workbench or
  // invalidating a request frozen against the unchanged source/configuration.
  void PauseCapture();
  void ObserveForeground(std::uint32_t process);
  // Capsule borrows only this exact TSF lease. UI consumes a bounded queue on
  // its own thread; broker key handling never calls window code.
  bool BorrowPeripheral(std::uint32_t foreground_process);
  void ReleasePeripheral();
  void PeripheralPhysical(bool enabled);
  core::Json TakePeripheralInput();
  void PublishPeripheralCaret(const RECT& caret);
  bool SendPeripheral(const std::string& text);
  struct PeripheralPasteTicket {
    Target target;
    std::uint64_t focus_revision = 0;
    explicit operator bool() const { return static_cast<bool>(target); }
  };
  PeripheralPasteTicket PeripheralPasteTarget();
  bool CanPastePeripheral(PeripheralPasteTicket);
  void Close();
  void Protect();
  void DiscardBuffer();
  void Paste(std::string text);
  // Explicit peripheral review only stages text with no target or capture
  // authority. A later user bind must acquire a fresh TSF focus lease.
  bool StageExternal(std::string text, bool by_ai = false);
  void Send(bool all);
  bool ShortcutDown(std::uint32_t foreground_process);
  void ShortcutUp();
  void SetInsertion(std::size_t index);
  void ReturnToEdit();
  void SetAutoSend(unsigned seconds, bool close_after);
  unsigned TakeClipboardAction();
  core::Json PrepareCopy();
  bool ValidateCopy(const core::Json& ticket);
  bool CommitCopy(const core::Json& ticket, const std::function<bool()>& write);
  void PublishCaret(const RECT& caret);
  void Generate(bool translation);
  void SelectAIMode();
  void SelectTranslationMode();
  std::vector<PluginView> BufferPlugins();
  std::vector<PluginView> Instruments();  // buffer plug-ins with a window of their own
  bool SelectBufferPlugin(const std::string& id);
  bool SetTranslationLanguages(std::string source, std::string target);
  // The settings as they are stored; nothing while they cannot be read.
  std::optional<Settings> StoredSettings();
  // For a change that comes from elsewhere. It has to wait while the user is typing a word into
  // the Buffer, text is on its way out, or an answer is being written.
  enum class SettingsChange { kDone, kBusy, kRefused };
  SettingsChange ChangeSettings(const std::function<void(Settings&)>& change);
  bool CanChangeSettings();
  // What the Buffer would send to a phone: the finished result, or what was typed. Nothing while
  // there is none, or it is protected.
  struct OutgoingText { std::string text; bool by_ai = false; };
  std::optional<OutgoingText> TextForPhone();
  bool SetChatGPTInference(std::string model, std::string effort);
  bool SetClaudeInference(std::string model, std::string effort);
  bool SetPluginConnector(const std::string& plugin, const std::string& kind);
  bool SetReferenceStyle(const std::string& style);
  bool SetMorseSpeed(const std::string& speed);
  // Reference: where its key comes from and who finds the papers.
  std::function<std::string()> reference_key = LoadReferenceKey;
  PaperSearch reference_search = SearchPapers;
  bool SetStreamChoices(unsigned candidates, const std::string& pace);
  void SetTranslationSpeech(bool enabled);
  void RequestTranslationSpeech(std::uint64_t block);
  core::Json TakeTranslationSpeech();
  // Stop queued/in-flight automatic translation when changing the displayed
  // mode. Completed results remain in their plugin workspace; an issued
  // delivery blocks selection until acknowledged. Selection never sends text.
  void ReturnToInput();
  void Cancel();
  void Tick();
  void Stop();
  void SetNotify(std::function<void()> notify);
  bool Stopping();
  std::vector<PluginView> Plugins();
  bool ManagePlugin(const std::string& id, const std::string& action, std::string* error);
  std::string PluginStatus();
  std::shared_ptr<metrics::Service> Metrics() { return metrics_; }

 private:
  struct Entry {
    Target target;
    std::deque<core::Json> events;
  };
  std::mutex mutex_;
  std::condition_variable event_, api_event_;
  std::map<std::uint64_t, Entry> sessions_;
  Model model_;
  std::string imported_schema_;
  std::string imported_package_;
  Settings settings_;
  OfficialPluginStore plugins_;
  std::shared_ptr<metrics::Service> metrics_ = std::make_shared<metrics::Service>();
  std::uint64_t metrics_save_at_ = 0;
  std::string result_plugin_, result_grant_, plugin_status_;
  std::string result_connector_, result_connector_grant_;
  bool plugin_installing_ = false;
  std::jthread plugin_worker_;
  TranslationResources translation_resources_;
  std::jthread translation_worker_;
  bool translation_ready_ = false, translation_preparing_ = false;
  bool translation_pending_ = false;
  std::uint64_t translation_retry_at_ = 0;
  std::string translation_status_;
  void PrepareTranslationResources(); // mutex held; never changes Buffer content/status
  std::function<void()> notify_;
  bool stopping_ = false, settings_valid_ = true;
  std::jthread api_worker_;
  APIGenerator generate_;
  ReadinessProbe readiness_probe_;
  std::jthread readiness_worker_;
  bool readiness_running_ = false;
  struct CachedReadiness { Readiness value; std::uint64_t expires = 0; };
  std::map<std::string, CachedReadiness> readiness_cache_;
  bool EffectiveGenerationSettings(bool translation, Settings* effective);
  // 犀术AI, offered while nothing may change yet.
  struct ServiceAiWish { std::optional<std::string> offer; std::optional<bool> in_use; };
  std::optional<ServiceAiWish> service_ai_wish_;
  void ApplyServiceAiLocked();
  void AdoptLocked(Settings next);
  bool SettingsBusyLocked() const;
  Readiness GenerationReadinessLocked(bool translation);
  void RefreshReadinessLocked(bool translation);
  std::uint64_t generation_started_ = 0, generation_elapsed_second_ = 0;
  std::uint32_t last_external_process_ = 0;
  void ObserveAppSwitchLocked(std::uint32_t process);
  std::optional<std::pair<Settings, Generation>> api_job_;
  std::uint64_t pressed_at_ = 0, pending_since_ = 0, edited_at_ = 0;
  Target return_target_;
  Target peripheral_target_;
  std::uint64_t peripheral_delivery_ = 0;
  bool peripheral_physical_ = false;
  std::string peripheral_preedit_;
  core::Json peripheral_input_ = core::Json::array();
  void RevokePeripheral(); // mutex held
  std::uint64_t opening_revision_ = 0;
  std::uint64_t placement_revision_ = 0, opening_at_ = 0, opening_source_revision_ = 0;
  std::optional<BufferRect> opening_caret_;
  bool focus_follow_ = false, folded_ = false;
  std::optional<std::uint64_t> fold_at_;
  struct FocusRequest { Target target; std::uint64_t request, deadline; };
  std::optional<FocusRequest> focus_request_;
  Target foreground_suspended_{};
  std::uint64_t next_focus_request_ = 0;
  std::function<std::uint32_t()> foreground_;
  void FocusLocked(Target target);
  std::uint64_t peripheral_focus_revision_ = 1;
  bool return_held_ = false, return_sent_ = false, return_progress_ = false;
  unsigned return_key_ = 0;
  bool ai_mode_ = false;
  std::string ai_plugin_;
  std::string remembered_buffer_plugin_;
  struct SavedPluginResults {
    Model::Results results;
    std::string grant, connector, connector_grant;
    std::uint64_t configuration_revision = 0;
  };
  std::map<std::string, SavedPluginResults> saved_plugin_results_;
  void SwitchPluginResultsLocked(const std::string& id);
  std::uint64_t delivery_opening_revision_ = 0;
  void RememberBufferPluginLocked(const std::string& id);
  Target cycle_target_;
  std::bitset<256> cycle_held_;
  std::string SelectedBufferPluginLocked() const;
  std::vector<PluginView> BufferPluginsLocked();
  bool SaveChoiceLocked(Settings next);
  bool SelectBufferPluginLocked(const std::string& id);
  bool CycleBufferPluginLocked(int direction);
  unsigned clipboard_action_ = 0;
  Target clipboard_target_;
  std::uint32_t preedit_caret_ = 0;
  BufferAutoSendClock auto_clock_;
  BufferLiveMetrics live_metrics_;
  bool auto_countdown_active_ = false;
  std::uint64_t failed_translation_revision_ = 0;
  std::uint64_t translation_waiting_since_ = 0;
  bool translation_paused_ = false;
  std::function<std::uint64_t()> clock_;
  core::Json speech_request_;
  bool speech_after_delivery_ = false;
  RECT buffer_caret_{};
  void Changed();
  void DiscardBufferLocked();
  void CheckPluginAuthorization();
  std::optional<Delivery> SendAuthorized(bool all);
  void Queue(const std::optional<Delivery>& delivery);
  void CaptureChanged(bool follow_focus = false);
  void CaptureLocked(Target target, engine::EngineSnapshot* snapshot, bool direct_input);
  struct BufferTransition {
    Target target;
    std::uint64_t request, opening, revision, deadline;
    std::string preedit, plugin;
    bool close;
  };
  std::optional<BufferTransition> buffer_transition_;
  std::uint64_t next_transition_ = 0;
  bool QueueBufferTransitionLocked(bool close, const std::string& plugin = {});
  void ClearBufferTransitionLocked();
  void BindLocked(std::uint32_t foreground_process);
  // 意识流输入, see runtime_stream.cpp. All of it runs with the mutex held.
  struct StreamWorker { std::uint64_t request = 0; bool done = false; std::jthread thread; };
  struct StreamDelivery { std::uint64_t request = 0, segment = 0, generation = 0; bool all = false; };
  stream::Session stream_;
  std::list<StreamWorker> stream_workers_;  // at most two run, cancelled ones retire
  std::optional<StreamDelivery> stream_delivery_;
  Target stream_target_;
  std::string stream_held_, stream_identity_;
  bool stream_arrows_ = false;
  stream::Time StreamNow() const { return static_cast<stream::Time>(clock_()); }
  bool StreamSelected() const;
  std::string StreamConnectorPlugin() const;
  void ApplyStream(stream::Step step);
  void StartStream(const stream::Action& action);
  void SyncStream();
  void CheckStream();
  void TickStream();
  void StreamInsert(const std::string& text, bool direct);
  std::optional<bool> StreamKey(const core::KeyEvent& key, bool down, bool composing, bool send);
  std::optional<Delivery> SendStream(bool all);
  void StreamDelivered(std::uint64_t request, bool accepted);
  bool StreamDeliveryCurrent(std::uint64_t request) const;
  core::Json CopyStreamTicket() const;
  void ShowStream(core::Json* snapshot) const;
  void StartGeneration(bool translation, bool complete_sentence_only = false);
  void RunAPI();
  core::Json CopyTicketLocked();
};
}  // namespace rimes::windows::workbench
