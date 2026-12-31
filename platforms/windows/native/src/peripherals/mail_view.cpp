// MailCore headers come first: <windows.h> defines a SendMessage macro that
// would rename rimes::mail::SendMessage. Win32 calls below use SendMessageW.
#include "charset.hpp"
#include "compose.hpp"
#include "mail_platform.hpp"
#include "mail_service.hpp"
#include "mail_store.hpp"
#include "mime.hpp"
#include "text_util.hpp"

#include "mail_view.hpp"
#undef SendMessage

#include <commctrl.h>

#include <algorithm>
#include <atomic>
#include <ctime>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <thread>
#include <vector>

#include "appearance.hpp"

namespace rimes::windows::peripherals {
namespace {
namespace mc = rimes::mail;

constexpr int kRecentLimit = 50;
constexpr int kMaximumRows = 300;
constexpr UINT kRefreshSeconds = 300;
constexpr UINT_PTR kRefreshTimer = 1;
constexpr int kSideWidth = 284;

enum Control : int {
  kSearch = 1001,
  kAccountFilter,
  kAll,
  kUnread,
  kList,
  kRefresh,
  kAccounts,
  kReply = 1020,
  kReplyAll,
  kCopy,
  kStage,
  kNew,
  kReader = 1030,
  kFrom = 1040,
  kTo,
  kCc,
  kSubject,
  kBody,
  kSend,
  kCancel,
  kAddress = 1050,
  kPassword,
  kImap,
  kSmtp,
  kAdd,
  kAccountList,
  kRemove,
  kReauthorize
};

UINT RunMessage() {
  static const UINT message = RegisterWindowMessageW(L"XSIME.Peripheral.Mail.Run");
  return message;
}

std::wstring W(const std::string& text) {
  try {
    return workbench::Wide(text);
  } catch (...) {
    try {
      return workbench::Wide(mc::LossyUtf8(text));
    } catch (...) {
      return {};
    }
  }
}

std::string U(const std::wstring& text) {
  try {
    return workbench::Utf8(text);
  } catch (...) {
    return {};
  }
}

std::wstring Text(HWND control) {
  const int length = GetWindowTextLengthW(control);
  std::wstring value(static_cast<std::size_t>(length) + 1, L'\0');
  GetWindowTextW(control, value.data(), length + 1);
  value.resize(static_cast<std::size_t>(length));
  return value;
}

// EDIT controls need CRLF; MailCore uses LF.
std::wstring ForEdit(const std::string& text) {
  std::string normalized = mc::ReplaceAll(text, "\r\n", "\n");
  return W(mc::ReplaceAll(std::move(normalized), "\n", "\r\n"));
}

std::string FromEdit(HWND control) {
  return mc::ReplaceAll(U(Text(control)), "\r\n", "\n");
}

std::tm Local(std::int64_t seconds) {
  const std::time_t when = static_cast<std::time_t>(seconds);
  std::tm local{};
  localtime_s(&local, &when);
  return local;
}

std::wstring ShortTime(std::int64_t seconds) {
  if (seconds <= 0) return {};
  const auto now = Local(static_cast<std::int64_t>(std::time(nullptr)));
  const auto when = Local(seconds);
  wchar_t text[32]{};
  if (now.tm_year == when.tm_year && now.tm_yday == when.tm_yday)
    swprintf_s(text, L"%02d:%02d", when.tm_hour, when.tm_min);
  else if (now.tm_year == when.tm_year)
    swprintf_s(text, L"%02d-%02d", when.tm_mon + 1, when.tm_mday);
  else
    swprintf_s(text, L"%04d-%02d-%02d", when.tm_year + 1900, when.tm_mon + 1, when.tm_mday);
  return text;
}

std::wstring LongTime(std::int64_t seconds) {
  if (seconds <= 0) return {};
  const auto when = Local(seconds);
  wchar_t text[32]{};
  swprintf_s(text, L"%04d-%02d-%02d %02d:%02d", when.tm_year + 1900, when.tm_mon + 1,
             when.tm_mday, when.tm_hour, when.tm_min);
  return text;
}

int LocalOffsetMinutes() {
  TIME_ZONE_INFORMATION zone{};
  const DWORD state = GetTimeZoneInformation(&zone);
  long bias = zone.Bias;
  if (state == TIME_ZONE_ID_DAYLIGHT) bias += zone.DaylightBias;
  else if (state == TIME_ZONE_ID_STANDARD) bias += zone.StandardBias;
  return static_cast<int>(-bias);
}

std::string FormatRecipients(const std::vector<mc::Address>& list) {
  std::string text;
  for (const auto& address : list) {
    if (!text.empty()) text += ", ";
    text += address.name.empty() || address.name == address.address
                ? address.address
                : address.name + " <" + address.address + ">";
  }
  return text;
}

std::wstring OneLine(std::wstring text) {
  for (auto& c : text)
    if (c == L'\r' || c == L'\n' || c == L'\t') c = L' ';
  return text;
}

class MemorySecrets final : public mc::SecretStore {
 public:
  void Save(const std::string& id, const std::string&, const std::string& secret) override {
    std::lock_guard<std::mutex> lock(mutex_);
    values_[id] = secret;
  }
  std::optional<std::string> Load(const std::string& id) override {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto found = values_.find(id);
    if (found == values_.end()) return std::nullopt;
    return found->second;
  }
  void Remove(const std::string& id) override {
    std::lock_guard<std::mutex> lock(mutex_);
    values_.erase(id);
  }

 private:
  std::mutex mutex_;
  std::map<std::string, std::string> values_;
};

std::string Describe(const std::exception& failure) {
  if (const auto* mail = dynamic_cast<const mc::MailError*>(&failure)) return mail->Describe();
  return failure.what();
}
}  // namespace

struct MailView::Impl {
  struct Label {
    RECT rect;
    std::wstring text;
    int size;
    bool secondary;
    bool bold;
    bool wrap;
  };

  HWND parent;
  HWND hwnd = nullptr;
  Options options;
  Callbacks callbacks;
  mc::MailStore store;
  std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
  std::map<int, HWND> controls;
  ui::ThemeId theme = ui::ThemeId::kNight;
  unsigned dpi = 96;
  HFONT font = nullptr;
  bool enabled = false, active = false, unread_only = false;
  bool adding = false, sending = false, receiving = false;
  std::set<std::string> syncing, loading;
  std::string selected, account_filter, page = "empty", feedback, setup_feedback;
  std::string compose_account, compose_in_reply_to;
  std::vector<std::string> compose_references, account_ids;
  std::vector<mc::MessageSummary> rows;
  std::vector<Label> labels;
  bool rendering = false;

