#include "lexicon_review.hpp"

#include <commctrl.h>
#include <uxtheme.h>

#include <algorithm>
#include <ctime>

#include "provider.hpp"
#include "tool_window.hpp"

namespace rimes::windows::workbench {
namespace {
constexpr wchar_t kName[] = L"Rimes.LexiconReview";
constexpr UINT kDone = WM_APP + 281;
constexpr UINT_PTR kTick = 1;
constexpr int kDictionary = 7301, kRecord = 7302, kCapture = 7303, kStatus = 7304, kSections = 7305, kFilter = 7306, kCount = 7307,
    kScoreOptions = 7308, kScore = 7309, kDeleteHighest = 7310, kDelete = 7311, kUndo = 7312, kWords = 7313, kFooter = 7314, kEmpty = 7315;
constexpr lexicon::Filter kFilters[] = {lexicon::Filter::Everything, lexicon::Filter::UsedOnce, lexicon::Filter::LongPhrases,
    lexicon::Filter::Unscored, lexicon::Filter::Flagged};
constexpr lexicon::Column kColumns[] = {lexicon::Column::Word, lexicon::Column::Code, lexicon::Column::Count,
    lexicon::Column::Score, lexicon::Column::Change};

lexicon::LocalTime Local(double seconds) {
  const auto time = static_cast<std::time_t>(seconds);
  std::tm local{};
  if (localtime_s(&local, &time)) return {};
  return {local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour, local.tm_min, local.tm_sec};
}
int CompareText(const std::string& left, const std::string& right) {
  if (left == right) return 0;
  try {
    const auto a = Wide(left), b = Wide(right);
    const int order = CompareStringEx(L"zh-CN", LINGUISTIC_IGNORECASE | SORT_DIGITSASNUMBERS, a.c_str(),
        static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()), nullptr, nullptr, 0);
    if (order) return order - CSTR_EQUAL;
  } catch (...) {}
  return left < right ? -1 : 1;
}

class ReviewWindow final : public ToolWindow {
 public:
  ReviewWindow(std::shared_ptr<LexiconReview> review, UserLexiconKind kind) : review_(std::move(review)), kind_(kind) {}
  ~ReviewWindow() override { if (worker_.joinable()) worker_.join(); }
  void Select(UserLexiconKind kind) {
    if (busy_ || review_->ScoringState().running) return;
    if (kind != kind_) notice_.clear();
    kind_ = kind;
    Run({});
  }

