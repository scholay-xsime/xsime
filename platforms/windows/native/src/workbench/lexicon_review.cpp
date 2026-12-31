#include "lexicon_review.hpp"

#include <objbase.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>
#include <stdexcept>

#include "../core/control.hpp"
#include "codex_cli.hpp"
#include "official_features.hpp"
#include "provider.hpp"
#include "runtime.hpp"

namespace rimes::windows::workbench {
using core::Json;
namespace {
constexpr char kPreferences[] = "preferences.json";
constexpr unsigned kQuietSeconds = 60;
std::string Suffix() {
  GUID id{};
  if (FAILED(CoCreateGuid(&id))) throw std::runtime_error("无法创建删除记录。");
  char text[5]{};
  std::snprintf(text, sizeof(text), "%04x", static_cast<unsigned>(id.Data2));
  return text;
}
LexiconPreferences ParsePreferences(const std::string& text) {
  LexiconPreferences value;
  const auto json = Json::parse(text);
  value.records_daily = json.value("records_daily", false);
  auto& s = value.scoring;
  s.enabled = json.value("scoring", false);
  s.model = json.value("model", s.model);
  s.batch_size = json.value("batch_size", s.batch_size);
  s.round_limit = json.value("round_limit", s.round_limit);
  s.exclude_digits = json.value("exclude_digits", true);
  s.exclude_latin = json.value("exclude_latin", true);
  s.exclude_long = json.value("exclude_long", true);
  s = s.Sanitized();
  return value;
}
}  // namespace

std::string LexiconAnswer(const std::string& text) {
  const auto json = Json::parse(text, nullptr, false);
  if (!json.is_object() || !json.contains("blocks") || !json["blocks"].is_array()) return text;
  std::string lines;
  for (const auto& block : json["blocks"])
    if (block.is_object() && block.contains("text") && block["text"].is_string())
      lines += block["text"].get<std::string>() + "\n";
  return lines;
}

LexiconHost ConnectLexicon(Runtime& runtime) {
  LexiconHost host;
  host.enabled = [&runtime] { return !runtime.Stopping() && runtime.PluginEnabled(official::kLexicon); };
  host.scoring_unavailable = [&runtime]() -> std::string {
    if (!runtime.PluginEnabled(official::kCodex)) return "请先在设置 > 插件中启用 ChatGPT。";
    try { (void)ResolveCodex(runtime.Configuration().codex_path); return {}; }
    catch (...) { return "没有找到 Codex CLI，请先在设置 > 连接器中配置。"; }
  };
  host.score = [&runtime](const std::string& prompt, const std::string& model, const std::function<bool()>& cancelled,
                          std::string* answer, std::string* error) {
    const auto stopped = [&] { return cancelled() || !runtime.PluginEnabled(official::kCodex); };
    auto config = runtime.Configuration();
    config.ai_connector = kCodexKind;
    Generation job;
    job.instruction = "Do exactly what the request below asks. Answer with the plain result lines only, without JSON or code marks.";
    job.source = prompt; job.model = model; job.effort = "low"; job.whole = true;
    job.snapshot = [&](const std::string& text) { *answer = text; return !stopped() && text.size() <= lexicon::kTransferLineLimit * 4; };
    return GenerateText(config, job, [&](const std::string& text) { *answer += text; return !stopped(); }, stopped, error);
  };
  return host;
}

LexiconReview::LexiconReview(std::shared_ptr<UserLexiconService> dictionaries, std::filesystem::path root, LexiconHost host)
    : dictionaries_(std::move(dictionaries)), root_(std::filesystem::absolute(root).lexically_normal()), host_(std::move(host)) {
  if (!host_.now) host_.now = [] {
    return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
  };
  if (!host_.idle_seconds) host_.idle_seconds = [] {
    LASTINPUTINFO last{sizeof(last), 0};
    return GetLastInputInfo(&last) ? static_cast<unsigned>((GetTickCount() - last.dwTime) / 1000U) : 0U;
  };
  try {
    if (const auto text = ReadFile(kPreferences, 64 * 1024)) preferences_ = ParsePreferences(*text);
  } catch (...) { preferences_ = {}; }  // damaged: both switches stay off
  daily_ = std::jthread([this](std::stop_token stop) {
    auto next = std::chrono::steady_clock::now() + std::chrono::seconds(lexicon::kFirstCheckDelaySeconds);
    while (!stop.stop_requested()) {
      {
        std::unique_lock lock(state_);
        wake_.wait_for(lock, stop, std::chrono::seconds(1), [] { return false; });
      }
      if (stop.stop_requested()) return;
      if (!Enabled()) { StopScoring(); continue; }
      if (std::chrono::steady_clock::now() < next || !Preferences().records_daily) continue;
      if (host_.idle_seconds() < kQuietSeconds) continue;
      auto wait = std::chrono::seconds(lexicon::kCheckIntervalSeconds);
      // A word being typed keeps its dictionary. Look again soon.
      try { (void)DailyCheck(); } catch (...) { wait = std::chrono::seconds(300); }
      next = std::chrono::steady_clock::now() + wait;
    }
  });
}
LexiconReview::~LexiconReview() {
  daily_.request_stop();
  scorer_.request_stop();
  wake_.notify_all();
}
LexiconPreferences LexiconReview::Preferences() const { std::lock_guard lock(state_); return preferences_; }
void LexiconReview::SetPreferences(const LexiconPreferences& value) {
  auto next = value;
  next.scoring = next.scoring.Sanitized();
  const auto& s = next.scoring;
  WritePrivateFile(Path(kPreferences), Json{{"records_daily", next.records_daily}, {"scoring", s.enabled}, {"model", s.model},
      {"batch_size", s.batch_size}, {"round_limit", s.round_limit}, {"exclude_digits", s.exclude_digits},
      {"exclude_latin", s.exclude_latin}, {"exclude_long", s.exclude_long}}.dump());
  std::lock_guard lock(state_);
  preferences_ = next;
}
std::string LexiconReview::Today() const {
  const auto time = static_cast<std::time_t>(host_.now());
  std::tm local{};
  if (localtime_s(&local, &time)) throw std::runtime_error("系统时间不可用。");
  return lexicon::DayString(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday);
}

std::filesystem::path LexiconReview::Path(const std::string& relative) const {
  auto path = root_;
  std::size_t start = 0;
  while (start <= relative.size()) {
    const auto end = (std::min)(relative.find('/', start), relative.size());
    const auto part = relative.substr(start, end - start);
    if (part.empty() || part == "." || part == ".." || part.find_first_of("\\:") != std::string::npos)
      throw std::runtime_error("学习词记录的路径无效。");
    path /= Wide(part);
    start = end + 1;
  }
  return path;
}
std::optional<std::string> LexiconReview::ReadFile(const std::string& relative, std::size_t limit) const {
  const auto path = Path(relative);
  if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) return std::nullopt;
  auto text = ReadPrivateFile(path);
  if (text.size() > limit) throw lexicon::Failure(lexicon::Error::FileTooLarge, relative);
  return text;
}
void LexiconReview::Write(const std::vector<lexicon::FileWrite>& files) const {
  if (GetFileAttributesW(root_.c_str()) == INVALID_FILE_ATTRIBUTES) std::filesystem::create_directories(root_);
  for (const auto& file : files) WritePrivateFile(Path(file.path), file.bytes);
}
std::vector<std::string> LexiconReview::List(const std::string& directory) const {
  std::vector<std::string> names;
  std::error_code error;
  const auto path = Path(directory);
  const auto attributes = GetFileAttributesW(path.c_str());
  if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT)) return names;
  for (std::filesystem::directory_iterator item(path, error), end; !error && item != end; item.increment(error)) {
    std::error_code ignored;
    if (item->is_regular_file(ignored)) names.push_back(Utf8(item->path().filename().wstring()));
  }
  return names;
}
lexicon::FileReader LexiconReview::Reader() const {
  return {[this](const std::string& path, std::size_t limit) -> std::optional<std::string> {
            try { return ReadFile(path, limit); } catch (...) { return std::nullopt; }
          },
          [this](const std::string& directory) { return List(directory); }};
}
bool LexiconReview::Has(UserLexiconKind kind) {
  for (const auto& status : dictionaries_->Status())
    if (status.kind == kind) return status.state == UserLexiconState::DatabasePresent;
  return false;
}