  Impl(HWND owner, Options opts, Callbacks calls)
      : parent(owner), options(std::move(opts)), callbacks(std::move(calls)), store(options.root) {
    mail::InitializeMailCore();
    if (!options.secrets)
      options.secrets = options.offline ? std::shared_ptr<mc::SecretStore>(std::make_shared<MemorySecrets>())
                                        : mail::CredentialStore();
    if (!options.transports) options.transports = mail::TransportFactory();
    try {
      store.Load();
    } catch (...) {
    }
  }

  ~Impl() { alive->store(false); }

  HWND C(int id) const {
    const auto found = controls.find(id);
    return found == controls.end() ? nullptr : found->second;
  }
  int S(int value) const { return MulDiv(value, static_cast<int>(dpi), 96); }

  // MARK: Construction

  void Create(int id) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = Proc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"XSIME.Peripheral.Mail";
    RegisterClassW(&wc);
    hwnd = CreateWindowExW(WS_EX_CONTROLPARENT, wc.lpszClassName, L"邮箱",
                           WS_CHILD | WS_CLIPCHILDREN | WS_TABSTOP, 0, 0, 1, 1, parent,
                           reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), wc.hInstance, this);
    if (!hwnd) throw std::runtime_error("无法创建邮箱视图。");
    auto make = [&](int control, const wchar_t* cls, const wchar_t* title, DWORD style,
                    DWORD extended = 0) {
      controls[control] = CreateWindowExW(
          extended, cls, title, WS_CHILD | WS_TABSTOP | style, 0, 0, 1, 1, hwnd,
          reinterpret_cast<HMENU>(static_cast<INT_PTR>(control)), wc.hInstance, nullptr);
    };
    make(kSearch, L"EDIT", L"", ES_AUTOHSCROLL);
    SendMessageW(C(kSearch), EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索发件人或主题"));
    make(kAccountFilter, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL);
    make(kList, L"LISTBOX", L"",
         LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | WS_VSCROLL);
    make(kReader, L"EDIT", L"",
         ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL | ES_NOHIDESEL | WS_VSCROLL);
    make(kFrom, L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL);
    make(kTo, L"EDIT", L"", ES_AUTOHSCROLL);
    SendMessageW(C(kTo), EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"多个地址用逗号分隔"));
    make(kCc, L"EDIT", L"", ES_AUTOHSCROLL);
    SendMessageW(C(kCc), EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"可选"));
    make(kSubject, L"EDIT", L"", ES_AUTOHSCROLL);
    make(kBody, L"EDIT", L"", ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN | WS_VSCROLL);
    make(kAddress, L"EDIT", L"", ES_AUTOHSCROLL);
    SendMessageW(C(kAddress), EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"name@qq.com"));
    make(kPassword, L"EDIT", L"", ES_AUTOHSCROLL | ES_PASSWORD);
    SendMessageW(C(kPassword), EM_SETCUEBANNER, TRUE,
                 reinterpret_cast<LPARAM>(L"授权码 / 应用专用密码"));
    make(kImap, L"EDIT", L"", ES_AUTOHSCROLL);
    SendMessageW(C(kImap), EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"自动识别时可留空"));
    make(kSmtp, L"EDIT", L"", ES_AUTOHSCROLL);
    SendMessageW(C(kSmtp), EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"自动识别时可留空"));
    make(kAccountList, L"LISTBOX", L"", LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | WS_VSCROLL);
    for (auto [control, title] : std::vector<std::pair<int, const wchar_t*>>{
             {kAll, L"全部"},
             {kUnread, L"未读"},
             {kRefresh, L"收信"},
             {kAccounts, L"账户"},
             {kReply, L"回复"},
             {kReplyAll, L"全部回复"},
             {kCopy, L"复制"},
             {kStage, L"加入 Buffer"},
             {kNew, L"写邮件"},
             {kSend, L"发送"},
             {kCancel, L"取消"},
             {kAdd, L"验证并添加"},
             {kRemove, L"删除所选账户"},
             {kReauthorize, L"重新授权"}})
      make(control, L"BUTTON", title, BS_OWNERDRAW);
    SendMessageW(C(kSearch), EM_SETLIMITTEXT, 256, 0);
    SendMessageW(C(kBody), EM_SETLIMITTEXT, 1024 * 1024, 0);
    SendMessageW(C(kReader), EM_SETLIMITTEXT, 4 * 1024 * 1024, 0);
    RenderAll();
  }

  // MARK: Rendering

  std::vector<mc::MessageSummary> Rows() const {
    std::vector<mc::MessageSummary> result;
    const std::string needle = mc::Lower(U(Text(C(kSearch))));
    for (const auto& message : store.AllMessages()) {
      if (!account_filter.empty() && message.account_id != account_filter) continue;
      if (unread_only && message.seen) continue;
      if (!needle.empty() &&
          mc::Lower(message.subject + "\n" + message.from_name + "\n" + message.from_address)
                  .find(needle) == std::string::npos)
        continue;
      result.push_back(message);
      if (result.size() >= static_cast<std::size_t>(kMaximumRows)) break;
    }
    return result;
  }

  void RenderAll() {
    RenderAccounts();
    RenderList();
    RenderDetail();
  }

  void RenderAccounts() {
    rendering = true;
    auto* filter = C(kAccountFilter);
    SendMessageW(filter, CB_RESETCONTENT, 0, 0);
    SendMessageW(filter, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"全部账户"));
    if (!account_filter.empty() && !store.FindAccount(account_filter)) account_filter.clear();
    int current = 0, index = 1;
    for (const auto& account : store.Accounts()) {
      SendMessageW(filter, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(W(account.address).c_str()));
      if (account.id == account_filter) current = index;
      ++index;
    }
    SendMessageW(filter, CB_SETCURSEL, static_cast<WPARAM>(current), 0);

    auto* from = C(kFrom);
    SendMessageW(from, CB_RESETCONTENT, 0, 0);
    int from_index = -1;
    index = 0;
    for (const auto& account : store.Accounts()) {
      SendMessageW(from, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(W(account.address).c_str()));
      if (account.id == compose_account) from_index = index;
      ++index;
    }
    if (from_index < 0 && !store.Accounts().empty()) from_index = 0;
    SendMessageW(from, CB_SETCURSEL, static_cast<WPARAM>(from_index), 0);

    auto* list = C(kAccountList);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    account_ids.clear();
    for (const auto& account : store.Accounts()) {
      // A failed account is marked so the 重新授权 button has an obvious target.
      const auto* cache = store.Cache(account.id);
      const auto line = W(account.address + " · " + account.ProviderName() +
                          (cache && !cache->last_error.empty() ? " · 收信失败" : ""));
      SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
      account_ids.push_back(account.id);
    }
    rendering = false;
  }

  std::wstring StatusLine() const {
    if (store.Accounts().empty()) return L"添加邮箱账户后，这里会汇总各账户收件箱。";
    if (!syncing.empty()) return L"正在收信…";
    std::optional<std::int64_t> last;
    std::string error;
    for (const auto& account : store.Accounts())
      if (const auto* cache = store.Cache(account.id)) {
        if (cache->last_sync && (!last || *cache->last_sync > *last)) last = cache->last_sync;
        if (error.empty() && !cache->last_error.empty())
          error = account.address + "：" + cache->last_error;
      }
    if (!error.empty()) return W(error);
    return last ? L"上次收信 " + LongTime(*last) : L"尚未收信";
  }

  void RenderList() {
    rendering = true;
    rows = Rows();
    auto* list = C(kList);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int current = -1;
    for (std::size_t i = 0; i < rows.size(); ++i) {
      const auto& row = rows[i];
      const auto name = row.from_name.empty() ? row.from_address : row.from_name;
      const auto line = W(name + "，" + (row.subject.empty() ? "（无主题）" : row.subject) +
                          (row.seen ? "" : "，未读"));
      SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(line.c_str()));
      if (row.Id() == selected) current = static_cast<int>(i);
    }
    SendMessageW(list, LB_SETCURSEL, static_cast<WPARAM>(current), 0);
    rendering = false;
    for (auto [control, on] : {std::pair{kAll, !unread_only}, std::pair{kUnread, unread_only}})
      SetPropW(C(control), L"XSIME.Selected", reinterpret_cast<HANDLE>(static_cast<INT_PTR>(on ? 1 : 0)));
    Layout();
    if (callbacks.changed) callbacks.changed();
  }

  void RenderDetail() {
    const auto message = selected.empty() ? std::nullopt : store.Message(selected);
    if (page == "reader" && !message) page = "empty";
    if (page == "reader" && message) {
      const auto body = store.Body(*message);
      if (body) {
        std::string text = body->text.empty() ? "（这封邮件没有可显示的文字）" : body->text;
        if (body->truncated) text += "\n\n（正文较长，只显示了前 2 MB。）";
        SetWindowTextW(C(kReader), ForEdit(text).c_str());
      } else {
        SetWindowTextW(C(kReader), loading.count(message->Id()) ? L"正在下载正文…" : L"正文尚未下载。");
      }
    } else if (page != "reader") {
      SetWindowTextW(C(kReader), L"");
    }
    Layout();
  }

  std::optional<mc::MessageBody> SelectedBody() const {
    const auto message = selected.empty() ? std::nullopt : store.Message(selected);
    if (!message) return std::nullopt;
    return store.Body(*message);
  }

  void Layout() {
    if (!hwnd) return;
    RECT client{};
    GetClientRect(hwnd, &client);
    const int w = MulDiv(client.right, 96, static_cast<int>(dpi));
    const int h = MulDiv(client.bottom, 96, static_cast<int>(dpi));
    std::set<int> visible;
    labels.clear();
    auto place = [&](int control, int x, int y, int width, int height) {
      visible.insert(control);
      SetWindowPos(C(control), nullptr, S(x), S(y), S((std::max)(1, width)),
                   S((std::max)(1, height)), SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    };
    auto label = [&](int x, int y, int width, int height, std::wstring text, int size,
                     bool secondary, bool bold = false, bool wrap = false) {
      labels.push_back({RECT{x, y, x + width, y + height}, std::move(text), size, secondary, bold, wrap});
    };
    // Side list.
    const int side = (std::min)(kSideWidth, (std::max)(200, w * 2 / 5));
    label(16, 16, side - 140, 28, L"邮箱", 19, false, true);
    place(kRefresh, side - 120, 18, 50, 26);
    place(kAccounts, side - 64, 18, 50, 26);
    place(kSearch, 24, 64, side - 48, 22);
    int y = 100;
    if (store.Accounts().size() > 1) {
      place(kAccountFilter, 16, y, side - 32, 200);
      y += 32;
    }
    place(kAll, 16, y, (side - 40) / 2, 26);
    place(kUnread, 24 + (side - 40) / 2, y, (side - 40) / 2, 26);
    y += 34;
    label(16, y, side - 32, 34, StatusLine(), 11, true, false, true);
    y += 40;
    place(kList, 0, y, side, h - y);
    if (rows.empty())
      label(20, y + 12, side - 40, 60,
            store.Accounts().empty()       ? L"还没有邮箱账户。点「账户」添加。"
            : GetWindowTextLengthW(C(kSearch)) ? L"没有找到匹配的邮件。"
            : unread_only                   ? L"没有未读邮件。"
                                            : L"收件箱是空的。",
            11, true, false, true);

    // Main area.
    const int x0 = side + 1, width = w - x0;
    const int inner = x0 + 20, inner_width = width - 40;
    const auto message = selected.empty() ? std::nullopt : store.Message(selected);
    const auto body = message ? store.Body(*message) : std::nullopt;
    std::wstring heading = L"邮箱", meta;
    std::vector<std::pair<int, int>> tools;  // control, width
    if (page == "setup") {
      heading = L"邮箱账户";
      tools.push_back({kNew, 76});
    } else if (page == "compose") {
      heading = compose_in_reply_to.empty() ? L"写邮件" : L"回复";
      meta = L"以纯文本发送，并存入该账户的“已发送”。";
    } else if (page == "reader" && message) {
      heading = message->subject.empty() ? L"（无主题）" : W(message->subject);
      meta = W(message->from_name == message->from_address || message->from_name.empty()
                   ? message->from_address
                   : message->from_name + " <" + message->from_address + ">") +
             L" · " + LongTime(message->date);
      if (const auto* account = store.FindAccount(message->account_id))
        meta += L"\n收件账户 " + W(account->address);
      tools = {{kReply, 60}, {kReplyAll, 84}, {kCopy, 60}, {kStage, 96}};
    } else {
      tools.push_back({kNew, 76});
    }
    int right = w - 16;
    for (auto it = tools.rbegin(); it != tools.rend(); ++it) {
      right -= it->second;
      place(it->first, right, 18, it->second, 28);
      right -= 8;
    }
    label(inner, 14, (std::max)(40, right - inner), 26, OneLine(heading), 16, false, true);
    label(inner, 42, (std::max)(40, right - inner), 32, meta, 11, true, false, true);
    const int top = 84;
    if (page == "reader") {
      int bottom = h - 36;
      if (body) {
        std::wstring extra = body->was_html ? L"由 HTML 转为纯文本显示，未加载任何远程内容。" : L"";
        if (!body->attachments.empty()) {
          std::string names;
          for (const auto& name : body->attachments) names += (names.empty() ? "" : "、") + name;
          extra += (extra.empty() ? L"" : L"\n") + std::wstring(L"附件（未下载）：") + W(names);
        }
        if (!extra.empty()) {
          bottom -= 36;
          label(inner, bottom + 4, inner_width, 34, extra, 10, true, false, true);
        }
      }
      place(kReader, inner, top + 8, inner_width, bottom - top - 8);
    } else if (page == "compose") {
      int row = top + 12;
      for (auto [control, caption] : std::vector<std::pair<int, const wchar_t*>>{
               {kFrom, L"发件人"}, {kTo, L"收件人"}, {kCc, L"抄送"}, {kSubject, L"主题"}}) {
        label(inner, row + 3, 56, 20, caption, 11, true);
        place(control, inner + 64, row, inner_width - 64, control == kFrom ? 200 : 22);
        row += 34;
      }
      place(kBody, inner, row + 6, inner_width, h - row - 6 - 84);
      place(kCancel, w - 172, h - 70, 72, 28);
      place(kSend, w - 92, h - 70, 72, 28);
    } else if (page == "setup") {
      label(inner, top + 8, inner_width, 48,
            L"支持 QQ、网易 163/126/yeah、新浪、Gmail、阿里邮箱，以及阿里、腾讯、网易企业邮箱"
            L"（按域名的 MX 记录自动识别）。请使用邮箱网页里生成的授权码或应用专用密码，不要填写登录密码。",
            11, true, false, true);
      int row = top + 64;
      for (auto [control, caption] : std::vector<std::pair<int, const wchar_t*>>{
               {kAddress, L"邮箱地址"}, {kPassword, L"授权码"}, {kImap, L"IMAP 服务器"},
               {kSmtp, L"SMTP 服务器"}}) {
        label(inner, row + 3, 84, 20, caption, 11, true);
        place(control, inner + 92, row, inner_width - 92, 22);
        row += 34;
      }
      label(inner, row, inner_width, 50, W(Help()), 11, true, false, true);
      row += 56;
      label(inner, row + 4, inner_width - 120, 40, W(setup_feedback), 11, false, false, true);
      place(kAdd, w - 128, row, 108, 28);
      row += 48;
      label(inner, row, inner_width, 22, L"已添加的账户", 13, false, true);
      row += 28;
      if (store.Accounts().empty()) {
        label(inner, row, inner_width, 22, L"还没有账户。", 11, true);
      } else {
        place(kAccountList, inner, row, inner_width, (std::max)(60, (std::min)(160, h - row - 84)));
        place(kRemove, inner, row + (std::max)(60, (std::min)(160, h - row - 84)) + 8, 120, 28);
        place(kReauthorize, inner + 128, row + (std::max)(60, (std::min)(160, h - row - 84)) + 8, 96,
              28);
      }
    } else {
      label(inner, top + 20, inner_width, 80,
            L"选择一封邮件阅读。\n\n授权码只保存在 Windows 凭据管理器，邮件内容只有在你点「加入 Buffer」时才会进入 Buffer。",
            12, true, false, true);
    }
    label(inner, h - 28, inner_width, 20, W(feedback), 11, true);

    for (auto [control, child] : controls)
      if (!visible.contains(control) && IsWindowVisible(child)) ShowWindow(child, SW_HIDE);
    const bool has_text = body && !body->text.empty();
    EnableWindow(C(kReply), enabled && body.has_value());
    EnableWindow(C(kReplyAll), enabled && body.has_value());
    EnableWindow(C(kCopy), has_text);
    EnableWindow(C(kStage), enabled && has_text && !receiving);
    EnableWindow(C(kNew), enabled && !store.Accounts().empty());
    EnableWindow(C(kSend), enabled && !sending);
    EnableWindow(C(kAdd), enabled && !adding);
    EnableWindow(C(kReauthorize), enabled && !adding);
    EnableWindow(C(kRefresh), enabled && !store.Accounts().empty() && syncing.empty());
    InvalidateRect(hwnd, nullptr, FALSE);
    for (auto [control, child] : controls)
      if (control == kAll || control == kUnread || control >= kReply) InvalidateRect(child, nullptr, FALSE);
  }

  std::string Help() const {
    const std::string address(mc::Trim(U(Text(C(kAddress)))));
    if (auto preset = mc::MatchAddress(address)) return preset->name + "：" + preset->password_help;
    if (address.find('@') != std::string::npos)
      return "不是常见邮箱域名：添加时会按 MX 记录识别阿里、腾讯、网易企业邮箱和 Google Workspace；"
             "识别不了时请填写 IMAP/SMTP 服务器。";
    return {};
  }

  void Paint(HDC dc) {
    appearance::Paint p(dc, dpi);
    const auto c = appearance::Palette(theme, true);
    RECT client{};
    GetClientRect(hwnd, &client);
    const int w = MulDiv(client.right, 96, static_cast<int>(dpi));
    const int h = MulDiv(client.bottom, 96, static_cast<int>(dpi));
    const int side = (std::min)(kSideWidth, (std::max)(200, w * 2 / 5));
    p.Fill(client, c.background);
    p.Fill(p.R(0, 0, side, h), c.sidebar);
    p.Fill(p.R(side, 0, 1, h), c.border);
    p.Fill(p.R(side + 1, 75, w - side - 1, 1), c.border);
    for (const auto& item : labels) {
      if (item.text.empty()) continue;
      p.Text(item.text, p.R(item.rect.left, item.rect.top, item.rect.right - item.rect.left,
                            item.rect.bottom - item.rect.top),
             item.size, item.secondary ? c.secondary : c.text, item.bold ? FW_SEMIBOLD : FW_NORMAL,
             item.wrap ? DT_WORDBREAK | DT_END_ELLIPSIS | DT_EDITCONTROL
                       : DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
    }
    // Field surfaces behind native edits and combo boxes.
    for (int control : {kSearch, kTo, kCc, kSubject, kBody, kReader, kAddress, kPassword, kImap, kSmtp}) {
      auto* child = C(control);
      if (!child || !IsWindowVisible(child)) continue;
      RECT r{};
      GetWindowRect(child, &r);
      MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT*>(&r), 2);
      InflateRect(&r, p.S(5), p.S(4));
      p.Fill(r, control == kReader ? c.background : c.field, 6);
      if (control != kReader) p.Stroke(r, c.border);
    }
  }

  void DrawButton(DRAWITEMSTRUCT* d) {
    appearance::Paint p(d->hDC, dpi);
    const auto c = appearance::Palette(theme, true);
    const int id = static_cast<int>(d->CtlID);
    const bool side = id == kAll || id == kUnread || id == kRefresh || id == kAccounts;
    const bool primary = id == kSend || id == kAdd;
    const bool disabled = (d->itemState & ODS_DISABLED) != 0;
    const bool pressed = (d->itemState & ODS_SELECTED) != 0;
    const bool chosen = GetPropW(d->hwndItem, L"XSIME.Selected") != nullptr;
    p.Fill(d->rcItem, side ? c.sidebar : c.background);
    if (primary && !disabled) {
      p.Fill(d->rcItem, c.accent, 6);
    } else if (chosen || pressed) {
      p.Fill(d->rcItem, c.selection, 6);
    } else {
      p.Fill(d->rcItem, c.field, 6);
      p.Stroke(d->rcItem, c.border);
    }
    const auto color = disabled ? c.secondary
                       : primary ? (ui::Palette(theme).dark ? 0x1E2620U : 0xFFFFFFU)
                       : chosen  ? c.accent
                                 : c.text;
    p.Text(Text(d->hwndItem), d->rcItem, 11, color, chosen || primary ? FW_SEMIBOLD : FW_NORMAL,
           DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (d->itemState & ODS_FOCUS) {
      auto focus = d->rcItem;
      InflateRect(&focus, -2, -2);
      p.Stroke(focus, c.accent, 5);
    }
  }

  void DrawRow(DRAWITEMSTRUCT* d) {
    appearance::Paint p(d->hDC, dpi);
    const auto c = appearance::Palette(theme, true);
    p.Fill(d->rcItem, c.sidebar);
    if (d->itemID == static_cast<UINT>(-1) || d->itemID >= rows.size()) return;
    const auto& row = rows[d->itemID];
    RECT selection = d->rcItem;
    InflateRect(&selection, -p.S(7), -p.S(3));
    if (d->itemState & ODS_SELECTED) p.Fill(selection, c.selection, 7);
    const int x = MulDiv(d->rcItem.left, 96, static_cast<int>(dpi));
    const int y = MulDiv(d->rcItem.top, 96, static_cast<int>(dpi));
    const int width = MulDiv(d->rcItem.right - d->rcItem.left, 96, static_cast<int>(dpi));
    const auto name = W(row.from_name.empty() ? row.from_address : row.from_name);
    p.Text(OneLine(name), p.R(x + 18, y + 8, width - 44, 20), 13, c.text, FW_SEMIBOLD);
    p.Text(OneLine(row.subject.empty() ? L"（无主题）" : W(row.subject)), p.R(x + 18, y + 29, width - 36, 18),
           11, c.text);
    std::wstring info = ShortTime(row.date);
    if (store.Accounts().size() > 1)
      if (const auto* account = store.FindAccount(row.account_id)) info += L" · " + W(account->address);
    if (row.has_attachments) info += L" · 附件";
    p.Text(info, p.R(x + 18, y + 49, width - 36, 17), 10, c.secondary);
    if (!row.seen) p.Fill(p.R(x + width - 20, y + 15, 6, 6), c.accent, 3);
    if (d->itemState & ODS_FOCUS) p.Stroke(selection, c.accent, 7);
  }

  // MARK: Actions

  void Notice(const std::string& text) {
    feedback = text;
    Layout();
  }

  void Select(const std::string& id) {
    const auto message = store.Message(id);
    if (!message) return;
    selected = id;
    page = "reader";
    feedback.clear();
    RenderList();
    RenderDetail();
    LoadBody(*message);
  }

  void LoadBody(const mc::MessageSummary& message) {
    if (store.Body(message) || loading.count(message.Id()) || options.offline || !enabled) return;
    const auto* found = store.FindAccount(message.account_id);
    if (!found) return;
    const mc::Account account = *found;
    loading.insert(message.Id());
    RenderDetail();
    auto life = alive;
    auto secrets = options.secrets;
    auto transports = options.transports;
    const HWND window = hwnd;
    std::thread([this, life, window, secrets, transports, account, message] {
      std::optional<mc::MessageBody> body;
      std::string error;
      try {
        const auto password = secrets->Load(account.id);
        if (!password) throw mc::MailError(mc::ErrorKind::MissingPassword, "");
        auto transport = transports();
        body = mc::FetchBody(account, *password, *transport, message.uid, !message.seen);
      } catch (const std::exception& failure) {
        error = Describe(failure);
      }
      auto run = new std::function<void()>([this, life, message, body, error] {
        if (!life->load()) return;
        loading.erase(message.Id());
        if (body) {
          try {
            store.StoreBody(message, *body);
          } catch (const std::exception& failure) {
            feedback = Describe(failure);
          }
        } else if (selected == message.Id()) {
          feedback = error;
        }
        RenderList();
        RenderDetail();
      });
      if (!PostMessageW(window, RunMessage(), 0, reinterpret_cast<LPARAM>(run))) delete run;
    }).detach();
  }

  void RefreshAll() {
    for (const auto& account : store.Accounts()) Refresh(account.id);
  }

  void Refresh(const std::string& id) {
    const auto* found = store.FindAccount(id);
    if (!found || syncing.count(id) || options.offline || !enabled) return;
    const mc::Account account = *found;
    syncing.insert(id);
    Layout();
    auto life = alive;
    auto secrets = options.secrets;
    auto transports = options.transports;
    const HWND window = hwnd;
    std::thread([this, life, window, secrets, transports, account] {
      std::optional<mc::InboxResult> result;
      std::string error;
      try {
        const auto password = secrets->Load(account.id);
        if (!password) throw mc::MailError(mc::ErrorKind::MissingPassword, "");
        auto transport = transports();
        result = mc::FetchInbox(account, *password, *transport, kRecentLimit);
      } catch (const std::exception& failure) {
        error = Describe(failure);
      }
      auto run = new std::function<void()>([this, life, account, result, error] {
        if (!life->load()) return;
        syncing.erase(account.id);
        if (store.FindAccount(account.id)) {
          try {
            if (result)
              store.ApplyInbox(account.id, *result, static_cast<std::int64_t>(std::time(nullptr)));
            else
              store.RecordError(account.id, error);
          } catch (const std::exception& failure) {
            feedback = Describe(failure);
          }
        }
        RenderList();
        if (page == "reader" || page == "empty") RenderDetail();
      });
      if (!PostMessageW(window, RunMessage(), 0, reinterpret_cast<LPARAM>(run))) delete run;
    }).detach();
  }

  void AddAccount() {
    if (adding || !enabled) return;
    const std::string address(mc::Trim(U(Text(C(kAddress)))));
    std::string password;
    for (const char c : U(Text(C(kPassword))))
      if (c != ' ') password.push_back(c);
    if (password.empty()) {
      setup_feedback = "请填写授权码。";
      Layout();
      return;
    }
    const std::string imap(mc::Trim(U(Text(C(kImap))))), smtp(mc::Trim(U(Text(C(kSmtp)))));
    adding = true;
    setup_feedback = "正在登录并读取收件箱…";
    Layout();
    auto life = alive;
    auto secrets = options.secrets;
    auto transports = options.transports;
    const auto existing = store.AccountIdForAddress(address);
    const bool offline = options.offline;
    const HWND window = hwnd;
    std::thread([this, life, window, secrets, transports, address, password, imap, smtp, existing, offline] {
      std::optional<mc::Account> account;
      std::optional<mc::InboxResult> inbox;
      std::string error;
      try {
        const mc::MxResolver resolver =
            offline ? mc::MxResolver([](const std::string&, std::chrono::milliseconds) {
              return std::vector<std::string>();
            })
                    : mail::SystemMxResolver();
        account = mc::ResolveAccount(address, imap, smtp, resolver);
        account->id = existing.value_or(mc::NewUuid());
        auto transport = transports();
        inbox = mc::FetchInbox(*account, password, *transport, kRecentLimit);
        secrets->Save(account->id, account->address, password);
      } catch (const std::exception& failure) {
        error = Describe(failure);
      }
      auto run = new std::function<void()>([this, life, account, inbox, error] {
        if (!life->load()) return;
        adding = false;
        if (error.empty() && account && inbox) {
          try {
            store.UpsertAccount(*account);
            store.ApplyInbox(account->id, *inbox, static_cast<std::int64_t>(std::time(nullptr)));
            for (int control : {kAddress, kPassword, kImap, kSmtp}) SetWindowTextW(C(control), L"");
            setup_feedback = "已添加 " + account->address + "。";
          } catch (const std::exception& failure) {
            setup_feedback = Describe(failure);
          }
        } else {
          setup_feedback = error;
        }
        RenderAll();
      });
      if (!PostMessageW(window, RunMessage(), 0, reinterpret_cast<LPARAM>(run))) delete run;
    }).detach();
  }

  void RemoveAccount() {
    const auto index = SendMessageW(C(kAccountList), LB_GETCURSEL, 0, 0);
    if (index < 0 || static_cast<std::size_t>(index) >= account_ids.size()) {
      setup_feedback = "请先在列表中选择一个账户。";
      Layout();
      return;
    }
    const auto id = account_ids[static_cast<std::size_t>(index)];
    const auto* account = store.FindAccount(id);
    if (!account) return;
    if (!options.offline &&
        MessageBoxW(GetAncestor(hwnd, GA_ROOT),
                    (L"将从本机移除 " + W(account->address) +
                     L" 的授权码和缓存的邮件，服务器上的邮件不受影响。")
                        .c_str(),
                    L"删除邮箱账户？", MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
      return;
    try {
      options.secrets->Remove(id);
    } catch (...) {
    }
    store.RemoveAccount(id);
    if (!selected.empty() && selected.rfind(id + "/", 0) == 0) {
      selected.clear();
      if (page == "reader") page = "empty";
    }
    setup_feedback.clear();
    RenderAll();
  }

  // A revoked or regenerated authorization code: adding the same address again
  // keeps the account id and its cached mail and replaces only the stored code.
  void Reauthorize() {
    if (adding || !enabled) return;
    auto index = SendMessageW(C(kAccountList), LB_GETCURSEL, 0, 0);
    if (index < 0)
      for (std::size_t i = 0; i < account_ids.size(); ++i)
        if (const auto* cache = store.Cache(account_ids[i]); cache && !cache->last_error.empty()) {
          index = static_cast<LRESULT>(i);
          break;
        }
    if (index < 0 && account_ids.size() == 1) index = 0;
    const auto* account = index >= 0 && static_cast<std::size_t>(index) < account_ids.size()
                              ? store.FindAccount(account_ids[static_cast<std::size_t>(index)])
                              : nullptr;
    if (!account) {
      setup_feedback = "请先在列表中选择一个账户。";
      Layout();
      return;
    }
    // Hosts typed by hand are kept; a recognized provider resolves them again.
    const bool custom = account->provider_id.empty();
    const auto address = W(account->address);
    const auto imap = custom ? W(account->imap_host) : std::wstring();
    const auto smtp = custom ? W(account->smtp_host) : std::wstring();
    SetWindowTextW(C(kAddress), address.c_str());
    SetWindowTextW(C(kPassword), L"");
    SetWindowTextW(C(kImap), imap.c_str());
    SetWindowTextW(C(kSmtp), smtp.c_str());
    setup_feedback = "在邮箱网页里重新生成授权码，填到上面后点「验证并添加」。已收到的邮件会保留。";
    Layout();
    SetFocus(C(kPassword));
  }

  void Copy() {
    const auto body = SelectedBody();
    if (!body || body->text.empty()) return;
    if (callbacks.copy && callbacks.copy(body->text)) Notice("已复制正文。");
    else Notice("剪贴板忙，请重试。");
  }

  void AddToBuffer() {
    if (receiving || !enabled) return;
    const auto body = SelectedBody();
    if (!body || body->text.empty()) return;
    receiving = true;
    bool staged = false;
    try {
      staged = callbacks.stage && callbacks.stage(body->text);
    } catch (...) {
    }
    receiving = false;
    Notice(staged ? "已加入 Buffer；在目标输入框重新绑定后发送。"
                  : "Buffer 正在投递或容量不足，内容未改变。");
  }

  void ShowSetup() {
    page = "setup";
    feedback.clear();
    RenderAccounts();
    RenderDetail();
    SetFocus(C(kAddress));
  }

  void ShowCompose(bool reply, bool reply_all) {
    if (store.Accounts().empty()) {
      ShowSetup();
      return;
    }
    compose_in_reply_to.clear();
    compose_references.clear();
    if (reply) {
      const auto message = selected.empty() ? std::nullopt : store.Message(selected);
      const auto body = message ? store.Body(*message) : std::nullopt;
      if (!message || !body) return;
      const auto* account = store.FindAccount(message->account_id);
      const mc::Header header = mc::ParseHeader(body->header);
      const auto draft = mc::BuildReply(header, body->text, account ? account->address : "", reply_all);
      compose_account = message->account_id;
      SetWindowTextW(C(kTo), W(FormatRecipients(draft.to)).c_str());
      SetWindowTextW(C(kCc), W(FormatRecipients(draft.cc)).c_str());
      SetWindowTextW(C(kSubject), W(draft.subject).c_str());
      SetWindowTextW(C(kBody), ForEdit(draft.body).c_str());
      compose_in_reply_to = draft.in_reply_to;
      compose_references = draft.references;
    } else if (page != "compose") {
      compose_account = account_filter;
      for (int control : {kTo, kCc, kSubject, kBody}) SetWindowTextW(C(control), L"");
    }
    RenderAccounts();
    page = "compose";
    feedback.clear();
    RenderDetail();
    SendMessageW(C(kBody), EM_SETSEL, 0, 0);
    SetFocus(reply ? C(kBody) : C(kTo));
  }

  void CancelCompose() {
    page = selected.empty() ? "empty" : "reader";
    feedback.clear();
    RenderDetail();
  }

  void Send() {
    if (sending || !enabled) return;
    const auto index = SendMessageW(C(kFrom), CB_GETCURSEL, 0, 0);
    if (index < 0 || static_cast<std::size_t>(index) >= store.Accounts().size()) {
      Notice("请选择发件账户。");
      return;
    }
    const mc::Account account = store.Accounts()[static_cast<std::size_t>(index)];
    mc::OutgoingMessage message;
    message.from = {"", account.address};
    message.to = mc::ParseAddressList(U(Text(C(kTo))));
    message.cc = mc::ParseAddressList(U(Text(C(kCc))));
    message.subject = std::string(mc::Trim(U(Text(C(kSubject)))));
    message.body = FromEdit(C(kBody));
    message.in_reply_to = compose_in_reply_to;
    message.references = compose_references;
    message.date = static_cast<std::int64_t>(std::time(nullptr));
    message.utc_offset_minutes = LocalOffsetMinutes();
    if (message.to.empty() && message.cc.empty()) {
      Notice("请填写收件人。");
      return;
    }
    for (const auto* list : {&message.to, &message.cc})
      for (const auto& address : *list)
        if (!mc::IsPlausibleAddress(address.address)) {
          Notice("邮箱地址无效：" + address.address);
          return;
        }
    if (message.subject.empty() && !options.offline &&
        MessageBoxW(GetAncestor(hwnd, GA_ROOT), L"这封邮件没有主题，仍要发送吗？", L"没有主题",
                    MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
      return;
    sending = true;
    compose_account = account.id;
    Notice("正在发送…");
    if (options.offline) {
      sending = false;
      Notice("离线预览不会发送邮件。");
      return;
    }
    auto life = alive;
    auto secrets = options.secrets;
    auto transports = options.transports;
    const HWND window = hwnd;
    std::thread([this, life, window, secrets, transports, account, message] {
      std::optional<mc::SendResult> result;
      std::string error;
      try {
        const auto password = secrets->Load(account.id);
        if (!password) throw mc::MailError(mc::ErrorKind::MissingPassword, "");
        result = mc::SendMessage(account, *password, message, transports);
      } catch (const std::exception& failure) {
        error = Describe(failure);
      }
      auto run = new std::function<void()>([this, life, result, error] {
        if (!life->load()) return;
        sending = false;
        if (result) {
          page = selected.empty() ? "empty" : "reader";
          for (int control : {kTo, kCc, kSubject, kBody}) SetWindowTextW(C(control), L"");
          compose_in_reply_to.clear();
          compose_references.clear();
          feedback = result->saved_to_sent ? "已发送。" : "已发送，但没能存入“已发送”：" + result->save_error;
        } else {
          feedback = "发送失败，草稿已保留。" + error;
        }
        RenderDetail();
      });
      if (!PostMessageW(window, RunMessage(), 0, reinterpret_cast<LPARAM>(run))) delete run;
    }).detach();
  }

  void Command(int id, int notification) {
    if (rendering) return;
    switch (id) {
      case kSearch:
        if (notification == EN_CHANGE) RenderList();
        return;
      case kAddress:
        if (notification == EN_CHANGE) Layout();
        return;
      case kAccountFilter:
        if (notification == CBN_SELCHANGE) {
          const auto index = SendMessageW(C(kAccountFilter), CB_GETCURSEL, 0, 0);
          account_filter = index > 0 && static_cast<std::size_t>(index) <= store.Accounts().size()
                               ? store.Accounts()[static_cast<std::size_t>(index - 1)].id
                               : std::string();
          RenderList();
        }
        return;
      case kList:
        if (notification == LBN_SELCHANGE) {
          const auto index = SendMessageW(C(kList), LB_GETCURSEL, 0, 0);
          if (index >= 0 && static_cast<std::size_t>(index) < rows.size())
            Select(rows[static_cast<std::size_t>(index)].Id());
        }
        return;
      default:
        break;
    }
    if (notification != BN_CLICKED) return;
    switch (id) {
      case kAll: unread_only = false; RenderList(); break;
      case kUnread: unread_only = true; RenderList(); break;
      case kRefresh: RefreshAll(); break;
      case kAccounts: ShowSetup(); break;
      case kReply: ShowCompose(true, false); break;
      case kReplyAll: ShowCompose(true, true); break;
      case kCopy: Copy(); break;
      case kStage: AddToBuffer(); break;
      case kNew: ShowCompose(false, false); break;
      case kSend: Send(); break;
      case kCancel: CancelCompose(); break;
      case kAdd: AddAccount(); break;
      case kRemove: RemoveAccount(); break;
      case kReauthorize: Reauthorize(); break;
      default: break;
    }
  }

  static LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
      self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
      self->hwnd = window;
      SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self) return DefWindowProcW(window, message, wp, lp);
    if (message == RunMessage()) {
      std::unique_ptr<std::function<void()>> run(reinterpret_cast<std::function<void()>*>(lp));
      try {
        (*run)();
      } catch (const std::exception& failure) {
        self->feedback = failure.what();
        self->Layout();
      }
      return 0;
    }
    try {
      switch (message) {
        case WM_SIZE:
          self->Layout();
          return 0;
        case WM_SETFONT:
          self->font = reinterpret_cast<HFONT>(wp);
          for (auto [control, child] : self->controls) SendMessageW(child, WM_SETFONT, wp, FALSE);
          return 0;
        case WM_TIMER:
          if (wp == kRefreshTimer && self->enabled && IsWindowVisible(window)) self->RefreshAll();
          return 0;
        case WM_COMMAND:
          self->Command(LOWORD(wp), HIWORD(wp));
          return 0;
        case WM_MEASUREITEM: {
          auto* item = reinterpret_cast<MEASUREITEMSTRUCT*>(lp);
          if (item->CtlID == static_cast<UINT>(kList)) {
            item->itemHeight = static_cast<UINT>(MulDiv(72, static_cast<int>(self->dpi), 96));
            return TRUE;
          }
          break;
        }
        case WM_DRAWITEM: {
          auto* d = reinterpret_cast<DRAWITEMSTRUCT*>(lp);
          if (d->CtlID == static_cast<UINT>(kList)) self->DrawRow(d);
          else if (d->CtlType == ODT_BUTTON) self->DrawButton(d);
          return TRUE;
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
        case WM_CTLCOLORSTATIC: {
          const auto c = appearance::Palette(self->theme, true);
          const int id = GetDlgCtrlID(reinterpret_cast<HWND>(lp));
          const auto background = id == kReader ? c.background : id == kAccountList ? c.sidebar : c.field;
          auto dc = reinterpret_cast<HDC>(wp);
          SetTextColor(dc, ui::ToColorRef(c.text));
          SetBkColor(dc, ui::ToColorRef(background));
          SetDCBrushColor(dc, ui::ToColorRef(background));
          return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
        }
        case WM_ERASEBKGND:
          return 1;
        case WM_PRINTCLIENT:
          self->Paint(reinterpret_cast<HDC>(wp));
          return 0;
        case WM_PAINT: {
          PAINTSTRUCT paint{};
          auto dc = BeginPaint(window, &paint);
          RECT r{};
          GetClientRect(window, &r);
          auto frame = CreateCompatibleDC(dc);
          auto bitmap = frame ? CreateCompatibleBitmap(dc, (std::max)(1L, r.right), (std::max)(1L, r.bottom))
                              : nullptr;
          if (bitmap) {
            auto previous = SelectObject(frame, bitmap);
            self->Paint(frame);
            BitBlt(dc, 0, 0, r.right, r.bottom, frame, 0, 0, SRCCOPY);
            SelectObject(frame, previous);
            DeleteObject(bitmap);
          } else {
            self->Paint(dc);
          }
          if (frame) DeleteDC(frame);
          EndPaint(window, &paint);
          return 0;
        }
        case WM_DESTROY:
          KillTimer(window, kRefreshTimer);
          for (int control : {kAll, kUnread}) RemovePropW(self->C(control), L"XSIME.Selected");
          self->hwnd = nullptr;
          return 0;
        default:
          break;
      }
    } catch (const std::exception& failure) {
      self->feedback = failure.what();
      InvalidateRect(window, nullptr, FALSE);
    }
    return DefWindowProcW(window, message, wp, lp);
  }
};

MailView::MailView(HWND parent, int id, Options options, Callbacks callbacks)
    : impl_(std::make_unique<Impl>(parent, std::move(options), std::move(callbacks))) {
  impl_->Create(id);
}

MailView::~MailView() {
  impl_->alive->store(false);
  if (impl_->hwnd) DestroyWindow(impl_->hwnd);
}

HWND MailView::Handle() const { return impl_->hwnd; }

void MailView::Theme(ui::ThemeId theme, unsigned dpi, HFONT font) {
  impl_->theme = theme;
  impl_->dpi = dpi ? dpi : 96;
  if (font) SendMessageW(impl_->hwnd, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
  SendMessageW(impl_->C(kList), LB_SETITEMHEIGHT, 0, MulDiv(72, static_cast<int>(impl_->dpi), 96));
  impl_->Layout();
  RedrawWindow(impl_->hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void MailView::SetEnabled(bool enabled) {
  if (impl_->enabled == enabled) return;
  impl_->enabled = enabled;
  if (!enabled) {
    KillTimer(impl_->hwnd, kRefreshTimer);
    impl_->active = false;
  }
  impl_->Layout();
}

void MailView::Activate() {
  if (!impl_->enabled) return;
  if (!impl_->active) {
    impl_->active = true;
    SetTimer(impl_->hwnd, kRefreshTimer, kRefreshSeconds * 1000, nullptr);
  }
  const auto now = static_cast<std::int64_t>(std::time(nullptr));
  for (const auto& account : impl_->store.Accounts()) {
    const auto* cache = impl_->store.Cache(account.id);
    if (!cache || !cache->last_sync || now - *cache->last_sync >= static_cast<std::int64_t>(kRefreshSeconds))
      impl_->Refresh(account.id);
  }
}

void MailView::Protect() {
  // A locked session hides message text until the user opens it again.
  if (impl_->page == "reader") impl_->page = "empty";
  SetWindowTextW(impl_->C(kReader), L"");
  SetWindowTextW(impl_->C(kPassword), L"");
  impl_->feedback.clear();
  impl_->Layout();
}

int MailView::UnreadCount() const { return impl_->store.UnreadCount(); }

bool MailView::Back() {
  if (impl_->page == "compose") {
    impl_->CancelCompose();
    return true;
  }
  if (impl_->page == "setup") {
    impl_->page = impl_->selected.empty() ? "empty" : "reader";
    impl_->RenderDetail();
    return true;
  }
  return false;
}

bool MailView::Key(MSG* m) {
  if (!impl_->hwnd || (m->hwnd != impl_->hwnd && !IsChild(impl_->hwnd, m->hwnd))) return false;
  if (m->message == WM_KEYDOWN && m->wParam == VK_RETURN) {
    const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
    if (impl_->page == "compose" && control) {
      impl_->Send();
      return true;
    }
    if (impl_->page == "setup" &&
        (m->hwnd == impl_->C(kAddress) || m->hwnd == impl_->C(kPassword) ||
         m->hwnd == impl_->C(kImap) || m->hwnd == impl_->C(kSmtp))) {
      impl_->AddAccount();
      return true;
    }
  }
  return IsDialogMessageW(impl_->hwnd, m) != FALSE;
}

void MailView::Reload() {
  try {
    impl_->store.Load();
  } catch (...) {
  }
  impl_->RenderAll();
}

void MailView::Select(const std::string& id) { impl_->Select(id); }
void MailView::ShowCompose(bool reply, bool reply_all) { impl_->ShowCompose(reply, reply_all); }
void MailView::ShowSetup() { impl_->ShowSetup(); }

core::Json MailView::Inspect() const {
  const auto& i = *impl_;
  core::Json rows = core::Json::array();
  for (const auto& message : i.rows)
    rows.push_back({{"id", message.Id()}, {"subject", message.subject}, {"seen", message.seen}});
  return {{"page", i.page},
          {"selected", i.selected},
          {"rows", rows},
          {"unread", i.store.UnreadCount()},
          {"accounts", i.store.Accounts().size()},
          {"reader", FromEdit(i.C(kReader))},
          {"composeTo", U(Text(i.C(kTo)))},
          {"composeCc", U(Text(i.C(kCc)))},
          {"composeSubject", U(Text(i.C(kSubject)))},
          {"composeBody", FromEdit(i.C(kBody))},
          {"feedback", i.feedback},
          {"setupAddress", U(Text(i.C(kAddress)))},
          {"setupImap", U(Text(i.C(kImap)))},
          {"setupFeedback", i.setup_feedback},
          {"status", U(i.StatusLine())},
          {"enabled", i.enabled}};
}

}  // namespace rimes::windows::peripherals
