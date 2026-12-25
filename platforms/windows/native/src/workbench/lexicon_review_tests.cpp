#include "lexicon_review.hpp"

#include <objbase.h>

#include <atomic>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <iterator>
#include <sstream>

#include "window_picture.hpp"

namespace wb = rimes::windows::workbench;
namespace lexicon = rimes::lexicon;
namespace fs = std::filesystem;
using Kind = wb::UserLexiconKind;
namespace {
void Require(bool ok, const std::string& message) { if (!ok) throw std::runtime_error(message); }
std::string Read(const fs::path& path) {
  std::ifstream file(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}
// librime's user dictionary as far as this plug-in relies on it: a count of -1
// hides a word and remembers its size, an import never lowers a live count.
struct Dictionary {
  std::mutex mutex;
  std::map<std::pair<std::string, std::string>, int> words;
  bool composing = false;
  int exports = 0;
  void Learn(const std::string& word, const std::string& code, int count) { std::lock_guard lock(mutex); words[{word, code}] = count; }
  bool Knows(const std::string& word, const std::string& code, int count) {
    std::lock_guard lock(mutex); const auto at = words.find({word, code}); return at != words.end() && at->second == count;
  }
  wb::UserLexiconBackend Backend() {
    wb::UserLexiconBackend backend;
    backend.dictionaries = [this](auto* names, auto*) { std::lock_guard lock(mutex); if (!words.empty()) *names = {"rime_ice"}; return true; };
    backend.export_data = [this](const auto&, const auto& path, auto* error) {
      std::lock_guard lock(mutex); ++exports;
      if (composing) { *error = "正在组字"; return -1; }
      std::ofstream file(path, std::ios::binary | std::ios::trunc);
      int count = 0;
      for (const auto& [key, size] : words) if (size > 0) { file << key.first << '\t' << key.second << '\t' << size << '\n'; ++count; }
      return count;
    };
    backend.import_data = [this](const auto&, const auto& path, auto*) {
      std::lock_guard lock(mutex);
      std::ifstream file(path, std::ios::binary);
      int count = 0;
      for (std::string line; std::getline(file, line);) {
        if (line.empty() || line[0] == '#') continue;
        std::istringstream row(line); std::string word, code, size;
        std::getline(row, word, '\t'); std::getline(row, code, '\t'); std::getline(row, size, '\t');
        auto& stored = words[{word, code}];
        const int value = std::stoi(size);
        stored = value < 0 ? -std::abs(stored) : stored > 0 ? (std::max)(stored, value) : value;
        ++count;
      }
      return count;
    };
    backend.restore = [](const auto&, auto*) { return true; };
    return backend;
  }
};
constexpr double kNoon = 1766556000;  // 2025-12-24, midday in every time zone that matters here
struct Fixture {
  fs::path root;
  Dictionary dictionary;
  std::atomic<double> now{kNoon};
  std::atomic<bool> enabled{true}, hold{false};
  std::atomic<unsigned> idle{0}, requests{0};
  std::string unavailable;
  std::shared_ptr<wb::LexiconReview> review;
  explicit Fixture(const wchar_t* name) {
    root = fs::temp_directory_path() / (L"xsime-lexicon-" + std::to_wstring(GetCurrentProcessId()) + name);
    fs::remove_all(root); fs::create_directories(root);
    Open();
  }
  ~Fixture() { review.reset(); std::error_code ignored; fs::remove_all(root, ignored); }
  void Open() {
    review.reset();
    wb::LexiconHost host;
    host.enabled = [this] { return enabled.load(); };
    host.now = [this] { return now.load(); };
    host.idle_seconds = [this] { return idle.load(); };
    host.scoring_unavailable = [this] { return unavailable; };
    host.score = [this](const std::string& prompt, const std::string& model, const std::function<bool()>& cancelled, std::string* answer, std::string*) {
      ++requests;
      Require(model == "gpt-6-luna" && prompt.find("ni hao") == std::string::npos, "only words are sent");
      while (hold && !cancelled()) Sleep(2);
      if (cancelled()) return false;
      *answer = prompt.find("泥号") != std::string::npos ? "泥号\t5\n你好\t1\n出去走走吧\t4\n" : "";
      return true;
    };
    review = std::make_shared<wb::LexiconReview>(
        std::make_shared<wb::UserLexiconService>(dictionary.Backend(), root / L"transfer"), root / L"lexicon-review", host);
  }
};
template<class F> void Wait(F&& ready, const char* message) {
  for (int i = 0; i < 2500; ++i) {
    MSG event{};
    while (PeekMessageW(&event, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&event); DispatchMessageW(&event); }
    if (ready()) return;
    Sleep(2);
  }
  throw std::runtime_error(message);
}

void Records() {
  Fixture f(L"-records");
  Require(!f.review->Preferences().records_daily && !f.review->Preferences().scoring.enabled, "both switches start off");
  Require(f.review->DailyCheck() == 0 && f.dictionary.exports == 0, "nothing is recorded before the switch is on");
  Require(f.review->CaptureNow(Kind::Chinese).baseline, "no dictionary yet");
  auto preferences = f.review->Preferences(); preferences.records_daily = true; preferences.scoring.batch_size = 7;
  f.review->SetPreferences(preferences);
  f.Open();
  Require(f.review->Preferences().records_daily && f.review->Preferences().scoring.batch_size == 200, "switches survive a restart, unknown choices do not");
  f.dictionary.Learn("你好", "ni hao", 3); f.dictionary.Learn("泥号", "ni hao", 1);
  const auto today = f.review->CaptureNow(Kind::Chinese);
  Require(today.added == 2, "new words are found");
  Require(f.review->DailyCheck() == 0, "a day that has its record is left alone");
  f.now = kNoon + 86400;
  f.dictionary.Learn("你好", "ni hao", 5); f.dictionary.Learn("出去走走吧", "chu qu zou zou ba", 1);
  f.dictionary.composing = true;
  bool refused = false; try { (void)f.review->DailyCheck(); } catch (const std::exception&) { refused = true; }
  Require(refused, "a word being typed keeps its dictionary");
  f.dictionary.composing = false;
  Require(f.review->DailyCheck() == 1, "the next day is recorded");
  auto library = f.review->Load(Kind::Chinese);
  Require(library.days.size() == 2 && library.days[0].added.size() == 1 && library.days[0].reused.size() == 1, "what was learned and used again");
  const auto folder = f.root / L"lexicon-review" / L"rime_ice";
  Require(Read(folder / L"state.tsv").starts_with("# RIMES learned-word review state\n") && fs::exists(folder / L"days"), "the Mac's files");

  const auto deleted = f.review->Delete(Kind::Chinese, {{"泥号", "ni hao"}, {"没有", "mei you"}});
  Require(deleted.round.words.size() == 1 && deleted.not_found == 1 && f.dictionary.Knows("泥号", "ni hao", -1), "one word is deleted");
  Require(std::distance(fs::directory_iterator(folder / L"backups"), fs::directory_iterator{}) == 1, "with a backup");
  library = f.review->Load(Kind::Chinese);
  Require(library.rounds.size() == 1 && library.deleted.size() == 1, "the round is listed");
  Require(f.review->Undo(Kind::Chinese, library.rounds[0].id) == 1 && f.dictionary.Knows("泥号", "ni hao", 1), "undo brings the count back");
  bool twice = false; try { (void)f.review->Undo(Kind::Chinese, library.rounds[0].id); } catch (const lexicon::Failure& e) { twice = e.code == lexicon::Error::AlreadyUndone; }
  Require(twice, "a round is undone once");
  for (int i = 0; i < 12; ++i) {
    f.now = f.now + 60;
    f.dictionary.Learn("多余", "duo yu", 1);
    (void)f.review->Delete(Kind::Chinese, {{"多余", "duo yu"}});
  }
  Require(std::distance(fs::directory_iterator(folder / L"backups"), fs::directory_iterator{}) == 10, "ten backups are kept");
  for (const auto& file : fs::recursive_directory_iterator(f.root / L"transfer")) Require(!file.is_regular_file(), "no private copy stays behind");
}
void Scoring() {
  Fixture f(L"-scoring");
  f.dictionary.Learn("你好", "ni hao", 3); f.dictionary.Learn("泥号", "ni hao", 1); f.dictionary.Learn("出去走走吧", "chu qu zou zou ba", 1);
  (void)f.review->CaptureNow(Kind::Chinese);
  const std::vector<std::string> words = {"泥号", "你好", "出去走走吧"};
  Require(!f.review->StartScoring(Kind::Chinese, words) && f.requests == 0, "nothing is sent while scoring is off");
  auto preferences = f.review->Preferences(); preferences.scoring.enabled = true; f.review->SetPreferences(preferences);
  f.unavailable = "没有登录";
  Require(!f.review->StartScoring(Kind::Chinese, words), "nor without the connector");
  f.unavailable.clear(); f.hold = true;
  Require(f.review->StartScoring(Kind::Chinese, words) && !f.review->StartScoring(Kind::Chinese, words), "one round at a time");
  Wait([&] { return f.requests == 1; }, "first request");
  f.review->StopScoring();
  Wait([&] { return !f.review->ScoringState().running; }, "stop ends the request");
  Require(f.review->Load(Kind::Chinese).scores.empty(), "a stopped batch saves nothing");
  f.hold = false;
  Require(f.review->StartScoring(Kind::Chinese, words), "again");
  Wait([&] { return !f.review->ScoringState().running; }, "round ends");
  const auto library = f.review->Load(Kind::Chinese);
  Require(library.scores.size() == 3 && library.scores.at("泥号").score == 5, "scores are saved");
  Require(lexicon::ScoringCandidates(library, preferences.scoring, 100).empty(), "and not asked twice");
  f.hold = true;
  Require(f.review->StartScoring(Kind::Chinese, words), "third round");
  Wait([&] { return f.requests == 3; }, "third request");
  f.enabled = false;
  Wait([&] { return !f.review->ScoringState().running; }, "switching the plug-in off ends the round");
  Require(wb::LexiconAnswer(R"({"blocks":[{"text":"你好\t1","title":null}]})") == "你好\t1\n" && wb::LexiconAnswer("你好\t1") == "你好\t1", "both forms of an answer");
}
// Answers the next message box of the review window.
std::jthread Answer(int button) {
  return std::jthread([button](std::stop_token stop) {
    while (!stop.stop_requested()) {
      if (const auto box = FindWindowW(L"#32770", L"学习词回顾")) { PostMessageW(box, WM_COMMAND, static_cast<WPARAM>(button), 0); Sleep(200); }
      Sleep(5);
    }
  });
}
void Window(const fs::path& output) {
  Fixture f(L"-window");
  (void)f.review->CaptureNow(Kind::Chinese);  // the state to compare the first day with
  f.dictionary.Learn("你好", "ni hao", 3); f.dictionary.Learn("泥号", "ni hao", 1); f.dictionary.Learn("天气", "tian qi", 2);
  auto preferences = f.review->Preferences(); preferences.records_daily = preferences.scoring.enabled = true; f.review->SetPreferences(preferences);
  (void)f.review->CaptureNow(Kind::Chinese);
  f.now = kNoon + 86400; f.dictionary.Learn("出去走走吧", "chu qu zou zou ba", 1); f.dictionary.Learn("你好", "ni hao", 4);
  (void)f.review->CaptureNow(Kind::Chinese);
  wb::ShowLexiconReview(nullptr, f.review, rimes::windows::ui::ThemeId::kDay);
  const auto window = FindWindowW(L"Rimes.LexiconReview", nullptr);
  Require(window != nullptr, "the window opens");
  const auto item = [&](int id) { return GetDlgItem(window, id); };
  const auto rows = [&] { return static_cast<int>(SendMessageW(item(7313), 0x1004 /* LVM_GETITEMCOUNT */, 0, 0)); };
  Wait([&] { return SendMessageW(item(7305), LB_GETCOUNT, 0, 0) == 3; }, "two days and all words");
  Wait([&] { return rows() == 2; }, "today: one new word, one used again");
  if (!output.empty()) wb::SaveWindowPicture(window, output / L"lexicon-review-day.png");
  Require(!IsWindowEnabled(item(7311)), "nothing is chosen yet");
  SendMessageW(item(7305), LB_SETCURSEL, 2, 0);
  SendMessageW(window, WM_COMMAND, MAKEWPARAM(7305, LBN_SELCHANGE), reinterpret_cast<LPARAM>(item(7305)));
  Require(rows() == 4, "all words");
  SendMessageW(item(7313), WM_KEYDOWN, VK_HOME, 0);
  SendMessageW(item(7313), WM_KEYDOWN, VK_SPACE, 0);
  Wait([&] { return IsWindowEnabled(item(7311)) != FALSE; }, "a chosen word can be deleted");
  { const auto no = Answer(IDCANCEL); SendMessageW(item(7311), BM_CLICK, 0, 0); }
  Require(f.review->Load(Kind::Chinese).rounds.empty(), "cancel deletes nothing");
  { const auto yes = Answer(IDOK); SendMessageW(item(7311), BM_CLICK, 0, 0); Wait([&] { return SendMessageW(item(7305), LB_GETCOUNT, 0, 0) == 4; }, "the round is listed"); }
  Require(rows() == 3, "the word is gone from the list");
  { const auto yes = Answer(IDOK); SendMessageW(item(7309), BM_CLICK, 0, 0); Wait([&] { return f.requests == 1 && !f.review->ScoringState().running; }, "a round of scores"); }
  Wait([&] { return IsWindowVisible(item(7310)) != FALSE; }, "scores bring the button for the worst words");
  SendMessageW(item(7305), LB_SETCURSEL, 3, 0);
  SendMessageW(window, WM_COMMAND, MAKEWPARAM(7305, LBN_SELCHANGE), reinterpret_cast<LPARAM>(item(7305)));
  Require(IsWindowVisible(item(7312)) && !IsWindowVisible(item(7311)), "a round offers undo");
  SendMessageW(item(7312), BM_CLICK, 0, 0);
  Wait([&] { return !IsWindowEnabled(item(7312)) && f.review->Load(Kind::Chinese).rounds[0].undone_at.has_value(); }, "undo");
  wb::ShowLexiconReview(nullptr, f.review, rimes::windows::ui::ThemeId::kNight);
  Require(FindWindowW(L"Rimes.LexiconReview", nullptr) == window, "one window");
  Wait([&] { return IsWindowEnabled(item(7301)) != FALSE; }, "ready again");
  SendMessageW(item(7305), LB_SETCURSEL, 2, 0);
  SendMessageW(window, WM_COMMAND, MAKEWPARAM(7305, LBN_SELCHANGE), reinterpret_cast<LPARAM>(item(7305)));
  RECT client{}; GetClientRect(window, &client);
  for (int id = 7301; id <= 7314; ++id) {
    if (!IsWindowVisible(item(id))) continue;
    RECT a{}; GetWindowRect(item(id), &a); MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&a), 2);
    Require(a.left >= 0 && a.top >= 0 && a.right <= client.right && a.bottom <= client.bottom, "a control is cut off");
    for (int other = id + 1; other <= 7314; ++other) {
      if (!IsWindowVisible(item(other))) continue;
      RECT b{}, both{}; GetWindowRect(item(other), &b); MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&b), 2);
      Require(!IntersectRect(&both, &a, &b), "controls overlap: " + std::to_string(id) + " and " + std::to_string(other));
    }
  }
  if (!output.empty()) wb::SaveWindowPicture(window, output / L"lexicon-review-all-night.png");
  f.enabled = false;
  Wait([&] { return !IsWindow(window); }, "the window closes with the plug-in");
}
}  // namespace
int wmain(int argc, wchar_t** argv) {
  try {
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    Require(SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)), "COM");
    Records(); Scoring(); Window(argc == 2 ? fs::path(argv[1]) : fs::path{});
    CoUninitialize();
    std::cout << "PASS learned words: record, deletion, undo, backups, scoring, window\n";
    return EXIT_SUCCESS;
  } catch (const std::exception& error) { std::cerr << "FAIL " << error.what() << '\n'; return EXIT_FAILURE; }
}
