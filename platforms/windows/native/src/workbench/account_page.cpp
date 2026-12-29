#include "account_page.hpp"

#include <commctrl.h>
#include <windowsx.h>

#include <algorithm>
#include <cmath>
#include <map>

#include "../../../../../Shared/ServiceCore/service_ai.hpp"
#include "../../../../../Shared/ServiceCore/service_text.hpp"
#include "../ui/settings_paint.hpp"
#include "tool_window.hpp"

namespace rimes::windows::workbench {
namespace service = xsime::service;
namespace text = xsime::service::service_text;
using Phase = service::ServiceAccountState::Phase;
using Kind = AccountItem::Kind;
namespace {
// The project's public address, as on the page about the input method.
constexpr char kContact[] = "pm@scholay.com";
constexpr char kSignOutConsequences[] = "退出后会解除配对，还没收到的文字会丢失。词库和设置不受影响。";

AccountItem Heading(std::string title) { return {Kind::kHeading, std::move(title)}; }
AccountItem Problem(std::string message, std::vector<AccountItem::Button> buttons = {}) {
  return {Kind::kCard, {}, std::move(message), {}, true, {}, std::move(buttons)};
}

void ServiceAiItems(const AccountView& view, bool working, service::WallTime now, std::vector<AccountItem>* items) {
  const auto& state = view.state;
  // Nothing from a service that does not offer the choice.
  std::optional<AccountItem> improvement;
  if (const auto stored = state.Improvement()) {
    // A switch stays where the user put it until the service has answered.
    const bool on = view.action == AccountAction::kImprove ? view.wanted : *stored;
    improvement = AccountItem{Kind::kRow, text::ImproveName(true), text::ImproveNote(true), {}, false, {},
                              {{AccountCommand::kImprove, text::ImproveName(true), !working}}, on};
  }
  // Unknown until the service has said it, and from one that has no AI.
  if (!state.ai_checked || !state.ai_allowance) {
    if (improvement) { items->push_back(Heading(kServiceAiName)); items->push_back(*improvement); }
    return;
  }
  items->push_back(Heading(kServiceAiName));
  std::optional<AccountItem::Button> notice;
  if (!view.privacy_page.empty()) notice = {AccountCommand::kPrivacy, "《隐私说明》", true};
  AccountItem use{Kind::kRow, "文本 AI"};
  use.link = notice;
  if (!state.ai) {
    use.text = text::NoAllowance(view.membership.has_value(), true);
  } else {
    const auto note = text::AllowanceNote(*state.ai_allowance, true).value_or("");
    for (const auto& window : state.ai_allowance->windows) {
      auto count = text::AllowanceCount(window.limit, window.remaining, true);
      if (const auto reset = text::AllowanceReset(window, now, true)) count += " · " + *reset;
      items->push_back({Kind::kRow, text::AllowanceTitle(window.period, true), std::move(count), note});
    }
    use.detail = "可以在“连接器”页改用别的 Provider";
    if (view.uses_service_ai) use.text = "正在使用";
    else use.buttons = {{AccountCommand::kUseServiceAi, "用作文本 AI", !working}};
  }
  items->push_back(std::move(use));
  items->push_back({Kind::kRow, "模型", text::ModelNotice(service::built_in_ai::ModelNotice(state.ai_model), true)});
  if (improvement) items->push_back(*improvement);
  items->push_back({Kind::kRow, text::DeleteConversations(true), {}, {}, false, {},
                    {{AccountCommand::kForgetConversations, "删除…", !working}}});
  items->push_back({Kind::kRow, "举报犀术AI 的回答", {}, {}, false, {}, {{AccountCommand::kReport, "写邮件…", !working}}});
}
}  // namespace

std::vector<AccountItem> AccountItems(const AccountView& view, service::WallTime now) {
  std::vector<AccountItem> items;
  const auto& state = view.state;
  const bool working = view.action != AccountAction::kNone || state.busy;
  const AccountItem::Button retry{AccountCommand::kRetry, "重试", !working};
  if (view.failed) return {Problem(text::Message(service::ServiceError::StoreLocked(), true), {retry})};
  if (!state.loaded && !state.error && state.phase == Phase::SignedOut) return items;
  if (state.phase != Phase::SignedIn) {
    if (state.account_deleted) items.push_back({Kind::kCard, "账号已注销", "本机的词库和设置没有变化。"});
    if (state.error) items.push_back(Problem(text::Message(*state.error, true), state.loaded ? std::vector<AccountItem::Button>{} : std::vector{retry}));
    const bool waiting = state.phase == Phase::SigningIn;
    AccountItem card{Kind::kCard, "登录犀术IME 账号", "登录后直接能用犀术AI，不用填 API Key。\n\n" + text::SignedOutNote(true)};
    card.buttons = {{AccountCommand::kSignIn, waiting ? "正在等待浏览器里的登录…" : "登录或注册…", !working && !waiting}};
    if (waiting) card.buttons.push_back({AccountCommand::kCancelSignIn, "取消", true});
    items.push_back(std::move(card));
    return items;
  }
  if (state.error) items.push_back(Problem(text::Message(*state.error, true), {retry}));
  const bool password = !state.credentials || state.credentials->HasPassword();
  items.push_back(Heading("账号"));
  AccountItem account{Kind::kRow, password ? "邮箱" : "账号", state.credentials ? state.credentials->DisplayName() : ""};
  if (!view.account_page.empty()) {
    account.detail = "在 " + view.host + (password ? " 上修改密码" : " 上添加邮箱和密码");
    account.buttons = {{AccountCommand::kManage, "在浏览器里管理…", !working}};
  }
  items.push_back(std::move(account));
  // Members only: nobody else is told that there is such a thing.
  if (view.membership)
    items.push_back({Kind::kRow, "会员", text::MembershipValidity(*view.membership, true), text::MembershipAiBenefit(view.membership, true).value_or("")});
  ServiceAiItems(view, working, now, &items);
  items.push_back(Heading("退出与注销"));
  items.push_back({Kind::kRow, "退出登录", {}, kSignOutConsequences, false, {}, {{AccountCommand::kSignOut, "退出登录…", !working}}});
  items.push_back({Kind::kRow, "注销账号", {}, "永久删除这个账号", false, {}, {{AccountCommand::kDeleteAccount, "注销账号…", !working}}});
  return items;
}

namespace {
bool AskWithBox(HWND owner, const std::string& title, const std::string& detail) {
  return MessageBoxW(owner, Wide(detail).c_str(), Wide(title).c_str(), MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2) == IDOK;
}
void TellWithBox(HWND owner, const std::string& title, const std::string& detail) {
  MessageBoxW(owner, Wide(detail).c_str(), Wide(title).c_str(), MB_OK | MB_ICONINFORMATION);
}

// Says what goes for good, and asks for the password once more. An account without one is
// deleted on the service's page; this window sends the user there and then looks.
class DeletionWindow final : public ToolWindow {
 public:
  static constexpr const wchar_t* kName = L"Rimes.AccountDeletion";
  enum : int { kConsequences = 1, kSteps, kPasswordLabel, kPassword, kProblem, kCancel, kDelete, kOpenPage, kDeleted };
  DeletionWindow(AccountPageActions actions, bool password) : actions_(std::move(actions)), password_(password) {}