 protected:
  void Build() override {
    Button(kDictionary, L""); Button(kRecord, Wide(lexicon::text::kRecordDaily).c_str());
    Label(kStatus, L"", SS_RIGHT | SS_ENDELLIPSIS); Button(kCapture, Wide(lexicon::text::kCaptureNow).c_str());
    Add(L"LISTBOX", L"", kSections, LBS_OWNERDRAWFIXED | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL | WS_TABSTOP);
    Button(kFilter, L""); Label(kCount, L"", SS_CENTERIMAGE | SS_ENDELLIPSIS);
    Button(kScoreOptions, L"评分设置 ▾"); Button(kScore, Wide(lexicon::text::kScore).c_str());
    Button(kDeleteHighest, Wide(lexicon::text::kDeleteHighest).c_str());
    Button(kDelete, Wide(lexicon::text::kDelete).c_str()); Button(kUndo, Wide(lexicon::text::kUndo).c_str());
    const auto words = Add(WC_LISTVIEWW, L"", kWords, LVS_REPORT | LVS_OWNERDATA | LVS_SHOWSELALWAYS | WS_TABSTOP);
    ListView_SetExtendedListViewStyle(words, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
    SetWindowSubclass(words, WordsProcedure, 2, reinterpret_cast<DWORD_PTR>(this));
    for (int i = 0; i < 5; ++i) {
      auto title = Wide(lexicon::text::ColumnTitle(kColumns[i]));
      LVCOLUMNW column{}; column.mask = LVCF_TEXT | LVCF_WIDTH | LVCF_SUBITEM; column.cx = 80; column.pszText = title.data(); column.iSubItem = i;
      ListView_InsertColumn(words, i, &column);
    }
    Label(kEmpty, L"", SS_CENTER); Label(kFooter, L"", SS_ENDELLIPSIS);
    for (const int id : {kStatus, kCount, kEmpty, kFooter}) Muted(id);
    seen_ = review_->ScoringState().revision;
    SetTimer(window_, kTick, 400, nullptr);
    Run({});
  }
  void Arrange(int width, int height) override {
    Place(kDictionary, 14, 14, 170, 30); Place(kRecord, 200, 14, 270, 30);
    Place(kCapture, width - 114, 14, 100, 30); Place(kStatus, 480, 21, width - 480 - 124, 20, fonts_.family);
    const int left = 226, right = width - 14;
    Place(kSections, 14, 56, 200, height - 70);
    SendMessageW(Item(kSections), LB_SETITEMHEIGHT, 0, Px(44));
    Place(kFilter, left, 56, 116, 30); Place(kCount, left + 126, 56, 76, 30, fonts_.family);
    int x = right;
    // From the right, only what can be used here.
    for (const auto& [id, size] : {std::pair{kDelete, 96}, {kUndo, 96}, {kDeleteHighest, 134}, {kScore, 80}, {kScoreOptions, 96}}) {
      if (!Shown(id)) continue;
      Place(id, x - size, 56, size, 30); x -= size + 8;
    }
    Place(kWords, left, 96, width - left - 14, height - 96 - 40);
    Place(kEmpty, left + 30, 96 + (height - 136) / 2 - 20, width - left - 74, 44);
    Place(kFooter, left, height - 30, width - left - 14, 18, fonts_.family);
    const auto words = Item(kWords);
    const int inner = width - left - 14 - 22;
    const int narrow[] = {0, 0, 60, 56, 104};
    const int rest = inner - 220;
    ListView_SetColumnWidth(words, 0, Px(rest * 52 / 100)); ListView_SetColumnWidth(words, 1, Px(rest * 48 / 100));
    for (int i = 2; i < 5; ++i) ListView_SetColumnWidth(words, i, Px(narrow[i]));
    FitLastColumn();
    SetWindowPos(Item(kEmpty), HWND_TOP, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
  }
  // Up to the edge or the scroll bar: Windows paints any rest of the header in its own colours.
  void FitLastColumn() {
    const auto words = Item(kWords);
    RECT box{}; GetWindowRect(words, &box);
    int width = box.right - box.left;
    if (ListView_GetItemCount(words) > ListView_GetCountPerPage(words)) width -= GetSystemMetrics(SM_CXVSCROLL);
    for (int i = 0; i < 4; ++i) width -= ListView_GetColumnWidth(words, i);
    ListView_SetColumnWidth(words, 4, (std::max)(width, 1));
  }
  void Themed() override {
    const auto& p = Colors();
    const auto words = Item(kWords);
    SetWindowTheme(words, p.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    SetWindowTheme(Item(kSections), p.dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    ListView_SetBkColor(words, ui::ToColorRef(p.surface)); ListView_SetTextBkColor(words, ui::ToColorRef(p.surface));
    ListView_SetTextColor(words, ui::ToColorRef(p.text_primary));
  }
  bool MayClose() override {
    if (!busy_) return true;
    closing_ = true; ShowWindow(window_, SW_HIDE);  // the engine's work ends first
    return false;
  }
  bool KeyDown(HWND child, unsigned key) override {
    if (child != Item(kWords)) return false;
    if (key == VK_DELETE || key == VK_BACK) { if (actions_.can_delete && Shown(kDelete)) DeleteSelected(); return true; }
    if (key == 'A' && GetKeyState(VK_CONTROL) < 0) { ListView_SetItemState(child, -1, LVIS_SELECTED, LVIS_SELECTED); return true; }
    return false;
  }
  void Command(int id, int code) override {
    if (id == kSections && code == LBN_SELCHANGE) { ShowSection(); return; }
    if (code != BN_CLICKED || busy_) return;
    switch (id) {
      case kDictionary: {
        if (review_->ScoringState().running) return;  // a round belongs to one dictionary
        std::vector<ui::OwnerMenuItem> items;
        for (const auto kind : kUserLexicons) items.push_back({static_cast<UINT>(kind) + 1, UserLexiconName(kind), kind == kind_});
        if (const auto chosen = Menu(id, items)) Select(static_cast<UserLexiconKind>(chosen - 1));
        return;
      }
      case kRecord: {
        auto value = review_->Preferences();
        value.records_daily = !value.records_daily;
        if (!Save(value)) return;
        if (value.records_daily) Capture(); else Refresh();
        return;
      }
      case kCapture: Capture(); return;
      case kFilter: {
        std::vector<ui::OwnerMenuItem> items;
        for (const auto filter : kFilters) items.push_back({static_cast<UINT>(filter) + 1, Wide(lexicon::text::FilterTitle(filter)), filter == filter_});
        if (const auto chosen = Menu(id, items)) { filter_ = static_cast<lexicon::Filter>(chosen - 1); Refilter(); }
        return;
      }
      case kScoreOptions: ScoreOptions(); return;
      case kScore: if (review_->ScoringState().running) review_->StopScoring(); else StartScoring(); return;
      case kDelete: DeleteSelected(); return;
      case kDeleteHighest: Delete(lexicon::HighestScored(*Section(), rows_), true); return;
      case kUndo: {
        const auto* section = Section();
        if (!section || !actions_.can_undo) return;
        Run([review = review_, kind = kind_, round = section->key](std::string& notice) {
          notice = lexicon::text::Restored(review->Undo(kind, round));
        }, lexicon::text::kUndoFailed);
        return;
      }
    }
  }
  std::optional<LRESULT> Message(UINT message, WPARAM wparam, LPARAM lparam) override {
    if (message == kDone) { Finish(); return 0; }
    if (message == WM_TIMER && wparam == kTick) {
      if (busy_) { Finish(); return 0; }
      if (!review_->Enabled()) { DestroyWindow(window_); return 0; }
      const auto scoring = review_->ScoringState();
      if (scoring.revision != seen_) { seen_ = scoring.revision; notice_ = scoring.text; Run({}); }
      return 0;
    }
    if (message == WM_DRAWITEM && wparam == kSections) { DrawSection(*reinterpret_cast<DRAWITEMSTRUCT*>(lparam)); return TRUE; }
    if (message == WM_MEASUREITEM && wparam == kSections) { reinterpret_cast<MEASUREITEMSTRUCT*>(lparam)->itemHeight = static_cast<UINT>(Px(44)); return TRUE; }
    if (message == WM_CTLCOLORSTATIC && GetDlgCtrlID(reinterpret_cast<HWND>(lparam)) == kEmpty) {
      const auto dc = reinterpret_cast<HDC>(wparam); const auto& p = Colors();
      SetBkColor(dc, ui::ToColorRef(p.surface)); SetTextColor(dc, ui::ToColorRef(p.text_muted));
      return reinterpret_cast<LRESULT>(surface_);
    }
    if (message == WM_NOTIFY) return Notify(reinterpret_cast<NMHDR*>(lparam));
    if (message == WM_NCDESTROY) KillTimer(window_, kTick);
    return std::nullopt;
  }

 private:
  struct Outcome { lexicon::Library library; std::string notice, title, failure; };
  struct Completion { std::mutex mutex; std::optional<Outcome> result; };
  using Work = std::function<void(std::string& notice)>;

  bool Shown(int id) const {
    switch (id) {
      case kDelete: return actions_.show_delete;
      case kUndo: return actions_.show_undo;
      case kDeleteHighest: return actions_.show_delete_highest;
      case kScore: return actions_.show_score;
      default: return true;
    }
  }
  const lexicon::Section* Section() const {
    const auto at = static_cast<std::size_t>(SendMessageW(Item(kSections), LB_GETCURSEL, 0, 0));
    return at < sections_.size() ? &sections_[at] : nullptr;
  }
  // Everything that waits for the engine or reads many records runs beside
  // the interface; the window shows the state from before until it is done.
  void Run(Work work, const char* title = lexicon::text::kCaptureFailed) {
    if (busy_ || !window_) return;
    if (worker_.joinable()) worker_.join();
    busy_ = true;
    if (work) Text(kStatus, L"请稍候…");
    Controls();
    try {
      worker_ = std::jthread([state = completion_, review = review_, kind = kind_, target = window_, work = std::move(work), title] {
        Outcome result;
        try { if (work) work(result.notice); }
        catch (const std::exception& error) { result.title = title; result.failure = error.what(); }
        try { result.library = review->Load(kind); }
        catch (const std::exception& error) { if (result.failure.empty()) { result.title = title; result.failure = error.what(); } }
        { std::lock_guard lock(state->mutex); state->result = std::move(result); }
        PostMessageW(target, kDone, 0, 0);
      });
    } catch (...) { busy_ = false; Controls(); }
  }
  void Finish() {
    std::optional<Outcome> output;
    { std::lock_guard lock(completion_->mutex); output.swap(completion_->result); }
    if (!output) return;
    if (worker_.joinable()) worker_.join();
    busy_ = false;
    if (closing_) { DestroyWindow(window_); return; }
    library_ = std::move(output->library);
    if (!output->notice.empty()) notice_ = output->notice;
    Refresh();
    if (!output->failure.empty()) Tell(Wide(output->title), Wide(output->failure));
  }
  void Refresh() {
    const auto* previous = Section();
    const auto kind = previous ? previous->kind : lexicon::SectionKind::Day;
    const auto key = previous ? previous->key : std::string{};
    const bool had = previous != nullptr;
    sections_ = lexicon::Sections(library_, review_->Today(), Local);
    std::size_t chosen = 0;
    for (std::size_t i = 0; had && i < sections_.size(); ++i)
      if (sections_[i].kind == kind && sections_[i].key == key) chosen = i;
    const auto list = Item(kSections);
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (const auto& section : sections_) {
      const auto text = Wide(section.title + "，" + section.detail);  // also what a screen reader says
      SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    }
    if (!sections_.empty()) SendMessageW(list, LB_SETCURSEL, chosen, 0);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    InvalidateRect(list, nullptr, TRUE);
    ShowSection();
  }
  void ShowSection() {
    const auto* section = Section();
    all_ = section ? lexicon::Rows(library_, *section, CompareText) : std::vector<lexicon::Row>{};
    Refilter();
  }
  void Refilter() {
    rows_ = lexicon::Visible(all_, filter_, sort_, CompareText);
    const auto words = Item(kWords);
    ListView_SetItemState(words, -1, 0, LVIS_SELECTED | LVIS_FOCUSED);
    ListView_SetItemCountEx(words, static_cast<int>(rows_.size()), 0);
    FitLastColumn();
    InvalidateRect(words, nullptr, TRUE);
    Controls();
  }
  std::vector<lexicon::Row> Selected() const {
    std::vector<lexicon::Row> rows;
    const auto words = Item(kWords);
    for (int i = -1; (i = ListView_GetNextItem(words, i, LVNI_SELECTED)) >= 0;)
      if (static_cast<std::size_t>(i) < rows_.size()) rows.push_back(rows_[static_cast<std::size_t>(i)]);
    return rows;
  }
  void Controls() {
    const auto preferences = review_->Preferences();
    const auto scoring = review_->ScoringState();
    const auto before = actions_;
    actions_ = lexicon::ActionsFor(library_, Section(), rows_, Selected(), preferences.scoring.enabled, scoring.running);
    Text(kDictionary, std::wstring(UserLexiconName(kind_)) + L" ▾");
    Enable(kDictionary, !busy_ && !scoring.running);
    Check(kRecord, preferences.records_daily); Enable(kRecord, !busy_);
    Enable(kCapture, !busy_ && preferences.records_daily && !scoring.running);
    if (!busy_) Text(kStatus, Wide(lexicon::text::Status(library_.header, preferences.records_daily, Local)));
    Text(kFilter, Wide(lexicon::text::FilterTitle(filter_)) + L" ▾");
    Text(kCount, Wide(lexicon::text::Number(rows_.size()) + " 个词"));
    Text(kScore, Wide(scoring.running ? lexicon::text::kStopScoring : lexicon::text::kScore));
    for (const int id : {kDelete, kUndo, kDeleteHighest, kScore}) Visible(id, Shown(id));
    Enable(kDelete, !busy_ && actions_.can_delete); Enable(kUndo, !busy_ && actions_.can_undo);
    Enable(kDeleteHighest, !busy_ && actions_.can_delete_highest);
    Enable(kScore, scoring.running || !busy_); Enable(kScoreOptions, !scoring.running);
    const auto empty = lexicon::text::Empty(!sections_.empty(), !all_.empty(), preferences.records_daily);
    Text(kEmpty, rows_.empty() ? Wide(empty) : L""); Visible(kEmpty, rows_.empty());
    Text(kFooter, Wide(scoring.running ? scoring.text : notice_.empty() ? std::string(lexicon::text::kFooter) : notice_));
    if (before.show_delete != actions_.show_delete || before.show_undo != actions_.show_undo || before.show_score != actions_.show_score ||
        before.show_delete_highest != actions_.show_delete_highest) Relayout();
  }
  bool Save(const LexiconPreferences& value) {
    try { review_->SetPreferences(value); Controls(); return true; }
    catch (const std::exception& error) { Tell(L"无法保存设置", Wide(error.what())); return false; }
  }
  void Capture() {
    notice_.clear();
    Run([review = review_, kind = kind_](std::string&) { (void)review->CaptureNow(kind); });
  }
  void DeleteSelected() { if (const auto* section = Section()) Delete(lexicon::Deletable(*section, Selected()), false); }
  void Delete(std::vector<lexicon::Key> keys, bool highest) {
    if (keys.empty() || busy_ || review_->ScoringState().running) return;
    if (!Ask(Wide(lexicon::text::DeleteTitle(keys.size(), highest)), Wide(lexicon::text::kDeleteDetail), true)) return;
    Run([review = review_, kind = kind_, keys = std::move(keys)](std::string& notice) {
      notice = lexicon::text::Deleted(review->Delete(kind, keys));
    }, lexicon::text::kDeleteFailed);
  }
  void ScoreOptions() {
    auto value = review_->Preferences();
    auto& s = value.scoring;
    std::vector<ui::OwnerMenuItem> items = {{1, L"允许把学习词发送给 ChatGPT 评分", s.enabled}, {0, L"", false, true}};
    const auto& models = lexicon::ModelChoices();
    for (std::size_t i = 0; i < models.size(); ++i)
      items.push_back({static_cast<UINT>(10 + i), Wide(models[i].title), s.model == models[i].value, false, s.enabled});
    items.push_back({0, L"", false, true});
    for (UINT i = 0; i < std::size(lexicon::kBatchSizes); ++i)
      items.push_back({20 + i, L"每批 " + std::to_wstring(lexicon::kBatchSizes[i]) + L" 个", s.batch_size == lexicon::kBatchSizes[i], false, s.enabled});
    items.push_back({0, L"", false, true});
    for (UINT i = 0; i < std::size(lexicon::kRoundLimits); ++i)
      items.push_back({30 + i, L"每轮最多 " + std::to_wstring(lexicon::kRoundLimits[i]) + L" 个", s.round_limit == lexicon::kRoundLimits[i], false, s.enabled});
    items.push_back({0, L"", false, true});
    items.push_back({40, L"含数字的词留在本机", s.exclude_digits, false, s.enabled});
    items.push_back({41, L"含英文字母的词留在本机", s.exclude_latin, false, s.enabled});
    items.push_back({42, L"超过 " + std::to_wstring(lexicon::kLongWordLength) + L" 个字的词留在本机", s.exclude_long, false, s.enabled});
    const auto chosen = Menu(kScoreOptions, items);
    if (!chosen) return;
    if (chosen == 1) s.enabled = !s.enabled;
    else if (chosen >= 10 && chosen < 10 + models.size()) s.model = models[chosen - 10].value;
    else if (chosen >= 20 && chosen < 20 + std::size(lexicon::kBatchSizes)) s.batch_size = lexicon::kBatchSizes[chosen - 20];
    else if (chosen >= 30 && chosen < 30 + std::size(lexicon::kRoundLimits)) s.round_limit = lexicon::kRoundLimits[chosen - 30];
    else if (chosen == 40) s.exclude_digits = !s.exclude_digits;
    else if (chosen == 41) s.exclude_latin = !s.exclude_latin;
    else if (chosen == 42) s.exclude_long = !s.exclude_long;
    (void)Save(value);
  }
  void StartScoring() {
    const auto scoring = review_->Preferences().scoring;
    if (!scoring.enabled) return;
    auto words = lexicon::ScoringCandidates(library_, scoring, static_cast<std::size_t>(scoring.round_limit));
    const auto unavailable = review_->ScoringUnavailable();
    if (words.empty()) notice_ = lexicon::text::kNothingToScore;
    else if (!unavailable.empty()) notice_ = lexicon::text::ScoringUnavailable(unavailable);
    else {
      lexicon::text::Service service;
      service.notice_place.clear();  // the result stands in this window
      if (!Ask(Wide(lexicon::text::ScoringTitle(words.size(), service)),
               Wide(lexicon::text::ScoringDetail(words.size(), scoring.batch_size, scoring.model, service)), false)) return;
      notice_.clear();
      (void)review_->StartScoring(kind_, std::move(words));
    }
    Controls();
  }
  void DrawSection(const DRAWITEMSTRUCT& draw) {
    const auto& p = Colors();
    const bool chosen = (draw.itemState & ODS_SELECTED) != 0;
    ui::FillRectColor(draw.hDC, draw.rcItem, ui::ToColorRef(chosen ? p.surface_tertiary : p.surface));
    if (draw.itemID >= sections_.size()) return;
    const auto& section = sections_[draw.itemID];
    if (chosen) ui::FillRectColor(draw.hDC, {draw.rcItem.left, draw.rcItem.top + Px(8), draw.rcItem.left + Px(3), draw.rcItem.bottom - Px(8)}, ui::ToColorRef(p.accent));
    SetBkMode(draw.hDC, TRANSPARENT);
    RECT line{draw.rcItem.left + Px(12), draw.rcItem.top + Px(4), draw.rcItem.right - Px(6), draw.rcItem.top + Px(24)};
    const auto old = SelectObject(draw.hDC, fonts_.body);
    SetTextColor(draw.hDC, ui::ToColorRef(p.text_primary));
    DrawTextW(draw.hDC, Wide(section.title).c_str(), -1, &line, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    line.top += Px(20); line.bottom += Px(16);
    SelectObject(draw.hDC, fonts_.family); SetTextColor(draw.hDC, ui::ToColorRef(p.text_muted));
    DrawTextW(draw.hDC, Wide(section.detail).c_str(), -1, &line, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(draw.hDC, old);
  }
  std::optional<LRESULT> Notify(NMHDR* header) {
    if (header->idFrom != kWords) return std::nullopt;
    if (header->code == LVN_GETDISPINFOW) {
      auto& item = reinterpret_cast<NMLVDISPINFOW*>(header)->item;
      if (!(item.mask & LVIF_TEXT) || item.iItem < 0 || static_cast<std::size_t>(item.iItem) >= rows_.size()) return 0;
      const auto& row = rows_[static_cast<std::size_t>(item.iItem)];
      const auto text = Wide(item.iSubItem == 0 ? row.key.word : item.iSubItem == 1 ? row.key.code : item.iSubItem == 2 ? std::to_string(row.count)
          : item.iSubItem == 3 ? (row.score ? std::to_string(*row.score) : std::string("—")) : row.change);
      lstrcpynW(item.pszText, text.c_str(), item.cchTextMax);
      return 0;
    }
    if (header->code == LVN_ITEMCHANGED || header->code == LVN_ODSTATECHANGED) { if (!busy_) Controls(); return 0; }
    if (header->code == LVN_COLUMNCLICK) {
      const auto column = kColumns[std::clamp(reinterpret_cast<NMLISTVIEW*>(header)->iSubItem, 0, 4)];
      sort_ = lexicon::Sort{column, !(sort_ && sort_->column == column && sort_->ascending)};
      Refilter(); return 0;
    }
    if (header->code == NM_CUSTOMDRAW) {
      auto& draw = *reinterpret_cast<NMLVCUSTOMDRAW*>(header);
      if (draw.nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
      if (draw.nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
      if (draw.nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM) && draw.nmcd.dwItemSpec < rows_.size()) {
        const auto& row = rows_[draw.nmcd.dwItemSpec];
        const auto& p = Colors();
        draw.clrText = ui::ToColorRef(row.is_deleted ? p.text_muted : draw.iSubItem == 4 && row.is_new ? p.accent_text
            : draw.iSubItem == 3 && row.score.value_or(0) >= 4 ? p.warning_text : p.text_primary);
      }
      return CDRF_DODEFAULT;
    }
    return std::nullopt;
  }
  // The column titles ignore the theme of the list, so they are drawn here.
  static LRESULT CALLBACK WordsProcedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR, DWORD_PTR value) {
    auto* self = reinterpret_cast<ReviewWindow*>(value);
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, WordsProcedure, 2);
    if (message == WM_NOTIFY && reinterpret_cast<NMHDR*>(lparam)->code == NM_CUSTOMDRAW &&
        reinterpret_cast<NMHDR*>(lparam)->hwndFrom == ListView_GetHeader(window)) {
      const auto& draw = *reinterpret_cast<NMCUSTOMDRAW*>(lparam);
      if (draw.dwDrawStage == CDDS_PREPAINT) {
        RECT all{}; GetClientRect(draw.hdr.hwndFrom, &all);
        ui::FillRectColor(draw.hdc, all, ui::ToColorRef(self->Colors().surface_secondary));
        return CDRF_NOTIFYITEMDRAW;
      }
      if (draw.dwDrawStage == CDDS_ITEMPREPAINT) {
        const auto& p = self->Colors();
        const auto column = kColumns[std::clamp(static_cast<int>(draw.dwItemSpec), 0, 4)];
        auto title = Wide(lexicon::text::ColumnTitle(column));
        if (self->sort_ && self->sort_->column == column) title += self->sort_->ascending ? L" ▴" : L" ▾";
        auto box = draw.rc;
        ui::FillRectColor(draw.hdc, box, ui::ToColorRef(p.surface_secondary));
        box.left += self->Px(6);
        SetBkMode(draw.hdc, TRANSPARENT); SetTextColor(draw.hdc, ui::ToColorRef(p.text_secondary));
        DrawTextW(draw.hdc, title.c_str(), -1, &box, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
        return CDRF_SKIPDEFAULT;
      }
    }
    return DefSubclassProc(window, message, wparam, lparam);
  }

  std::shared_ptr<LexiconReview> review_;
  UserLexiconKind kind_;
  lexicon::Library library_;
  std::vector<lexicon::Section> sections_;
  std::vector<lexicon::Row> all_, rows_;
  lexicon::Filter filter_ = lexicon::Filter::Everything;
  std::optional<lexicon::Sort> sort_;
  lexicon::Actions actions_;
  std::string notice_;
  std::uint64_t seen_ = 0;
  bool busy_ = false, closing_ = false;
  std::shared_ptr<Completion> completion_ = std::make_shared<Completion>();
  std::jthread worker_;
};
}  // namespace

void ShowLexiconReview(HWND owner, std::shared_ptr<LexiconReview> review, ui::ThemeId theme, UserLexiconKind kind) {
  if (!review || !review->Enabled()) return;
  if (const auto open = std::dynamic_pointer_cast<ReviewWindow>(ToolWindow::Find(kName))) { open->Show(theme); open->Select(kind); return; }
  const auto window = std::make_shared<ReviewWindow>(std::move(review), kind);
  (void)window->Open(owner, kName, Wide(lexicon::text::kWindowTitle).c_str(), {920, 580, 900, 420}, theme);
}
}  // namespace rimes::windows::workbench