lexicon::Library LexiconReview::Load(UserLexiconKind kind) {
  std::lock_guard lock(files_);
  return lexicon::ReadLibrary(UserLexiconDictionary(kind), Reader());
}
lexicon::Capture LexiconReview::CaptureNow(UserLexiconKind kind) {
  std::lock_guard lock(files_);
  const std::string dictionary = UserLexiconDictionary(kind);
  const lexicon::Files names(dictionary);
  const auto day = Today();
  // Nothing was learned yet: librime has no dictionary to export.
  const auto text = Has(kind) ? dictionaries_->ExportText(kind) : std::string{};
  auto capture = lexicon::CaptureDay(dictionary, text, ReadFile(names.State(), lexicon::kStateLimit),
                                     ReadFile(names.Day(day), lexicon::kDayLimit), day, host_.now());
  Write(capture.writes);
  return capture;
}
lexicon::DeletionResult LexiconReview::Delete(UserLexiconKind kind, const std::vector<lexicon::Key>& keys) {
  std::lock_guard lock(files_);
  const std::string dictionary = UserLexiconDictionary(kind);
  const lexicon::Files names(dictionary);
  const auto before = dictionaries_->ExportText(kind);
  auto plan = lexicon::PlanDeletion(dictionary, keys, before, host_.now(), Suffix());
  for (int attempt = 0; attempt < 8 && GetFileAttributesW(Path(plan.backup.path).c_str()) != INVALID_FILE_ATTRIBUTES; ++attempt)
    plan = lexicon::PlanDeletion(dictionary, keys, before, host_.now(), Suffix());
  Write({plan.backup});  // nothing is deleted before the backup is on disk
  dictionaries_->ImportText(kind, plan.import_text);
  const auto result = lexicon::FinishDeletion(plan, dictionaries_->ExportText(kind), ReadFile(names.State(), lexicon::kStateLimit));
  Write(result.writes);
  for (const auto& old : lexicon::BackupsToRemove(List(names.Backups()))) {
    std::error_code ignored;
    std::filesystem::remove(Path(names.Backups() + "/" + old), ignored);
  }
  return result;
}
std::size_t LexiconReview::Undo(UserLexiconKind kind, const std::string& round) {
  std::lock_guard lock(files_);
  const std::string dictionary = UserLexiconDictionary(kind);
  const lexicon::Files names(dictionary);
  const auto plan = lexicon::PlanUndo(dictionary, round, ReadFile(names.Deletion(round), lexicon::kDayLimit));
  dictionaries_->ImportText(kind, plan.import_text);
  const auto result = lexicon::FinishUndo(plan, dictionaries_->ExportText(kind),
                                          ReadFile(names.State(), lexicon::kStateLimit), host_.now());
  Write(result.writes);
  return result.round.words.size();
}