  void Update(const AccountView& view) {
    if (view.state.phase != Phase::SignedIn) { if (window_) DestroyWindow(window_); return; }
    working_ = view.action != AccountAction::kNone || view.state.busy;
    page_ = view.account_page;
    Refresh();
  }
  void Failed(const std::string& message) { problem_ = Wide(message); Text(kProblem, problem_); }

 private:
  void Build() override {
    Label(kConsequences, Wide(text::DeleteConsequences(true)).c_str());
    if (password_) {
      Label(kPasswordLabel, L"密码");
      SendMessageW(Add(L"EDIT", L"", kPassword, WS_TABSTOP | WS_BORDER | ES_PASSWORD | ES_AUTOHSCROLL), EM_LIMITTEXT, 1024, 0);
    } else {
      Label(kSteps, Wide(text::DeleteOnSiteSteps(true)).c_str());
      Button(kOpenPage, L"打开账号页");
    }
    Label(kProblem);
    Button(kCancel, L"取消");
    Button(password_ ? kDelete : kDeleted, password_ ? L"永久注销" : L"我已注销");
    Refresh();
  }
  void Arrange(int width, int height) override {
    const int inner = width - 40, buttons = height - 50;
    Place(kConsequences, 20, 18, inner, 60);
    if (password_) {
      Place(kPasswordLabel, 20, 89, 40, 22);
      Place(kPassword, 64, 84, inner - 44, 28);
      Place(kProblem, 20, 122, inner, buttons - 128);
    } else {
      Place(kSteps, 20, 84, inner, 62);
      Place(kProblem, 20, 152, inner, buttons - 158);
      Place(kOpenPage, 20, buttons, 104, 30);
    }
    Place(kCancel, width - 212, buttons, 84, 30);
    Place(password_ ? kDelete : kDeleted, width - 120, buttons, 100, 30);
  }
  void Command(int id, int code) override {
    if (id == kPassword && code == EN_CHANGE) { Refresh(); return; }
    if (code != BN_CLICKED) return;
    if (id == kCancel) PostMessageW(window_, WM_CLOSE, 0, 0);
    if (id == kOpenPage && actions_.open) actions_.open(page_);
    if (id == kDelete) Confirm();
    if (id == kDeleted && !working_) { Failed(""); if (actions_.confirm_deleted) actions_.confirm_deleted(); }
  }
  bool KeyDown(HWND control, unsigned key) override {
    if (key != VK_RETURN || control != Item(kPassword)) return false;
    Confirm();
    return true;
  }
  std::optional<LRESULT> Message(UINT message, WPARAM wparam, LPARAM lparam) override {
    if (message == WM_CTLCOLORSTATIC && reinterpret_cast<HWND>(lparam) == Item(kProblem) && background_) {
      const auto dc = reinterpret_cast<HDC>(wparam);
      SetBkColor(dc, ui::ToColorRef(Colors().settings_background));
      SetTextColor(dc, ui::ToColorRef(Colors().danger_text));
      return reinterpret_cast<LRESULT>(background_);
    }
    if (message == WM_DESTROY && password_) SetWindowTextW(Item(kPassword), L"");
    return std::nullopt;
  }
  void Refresh() {
    if (!window_) return;
    if (password_) {
      Enable(kDelete, !working_ && GetWindowTextLengthW(Item(kPassword)) > 0);
      EnableWindow(Item(kPassword), !working_);
    } else Enable(kDeleted, !working_);
  }
  void Confirm() {
    const int size = GetWindowTextLengthW(Item(kPassword));
    if (working_ || size <= 0 || !actions_.delete_account) return;
    Failed("");
    std::wstring typed(static_cast<std::size_t>(size) + 1, L'\0');
    typed.resize(static_cast<std::size_t>(GetWindowTextW(Item(kPassword), typed.data(), size + 1)));
    std::string plain;
    try { plain = Utf8(typed); } catch (...) {}
    SecureZeroMemory(typed.data(), typed.size() * sizeof(wchar_t));
    if (!plain.empty()) actions_.delete_account(std::move(plain));
  }

