#include "reference_writer.hpp"

#include <winhttp.h>
#include <wincred.h>

#include <atomic>
#include <thread>

#include "../plugin_core/latex_core.hpp"
#include "tool_window.hpp"

namespace rimes::windows::workbench {
namespace {
constexpr wchar_t kCredentialName[] = L"RIMES.Windows.Reference";
constexpr wchar_t kWindowName[] = L"Rimes.ReferenceKey";

struct Handle {
  std::atomic<HINTERNET> value;
  explicit Handle(HINTERNET handle) : value(handle) {}
  ~Handle() { Close(); }
  Handle(const Handle&) = delete;
  Handle& operator=(const Handle&) = delete;
  void Close() { if (const auto handle = value.exchange(nullptr)) WinHttpCloseHandle(handle); }
  explicit operator bool() const { return value.load() != nullptr; }
};

class KeyWindow final : public ToolWindow {
 protected:
  void Build() override {
    Label(7502, L"Minicod API Key");
    Add(L"EDIT", L"", 7501, WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD | WS_BORDER);
    SendMessageW(Item(7501), EM_SETLIMITTEXT, 256, 0);
    Label(7503, L"", SS_ENDELLIPSIS); Muted(7503);
    Button(7504, L"保存"); Button(7505, L"删除密钥");
    Refresh();
    SetFocus(Item(7501));
  }
  void Arrange(int width, int) override {
    Place(7502, 18, 18, width - 36, 20);
    Place(7501, 18, 42, width - 36, 28);
    Place(7503, 18, 80, width - 36, 20, fonts_.family);
    Place(7504, width - 108, 112, 90, 30); Place(7505, width - 212, 112, 96, 30);
  }
  bool KeyDown(HWND child, unsigned key) override {
    if (key != VK_RETURN || child != Item(7501)) return false;
    Save(); return true;
  }
  void Command(int id, int code) override {
    if (code != BN_CLICKED) return;
    if (id == 7504) Save();
    if (id == 7505 && Ask(L"删除这台电脑上的检索密钥？", L"之后需要重新填写才能检索论文。", true)) {
      std::string error;
      if (!SaveReferenceKey({}, &error)) Text(7503, Wide(error)); else Refresh();
    }
  }