unsigned LexiconReview::DailyCheck() {
  unsigned captured = 0;
  const auto today = Today();
  for (const auto& status : dictionaries_->Status()) {
    std::optional<lexicon::StateHeader> header;
    {
      std::lock_guard lock(files_);
      if (const auto state = ReadFile(lexicon::Files(UserLexiconDictionary(status.kind)).State(), lexicon::kStateLimit))
        header = lexicon::ParseStateHeader(std::string_view(*state).substr(0, 512));
    }
    if (!lexicon::CaptureDue(Enabled() && Preferences().records_daily, status.state != UserLexiconState::Unavailable,
                             status.state == UserLexiconState::DatabasePresent, header, today)) continue;
    (void)CaptureNow(status.kind);
    ++captured;
  }
  return captured;
}

bool LexiconReview::StartScoring(UserLexiconKind kind, std::vector<std::string> words) {
  const auto scoring = Preferences().scoring;
  if (!Enabled() || !scoring.enabled || words.empty() || !host_.score || !ScoringUnavailable().empty()) return false;
  std::jthread finished;
  std::lock_guard lock(state_);
  if (scoring_.running) return false;
  finished = std::move(scorer_);  // its work is over; joined after the lock
  const auto time = static_cast<std::time_t>(host_.now());
  std::tm local{};
  if (localtime_s(&local, &time)) return false;
  const std::string dictionary = UserLexiconDictionary(kind);
  lexicon::ScoringRound round(lexicon::ScoringRoundID({local.tm_year + 1900, local.tm_mon + 1, local.tm_mday,
                                                      local.tm_hour, local.tm_min, local.tm_sec}),
                              dictionary, std::move(words), scoring.model, scoring.batch_size);
  scoring_ = {true, kind, lexicon::text::ScoringProgress(round), scoring_.revision + 1};
  try {
    scorer_ = std::jthread([this, round, dictionary](std::stop_token stop) { Score(stop, round, dictionary); });
  } catch (...) { scoring_.running = false; return false; }
  return true;
}
void LexiconReview::Score(const std::stop_token& stop, lexicon::ScoringRound round, const std::string& dictionary) {
  const lexicon::Files names(dictionary);
  const auto cancelled = [&] { return stop.stop_requested() || !Enabled(); };
  while (round.State() == lexicon::ScoringRound::Status::Running) {
    { std::lock_guard lock(state_); scoring_.text = lexicon::text::ScoringProgress(round); ++scoring_.revision; }
    std::string answer, error;
    bool ok = false;
    try { ok = host_.score(round.Prompt(), round.Model(), cancelled, &answer, &error); } catch (...) { ok = false; }
    if (cancelled()) { round.Cancel(); break; }
    if (!ok) { round.Fail(error.empty() ? "ChatGPT 没有返回结果" : error); break; }
    try {
      std::lock_guard lock(files_);
      Write(round.Accept(LexiconAnswer(answer), ReadFile(names.Scores(), lexicon::kScoresLimit), host_.now()));
      round.Saved();
    } catch (const std::exception& failure) { round.Fail(failure.what()); }
  }
  std::lock_guard lock(state_);
  scoring_.running = false;
  scoring_.text = lexicon::text::ScoringResult(round);
  ++scoring_.revision;
}
void LexiconReview::StopScoring() { std::lock_guard lock(state_); if (scoring_.running) scorer_.request_stop(); }
LexiconReview::Scoring LexiconReview::ScoringState() const { std::lock_guard lock(state_); return scoring_; }
}  // namespace rimes::windows::workbench