  AccountPageActions actions_;
  const bool password_;
  bool working_ = false;
  std::string page_;
  std::wstring problem_;
};
std::shared_ptr<DeletionWindow> OpenDeletion() {
  return std::dynamic_pointer_cast<DeletionWindow>(ToolWindow::Find(DeletionWindow::kName));
}
}  // namespace

struct AccountPage::Impl : std::enable_shared_from_this<AccountPage::Impl> {
  static constexpr int kScrollbar = 7200, kTooltip = 7201;
  static constexpr float kPadding = 14, kTitleWidth = 180, kButtonHeight = 28, kSwitchWidth = 40;
  struct Placed { ui::DipRect box, title, text; std::size_t item = 0; };

  HWND hwnd = nullptr, scrollbar = nullptr, tooltip = nullptr;
  AccountPageActions actions;
  bool visible = false, stale = true;
  float width = 650, height = 480, total = 0, scroll = 0;
  unsigned dpi = 96;
  ui::ThemeId theme = ui::DefaultThemeId();
  ui::SettingsFonts fonts;
  std::vector<AccountItem> items;
  std::vector<Placed> placed;
  std::map<int, HWND> controls;
  std::map<int, ui::DipRect> positions;
  std::map<int, std::wstring> tips;
  int focused = 0;

