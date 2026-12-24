#pragma once
#include <windows.h>

#include <condition_variable>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "../plugin_core/lexicon_core.hpp"
#include "../ui/theme.hpp"
#include "user_lexicon.hpp"

// 词库学习 on Windows. The rules are the shared core; this gives it files, a
// clock, librime's user dictionaries and the person's own ChatGPT connector.
// The daily record waits for a pause in typing: librime closes a dictionary
// while it is exported, and nobody should feel that in the middle of a word.
namespace rimes::windows::workbench {
struct LexiconPreferences {
  bool records_daily = false;  // off until the person turns it on
  lexicon::ScoringPreferences scoring;
};
struct LexiconHost {
  std::function<bool()> enabled = [] { return true; };
  std::function<double()> now;             // seconds since 1970
  std::function<unsigned()> idle_seconds;  // since the last key or mouse movement
  // Why scoring cannot start now; empty when it can.
  std::function<std::string()> scoring_unavailable;
  std::function<bool(const std::string& prompt, const std::string& model, const std::function<bool()>& cancelled,
                     std::string* answer, std::string* error)> score;
};
class LexiconReview {
 public:
  LexiconReview(std::shared_ptr<UserLexiconService> dictionaries, std::filesystem::path root, LexiconHost host);
  ~LexiconReview();
  bool Enabled() const { return host_.enabled(); }
  LexiconPreferences Preferences() const;
  void SetPreferences(const LexiconPreferences& value);
  std::string Today() const;

  // These wait for the engine: never call them on a window's thread. They
  // throw with a text for the person.
  lexicon::Library Load(UserLexiconKind kind);
  lexicon::Capture CaptureNow(UserLexiconKind kind);
  lexicon::DeletionResult Delete(UserLexiconKind kind, const std::vector<lexicon::Key>& keys);
  std::size_t Undo(UserLexiconKind kind, const std::string& round);

  // One round at a time. It goes on when the window closes and ends with the
  // plug-in; every finished batch is already saved.
  struct Scoring {
    bool running = false;
    UserLexiconKind kind = UserLexiconKind::Chinese;
    std::string text;            // progress, then the result
    std::uint64_t revision = 0;  // grows with every change
  };
  std::string ScoringUnavailable() const { return host_.scoring_unavailable ? host_.scoring_unavailable() : std::string{}; }
  bool StartScoring(UserLexiconKind kind, std::vector<std::string> words);
  void StopScoring();
  Scoring ScoringState() const;

  // One look at the daily record. Returns how many dictionaries were captured.
  unsigned DailyCheck();

 private:
  std::filesystem::path Path(const std::string& relative) const;
  std::optional<std::string> ReadFile(const std::string& relative, std::size_t limit) const;
  void Write(const std::vector<lexicon::FileWrite>& files) const;
  std::vector<std::string> List(const std::string& directory) const;
  lexicon::FileReader Reader() const;
  bool Has(UserLexiconKind kind);
  void Score(const std::stop_token& stop, lexicon::ScoringRound round, const std::string& dictionary);

  std::shared_ptr<UserLexiconService> dictionaries_;
  std::filesystem::path root_;
  LexiconHost host_;
  std::mutex files_;  // one change to the records at a time
  mutable std::mutex state_;
  LexiconPreferences preferences_;
  Scoring scoring_;
  std::condition_variable_any wake_;
  std::jthread scorer_, daily_;  // last: joined first
};

class Runtime;
LexiconHost ConnectLexicon(Runtime& runtime);  // the plug-in's switch and ChatGPT
std::string LexiconAnswer(const std::string& text);  // the lines of an answer, also from {"blocks":[…]}
void ShowLexiconReview(HWND owner, std::shared_ptr<LexiconReview> review, ui::ThemeId theme,
                       UserLexiconKind kind = UserLexiconKind::Chinese);
}  // namespace rimes::windows::workbench