 private:
  void Refresh() {
    const bool saved = !LoadReferenceKey().empty();
    Text(7503, saved ? L"已保存" : L"还没有密钥");
    Visible(7505, saved);
  }
  void Save() {
    wchar_t text[300]{};
    GetWindowTextW(Item(7501), text, 300);
    std::string key, error;
    try { key = Utf8(text); } catch (...) {}
    SecureZeroMemory(text, sizeof(text));
    const auto problem = key.empty() ? std::optional<std::string>("请填写完整的 Minicod API Key") : reference::KeyProblem(key);
    const bool saved = !problem && SaveReferenceKey(key, &error);
    SecureZeroMemory(key.data(), key.size());
    if (!saved) { Text(7503, Wide(problem ? *problem : error)); return; }
    SetWindowTextW(Item(7501), L"");
    DestroyWindow(window_);
  }
};
}  // namespace

std::string LoadReferenceKey() {
  PCREDENTIALW saved = nullptr;
  if (!CredReadW(kCredentialName, CRED_TYPE_GENERIC, 0, &saved)) return {};
  std::string key;
  if (saved->CredentialBlobSize <= reference::kMaximumKeyBytes)
    key.assign(reinterpret_cast<const char*>(saved->CredentialBlob), saved->CredentialBlobSize);
  if (saved->CredentialBlob) SecureZeroMemory(saved->CredentialBlob, saved->CredentialBlobSize);
  CredFree(saved);
  return key;
}
bool SaveReferenceKey(const std::string& key, std::string* error) {
  if (key.empty()) {
    if (CredDeleteW(kCredentialName, CRED_TYPE_GENERIC, 0) || GetLastError() == ERROR_NOT_FOUND) return true;
  } else if (const auto problem = reference::KeyProblem(key)) {
    if (error) *error = *problem;
    return false;
  } else {
    wchar_t name[] = L"Minicod";
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<wchar_t*>(kCredentialName);
    credential.UserName = name;
    credential.CredentialBlob = reinterpret_cast<BYTE*>(const_cast<char*>(key.data()));
    credential.CredentialBlobSize = static_cast<DWORD>(key.size());
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    if (CredWriteW(&credential, 0)) return true;
  }
  if (error) *error = "密钥没有写入 Windows 凭据管理器，请重试。";
  return false;
}
void ShowReferenceKey(HWND owner, ui::ThemeId theme) {
  if (const auto open = ToolWindow::Find(kWindowName)) { open->Show(theme); return; }
  std::make_shared<KeyWindow>()->Open(owner, kWindowName, L"Reference 检索密钥", {440, 196, 380, 190}, theme);
}

std::optional<PaperAnswer> SearchPapers(const reference::HttpRequest& request, const std::function<bool()>& cancelled) {
  if (request.scheme != "https") return {};
  Handle session(WinHttpOpen(L"XSIME", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
  if (!session) return {};
  WinHttpSetTimeouts(session.value, 10000, 10000, 10000, request.timeout_seconds * 1000);
  Handle connection(WinHttpConnect(session.value, Wide(request.host).c_str(), INTERNET_DEFAULT_HTTPS_PORT, 0));
  if (!connection) return {};
  Handle call(WinHttpOpenRequest(connection.value, Wide(request.method).c_str(), Wide(request.path).c_str(), nullptr, WINHTTP_NO_REFERER,
      WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE | WINHTTP_FLAG_REFRESH));
  if (!call) return {};
  // The key must not follow a redirect to another host.
  DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER, cookies = WINHTTP_DISABLE_COOKIES;
  if (!WinHttpSetOption(call.value, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never))) return {};
  WinHttpSetOption(call.value, WINHTTP_OPTION_DISABLE_FEATURE, &cookies, sizeof(cookies));
  std::wstring headers;
  for (const auto& [name, value] : request.headers) headers += Wide(name) + L": " + Wide(value) + L"\r\n";
  // Closing the request ends a wait for the service at once.
  const std::jthread watch([&](std::stop_token stop) {
    while (!stop.stop_requested()) { if (cancelled()) { call.Close(); return; } Sleep(40); }
  });
  auto body = request.body;
  const bool sent = WinHttpSendRequest(call.value, headers.c_str(), static_cast<DWORD>(headers.size()), body.data(),
      static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0) && WinHttpReceiveResponse(call.value, nullptr);
  SecureZeroMemory(headers.data(), headers.size() * sizeof(wchar_t));
  if (!sent) return {};
  DWORD status = 0, size = sizeof(status);
  if (!WinHttpQueryHeaders(call.value, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size,
          WINHTTP_NO_HEADER_INDEX)) return {};
  PaperAnswer answer{static_cast<int>(status), {}};
  const auto started = GetTickCount64();
  char part[16384];
  for (;;) {
    DWORD received = 0;
    if (cancelled() || GetTickCount64() - started > static_cast<ULONGLONG>(request.timeout_seconds) * 1000 ||
        !WinHttpReadData(call.value, part, sizeof(part), &received)) return {};
    if (!received) return answer;
    answer.body.append(part, received);
    if (answer.body.size() > request.maximum_response) return answer;  // refused by its size
  }
}

bool WriteWithReferences(const TextGenerator& generate, const PaperSearch& search, const Settings& config, const Generation& job, std::string key,
    const std::function<bool(const std::string&)>& status, const std::function<bool()>& cancelled, std::string* text, std::string* error) {
  reference::Job work;
  auto next = work.Start(job.source, key, reference::ParseStyle(config.reference_style));
  SecureZeroMemory(key.data(), key.size());
  while (next && !cancelled()) {
    if (!status(work.Status(false, true))) return false;
    const auto ticket = next->ticket;
    if (next->request) {
      const auto found = search(*next->request, cancelled);
      if (found) next = work.SearchDone(ticket, found->status, found->body);
      else { work.SearchFailed(ticket); next.reset(); }
      continue;
    }
    std::string answer, problem;
    auto question = job;
    question.source = std::move(next->prompt);
    question.snapshot = [&](const std::string& whole) { answer = whole; return !cancelled() && whole.size() <= latex::kWireLimit; };
    question.progress = [](bool, const std::string&) { return true; };  // ours says more
    const bool ok = generate(config, question,
        [&](const std::string& part) { answer += part; return !cancelled() && answer.size() <= latex::kWireLimit; }, cancelled, &problem);
    if (!ok) { work.AnswerFailed(ticket, problem.empty() ? "连接器没有给出结果" : problem); break; }
    try { answer = latex::DecodeAnswer(answer); }
    catch (const latex::Failure& failure) { work.AnswerFailed(ticket, failure.what()); break; }
    next = work.Answer(ticket, {answer});
  }
  if (cancelled()) return false;
  if (work.Result()) { *text = work.Result()->Combined(); return true; }
  *error = work.State() == reference::Phase::Failed ? work.Status(false, true) : "观点为空或过长";
  return false;
}
}  // namespace rimes::windows::workbench