  explicit Impl(AccountPageActions given) : actions(std::move(given)) {
    if (!actions.ask) actions.ask = AskWithBox;
    if (!actions.tell) actions.tell = TellWithBox;
  }
  ~Impl() {
    if (IsWindow(hwnd)) DestroyWindow(hwnd);
    fonts.Release();
  }
  void Create(HWND parent) {
    WNDCLASSW wc{};
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpfnWndProc = Procedure;
    wc.lpszClassName = L"Rimes.AccountPage";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, L"账号", WS_CHILD | WS_CLIPCHILDREN, 0, 0, 1, 1,
                           parent, nullptr, wc.hInstance, this);
    scrollbar = CreateWindowExW(0, L"SCROLLBAR", L"页面滚动", WS_CHILD | SBS_VERT, 0, 0, 1, 1, hwnd,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(kScrollbar)), wc.hInstance, nullptr);
    tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0,
                              hwnd, nullptr, wc.hInstance, nullptr);
  }

  int Px(float value) const { return static_cast<int>(std::lround(value * static_cast<float>(dpi) / 96)); }
  RECT Rect(const ui::DipRect& box) const { return {Px(box.left), Px(box.top - scroll), Px(box.right), Px(box.bottom - scroll)}; }
  const ui::ThemePalette& Palette() const { return ui::Palette(theme); }
  float TextWidth(const std::wstring& value) const {
    const auto dc = GetDC(hwnd); const auto old = SelectObject(dc, fonts.body);
    SIZE size{}; GetTextExtentPoint32W(dc, value.c_str(), static_cast<int>(value.size()), &size);
    SelectObject(dc, old); ReleaseDC(hwnd, dc);
    return std::ceil(static_cast<float>(size.cx) * 96 / static_cast<float>(dpi));
  }
  float TextHeight(const std::wstring& value, float available) const {
    if (value.empty()) return 0;
    const auto dc = GetDC(hwnd); const auto old = SelectObject(dc, fonts.body);
    RECT box{0, 0, Px(available), 0};
    DrawTextW(dc, value.c_str(), -1, &box, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old); ReleaseDC(hwnd, dc);
    return std::ceil(static_cast<float>(box.bottom) * 96 / static_cast<float>(dpi));
  }

  float Put(const AccountItem::Button& button, float left, float middle, bool is_switch, const AccountItem& item) {
    const int id = ControlId(button.command);
    const auto title = Wide(button.title);
    const float size = is_switch ? kSwitchWidth : TextWidth(title) + (button.command == AccountCommand::kPrivacy ? 4.f : 26.f);
    auto& control = controls[id];
    if (!control) {
      control = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1, hwnd,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
      SetWindowSubclass(control, ButtonProcedure, 1, reinterpret_cast<DWORD_PTR>(this));
    }
    // What a screen reader says. A switch shows its state only as a picture.
    const auto name = is_switch ? title + (*item.on ? L"，已打开" : L"，已关闭") : title;
    wchar_t now[256]{}; GetWindowTextW(control, now, 256);
    if (name != now) { SetWindowTextW(control, name.c_str()); InvalidateRect(control, nullptr, FALSE); }
    if ((IsWindowEnabled(control) != FALSE) != button.enabled) {
      if (!button.enabled && GetFocus() == control) { focused = id; SetFocus(hwnd); }
      EnableWindow(control, button.enabled);
      InvalidateRect(control, nullptr, FALSE);
    }
    positions[id] = {left, middle - kButtonHeight / 2, left + size, middle + kButtonHeight / 2};
    return size;
  }

  void Build() {
    fonts.Ensure(dpi);
    placed.clear(); positions.clear();
    const float right = width - 18;
    float y = 0;
    for (std::size_t index = 0; index < items.size(); ++index) {
      const auto& item = items[index];
      Placed place;
      place.item = index;
      if (item.kind == Kind::kHeading) {
        if (y > 0) y += 12;
        place.box = place.title = {0, y, right, y + 24};
        y += 30;
      } else if (item.kind == Kind::kCard) {
        const float inner = right - 2 * kPadding;
        float at = y + kPadding;
        if (!item.title.empty()) { place.title = {kPadding, at, kPadding + inner, at + 22}; at += 28; }
        const float lines = TextHeight(Wide(item.text), inner);
        place.text = {kPadding, at, kPadding + inner, at + lines};
        at += lines;
        if (!item.buttons.empty()) {
          at += 12;
          float left = kPadding;
          for (const auto& button : item.buttons) left += Put(button, left, at + kButtonHeight / 2, false, item) + 8;
          at += kButtonHeight;
        }
        place.box = {0, y, right, at + kPadding};
        y = place.box.bottom + 8;
      } else {
        // From the right: the button or switch, something to read, then what is left for the text.
        float edge = right - kPadding;
        std::vector<std::pair<const AccountItem::Button*, float>> row;
        for (const auto& button : item.buttons) { edge -= item.on ? kSwitchWidth : TextWidth(Wide(button.title)) + 26; row.push_back({&button, edge}); edge -= 10; }
        if (item.link) { edge -= TextWidth(Wide(item.link->title)) + 4; row.push_back({&*item.link, edge}); edge -= 10; }
        const float start = kPadding + kTitleWidth;
        const float lines = TextHeight(Wide(item.text), (std::max)(80.f, edge - start));
        const float size = (std::max)(44.f, lines + 24);
        const float middle = y + size / 2;
        for (const auto& [button, left] : row) Put(*button, left, middle, item.on && button != (item.link ? &*item.link : nullptr), item);
        place.box = {0, y, right, y + size};
        place.title = {kPadding, y, item.text.empty() ? edge : start - 8, y + size};
        place.text = {start, middle - lines / 2, (std::max)(start + 80, edge), middle + lines / 2 + 1};
        y += size + 6;
      }
      placed.push_back(place);
    }
    total = y;
    stale = false;
    ShowControls();
    InvalidateRect(hwnd, nullptr, FALSE);
    // Where the keyboard was before its button had to wait.
    if (focused && GetFocus() == hwnd && positions.contains(focused) && IsWindowEnabled(controls[focused])) {
      SetFocus(controls[focused]); focused = 0;
    }
  }
  void ShowControls() {
    scroll = (std::clamp)(scroll, 0.f, (std::max)(0.f, total - height));
    for (auto [id, control] : controls) {
      if (!positions.contains(id)) {
        if (GetFocus() == control) SetFocus(hwnd);
        ShowWindow(control, SW_HIDE);
        continue;
      }
      const auto box = Rect(positions[id]);
      SetWindowPos(control, nullptr, box.left, box.top, box.right - box.left, box.bottom - box.top,
                   SWP_NOACTIVATE | SWP_NOZORDER | SWP_SHOWWINDOW);
    }
    SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS, 0, (std::max)(0, static_cast<int>(total) - 1),
                    static_cast<UINT>(height), static_cast<int>(scroll), 0};
    SetScrollInfo(scrollbar, SB_CTL, &info, TRUE);
    SetWindowPos(scrollbar, HWND_TOP, Px(width - 12), 0, Px(12), Px(height), SWP_NOACTIVATE);
    ShowWindow(scrollbar, total > height ? SW_SHOWNA : SW_HIDE);
    for (const auto& [id, value] : tips) {
      TOOLINFOW tool{sizeof(tool), 0, hwnd, static_cast<UINT_PTR>(id)};
      SendMessageW(tooltip, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    }
    tips.clear();
    SendMessageW(tooltip, TTM_SETMAXTIPWIDTH, 0, Px(360));
    for (const auto& place : placed) {
      const auto& item = items[place.item];
      if (item.detail.empty()) continue;
      const int id = static_cast<int>(place.item) + 1;
      auto& value = tips[id] = Wide(item.detail);
      TOOLINFOW tool{sizeof(tool), TTF_SUBCLASS, hwnd, static_cast<UINT_PTR>(id), Rect(place.box), nullptr, value.data()};
      SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    }
  }
  void ScrollTo(float next) {
    scroll = next;
    ShowControls();
    InvalidateRect(hwnd, nullptr, FALSE);
  }

  void Refresh() {
    const auto deletion = OpenDeletion();
    if ((!visible && !deletion) || !actions.view || !IsWindow(hwnd)) return;
    const auto keep = shared_from_this();
    const auto view = actions.view();
    if (visible) {
      auto next = AccountItems(view, service::Now());
      if (stale || next != items) { items = std::move(next); Build(); }
    }
    if (deletion) deletion->Update(view);
    if (!actions.outcomes) return;
    for (const auto& outcome : actions.outcomes()) {
      if (!IsWindow(hwnd)) return;
      switch (outcome.action) {
        case AccountAction::kDeleteAccount:
        case AccountAction::kConfirmDeleted:
          if (outcome.done || outcome.message.empty()) break;
          if (deletion && deletion->window()) deletion->Failed(outcome.message);
          else Tell("没有注销", outcome.message);
          break;
        case AccountAction::kImprove:
          if (!outcome.done && !outcome.message.empty()) Tell(outcome.wanted ? "没有打开" : "没有关掉", outcome.message);
          break;
        case AccountAction::kForgetConversations:
          if (outcome.done) { const auto done = text::ConversationsDeleted(true); Tell(done.first, done.second); }
          else if (!outcome.message.empty()) Tell("没有删除", outcome.message);
          break;
        default: break;
      }
    }
  }
  HWND Owner() const { return GetAncestor(hwnd, GA_ROOT); }
  void Tell(const std::string& title, const std::string& detail) { actions.tell(Owner(), title, detail); }
  bool Ask(const std::string& title, const std::string& detail) { return actions.ask(Owner(), title, detail) && IsWindow(hwnd); }

  void Command(AccountCommand command) {
    const auto keep = shared_from_this();
    const auto call = [](const std::function<void()>& action) { if (action) action(); };
    const auto view = actions.view ? actions.view() : AccountView{};
    switch (command) {
      case AccountCommand::kSignIn: call(actions.sign_in); break;
      case AccountCommand::kCancelSignIn: call(actions.cancel_sign_in); break;
      case AccountCommand::kRetry: call(actions.retry); break;
      case AccountCommand::kManage: if (actions.open) actions.open(view.account_page); break;
      case AccountCommand::kPrivacy: if (actions.open) actions.open(view.privacy_page); break;
      case AccountCommand::kUseServiceAi: call(actions.use_service_ai); break;
      case AccountCommand::kImprove:
        if (const auto stored = view.state.Improvement(); stored && actions.improve) actions.improve(!*stored);
        break;
      case AccountCommand::kForgetConversations: {
        const auto question = text::DeleteConversationsQuestion(true);
        if (Ask(question.first, question.second)) call(actions.forget_conversations);
        break;
      }
      case AccountCommand::kReport:
        // An empty mail: what was asked and answered is left for the user to add.
        if (!actions.open || !actions.open(std::string("mailto:") + kContact + "?subject=%E4%B8%BE%E6%8A%A5%E7%8A%80%E6%9C%AFAI%20%E7%9A%84%E5%9B%9E%E7%AD%94"))
          Tell("没有可用的邮件 App", std::string("请把问题和回答写信发到 ") + kContact + "。");
        break;
      case AccountCommand::kSignOut:
        if (Ask("退出登录？", kSignOutConsequences)) call(actions.sign_out);
        break;
      case AccountCommand::kDeleteAccount: {
        if (!OpenDeletion()) {
          const bool password = !view.state.credentials || view.state.credentials->HasPassword();
          const auto window = std::make_shared<DeletionWindow>(actions, password);
          window->Open(Owner(), DeletionWindow::kName, L"注销账号", {460, password ? 260 : 290, 460, password ? 260 : 290}, theme);
        }
        if (const auto window = OpenDeletion()) { window->Show(theme); window->Update(view); }
        break;
      }
      case AccountCommand::kCount: break;
    }
    Refresh();
  }

  void Paint(HDC target) {
    RECT client{}; GetClientRect(hwnd, &client);
    if (client.right <= 0 || client.bottom <= 0) return;
    const auto dc = CreateCompatibleDC(target);
    const auto bitmap = CreateCompatibleBitmap(target, client.right, client.bottom);
    const auto previous = SelectObject(dc, bitmap);
    const auto& p = Palette();
    ui::FillRectColor(dc, client, ui::ToColorRef(p.settings_background));
    SetBkMode(dc, TRANSPARENT);
    const auto draw = [&](const std::string& value, const ui::DipRect& box, HFONT font, std::uint32_t color, UINT format) {
      if (value.empty()) return;
      auto area = Rect(box);
      SelectObject(dc, font); SetTextColor(dc, ui::ToColorRef(color));
      DrawTextW(dc, Wide(value).c_str(), -1, &area, format | DT_NOPREFIX);
    };
    for (const auto& place : placed) {
      const auto& item = items[place.item];
      if (item.kind == Kind::kHeading) {
        draw(item.title, place.title, fonts.title, p.text_secondary, DT_SINGLELINE | DT_VCENTER);
        continue;
      }
      const auto box = Rect(place.box);
      ui::FillRoundRect(dc, box, Px(10), ui::ToColorRef(p.surface_secondary));
      ui::StrokeRoundRect(dc, box, Px(10), ui::ToColorRef(item.problem ? p.warning_border : p.border));
      if (item.kind == Kind::kCard) {
        draw(item.title, place.title, fonts.sidebar, p.text_primary, DT_SINGLELINE | DT_VCENTER);
        draw(item.text, place.text, fonts.body, item.problem ? p.warning_text : p.text_secondary, DT_WORDBREAK);
      } else {
        draw(item.title, place.title, fonts.body, p.text_primary, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        draw(item.text, place.text, fonts.body, p.text_secondary, DT_WORDBREAK);
      }
    }
    BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, previous); DeleteObject(bitmap); DeleteDC(dc);
  }
  void DrawButton(const DRAWITEMSTRUCT& draw) {
    const auto& p = Palette();
    const auto command = static_cast<AccountCommand>(static_cast<int>(draw.CtlID) - 7300);
    const bool disabled = (draw.itemState & ODS_DISABLED) != 0, focus = (draw.itemState & ODS_FOCUS) != 0;
    auto box = draw.rcItem;
    ui::FillRectColor(draw.hDC, box, ui::ToColorRef(p.surface_secondary));
    if (command == AccountCommand::kImprove) {
      bool on = false;
      for (const auto& item : items) if (item.on) on = *item.on;
      const int middle = (box.top + box.bottom) / 2;
      const RECT track{box.right - Px(36), middle - Px(10), box.right, middle + Px(10)};
      ui::FillRoundRect(draw.hDC, track, Px(10), ui::ToColorRef(on ? p.accent : p.border_strong));
      const int left = on ? track.right - Px(18) : track.left + Px(2);
      ui::FillRoundRect(draw.hDC, {left, track.top + Px(2), left + Px(16), track.bottom - Px(2)}, Px(8), RGB(255, 255, 255));
      if (focus) DrawFocusRect(draw.hDC, &box);
      return;
    }
    const bool link = command == AccountCommand::kPrivacy, first = command == AccountCommand::kSignIn && !disabled;
    if (!link) {
      ui::FillRoundRect(draw.hDC, box, Px(6), ui::ToColorRef(first ? p.accent : draw.itemState & ODS_SELECTED ? p.surface_tertiary : p.surface));
      ui::StrokeRoundRect(draw.hDC, box, Px(6), ui::ToColorRef(focus ? (first ? p.text_primary : p.accent) : p.border));
    } else if (focus) DrawFocusRect(draw.hDC, &box);
    wchar_t title[256]{}; GetWindowTextW(draw.hwndItem, title, 256);
    const auto old = SelectObject(draw.hDC, fonts.body);
    SetBkMode(draw.hDC, TRANSPARENT);
    SetTextColor(draw.hDC, ui::ToColorRef(disabled ? p.text_muted : link ? p.accent_text : first ? p.accent_foreground : p.text_primary));
    DrawTextW(draw.hDC, title, -1, &box, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(draw.hDC, old);
  }

  static LRESULT CALLBACK ButtonProcedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam, UINT_PTR id, DWORD_PTR value) {
    auto* self = reinterpret_cast<Impl*>(value);
    if (message == WM_NCDESTROY) RemoveWindowSubclass(window, ButtonProcedure, id);
    if (message == WM_SETFOCUS) {
      self->focused = 0;
      const auto at = self->positions.find(GetDlgCtrlID(window));
      if (at != self->positions.end()) {
        if (at->second.bottom + 12 > self->scroll + self->height) self->ScrollTo(at->second.bottom + 12 - self->height);
        else if (at->second.top - 12 < self->scroll) self->ScrollTo(at->second.top - 12);
      }
    }
    return DefSubclassProc(window, message, wparam, lparam);
  }
  static LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
      self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
      SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(window, message, wparam, lparam);
    switch (message) {
      case WM_ERASEBKGND: return 1;
      case WM_PRINTCLIENT: self->Paint(reinterpret_cast<HDC>(wparam)); return 0;
      case WM_PAINT: {
        PAINTSTRUCT paint{};
        self->Paint(BeginPaint(window, &paint));
        EndPaint(window, &paint);
        return 0;
      }
      case WM_COMMAND: {
        const int command = static_cast<int>(LOWORD(wparam)) - 7300;
        if (HIWORD(wparam) == BN_CLICKED && lparam && command >= 0 && command < static_cast<int>(AccountCommand::kCount) &&
            IsWindowEnabled(reinterpret_cast<HWND>(lparam)))
          try { self->Command(static_cast<AccountCommand>(command)); } catch (...) {}
        return 0;
      }
      case WM_DRAWITEM: {
        const auto* draw = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
        if (draw->CtlType != ODT_BUTTON) break;
        self->DrawButton(*draw);
        return TRUE;
      }
      case WM_MOUSEWHEEL:
        self->ScrollTo(self->scroll - static_cast<float>(GET_WHEEL_DELTA_WPARAM(wparam)) / WHEEL_DELTA * 70);
        return 0;
      case WM_VSCROLL: {
        SCROLLINFO info{sizeof(info), SIF_TRACKPOS};
        GetScrollInfo(self->scrollbar, SB_CTL, &info);
        float next = self->scroll;
        switch (LOWORD(wparam)) {
          case SB_THUMBTRACK: case SB_THUMBPOSITION: next = static_cast<float>(info.nTrackPos); break;
          case SB_TOP: next = 0; break;
          case SB_BOTTOM: next = self->total; break;
          case SB_LINEUP: next -= 32; break;
          case SB_LINEDOWN: next += 32; break;
          case SB_PAGEUP: next -= self->height - 32; break;
          case SB_PAGEDOWN: next += self->height - 32; break;
        }
        self->ScrollTo(next);
        return 0;
      }
    }
    return DefWindowProcW(window, message, wparam, lparam);
  }
};

AccountPage::AccountPage(HWND parent, AccountPageActions actions) : impl_(std::make_shared<Impl>(std::move(actions))) {
  impl_->Create(parent);
}
AccountPage::~AccountPage() {
  if (const auto deletion = OpenDeletion(); deletion && deletion->window()) DestroyWindow(deletion->window());
  if (IsWindow(impl_->hwnd)) DestroyWindow(impl_->hwnd);
}
HWND AccountPage::window() const { return impl_->hwnd; }
bool AccountPage::Owns(HWND window) const { return window == impl_->hwnd || IsChild(impl_->hwnd, window); }
void AccountPage::Refresh() { try { impl_->Refresh(); } catch (...) {} }
void AccountPage::Layout(bool shown, const ui::DipRect& body, unsigned dpi, ui::ThemeId theme) {
  auto& s = *impl_;
  if (!shown) {
    s.visible = false;
    ShowWindow(s.hwnd, SW_HIDE);
    return;
  }
  const bool appears = !s.visible;
  s.visible = s.stale = true;
  s.dpi = dpi; s.theme = theme;
  s.width = body.width(); s.height = body.height();
  if (appears) s.scroll = 0;
  SetWindowPos(s.hwnd, nullptr, s.Px(body.left), s.Px(body.top), s.Px(body.width()), s.Px(body.height()),
               SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
  if (appears && s.actions.shown) s.actions.shown();
  Refresh();
}
}  // namespace rimes::windows::workbench
