#include "account_service.hpp"

#include <objbase.h>
#include <shellapi.h>

#include <chrono>

#include "../../../../../Shared/ServiceCore/adapters/platform.hpp"
#include "../../../../../Shared/ServiceCore/machine_store.hpp"
#include "../../../../../Shared/ServiceCore/service_ai.hpp"
#include "../../../../../Shared/ServiceCore/service_text.hpp"
#include "../../../../../Shared/ServiceCore/text.hpp"

namespace rimes::windows::workbench {
namespace service = xsime::service;
using Phase = service::ServiceAccountState::Phase;
namespace {
constexpr auto kPollCancelled = std::chrono::milliseconds(50);

std::string ComputerName() {
  wchar_t name[256]{};
  DWORD size = 256;
  if (!GetComputerNameExW(ComputerNamePhysicalDnsHostname, name, &size) || !size) return "Windows";
  try { return Utf8(std::wstring(name, size)); } catch (...) { return "Windows"; }
}

bool OpenBrowser(const std::string& address) {
  // Only pages of the web: the shell would run anything else.
  if (!address.starts_with("https://")) return false;
  try {
    const auto wide = Wide(address);
    const bool initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    const auto result = reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
    if (initialized) CoUninitialize();
    return result > 32;
  } catch (...) { return false; }
}

std::string HostOf(const std::string& address) {
  const auto start = address.find("://");
  const auto from = start == std::string::npos ? 0 : start + 3;
  return address.substr(from, address.find('/', from) - from);
}
}  // namespace

std::filesystem::path AccountService::SystemFolder() {
  wchar_t value[32768]{};
  const DWORD size = GetEnvironmentVariableW(L"LOCALAPPDATA", value, 32768);
  if (!size || size >= 32768) throw std::runtime_error("LOCALAPPDATA unavailable");
  return std::filesystem::path(value) / L"RIMES" / L"Service";
}

AccountService::Parts AccountService::SystemParts(std::filesystem::path folder) {
  Parts parts;
  parts.folder = std::move(folder);
  parts.open = OpenBrowser;
  parts.make = [](const std::filesystem::path& place) {
    const auto machine = service::platform::MachineId();
    const auto secrets = service::platform::MakeSecretStore(place / "secrets");
    service::UserServiceParts made;
    made.transport = service::platform::MakeTransport();
    made.secrets = std::make_shared<service::MachineBoundStore>(secrets, machine);
    made.device_secrets = service::platform::MakeDeviceSecretStore(secrets);
    made.machine = machine;
    made.platform = service::Platform::Windows;
    made.device_name = ComputerName();
    return made;
  };
  return parts;
}

AccountService::AccountService(Parts parts) : parts_(std::move(parts)), sign_in_(parts_.open) {}
AccountService::~AccountService() { Close(); }

std::shared_ptr<service::UserService> AccountService::Existing() const {
  std::lock_guard lock(mutex_);
  return user_;
}

std::shared_ptr<service::UserService> AccountService::User() {
  std::lock_guard making(making_);
  {
    std::lock_guard lock(mutex_);
    if (closing_) return {};
    if (user_) return user_;
  }
  std::shared_ptr<service::UserService> made;
  try {
    auto parts = parts_.make(parts_.folder);
    parts.folder = parts_.folder;
    made = std::make_shared<service::UserService>(std::move(parts));
  } catch (...) {}
  {
    std::lock_guard lock(mutex_);
    failed_ = !made;
    if (!closing_) user_ = made;
  }
  if (made && !Existing()) { made->Close(); return {}; }
  if (made) made->Observe([this] { Changed(); });
  else Changed();
  return made;
}

// Threads that have ended are joined when the next one begins.
bool AccountService::Work(std::function<void()> work) {
  std::lock_guard lock(mutex_);
  if (closing_) return false;
  for (auto at = workers_.begin(); at != workers_.end();) {
    if (at->done) { at->thread.join(); at = workers_.erase(at); } else ++at;
  }
  auto& worker = workers_.emplace_back();
  try {
    worker.thread = std::thread([&worker, work = std::move(work)] {
      try { work(); } catch (...) {}
      worker.done = true;
    });
  } catch (...) { workers_.pop_back(); return false; }
  return true;
}

void AccountService::Resume() {
  std::error_code ignored;
  if (!std::filesystem::exists(parts_.folder, ignored)) return;
  Work([this] {
    const auto user = User();
    if (!user) return;
    user->page().Load();
    if (user->WasUsed()) user->Start();
  });
}

void AccountService::Show() {
  {
    std::lock_guard lock(mutex_);
    if (showing_) return;
    showing_ = true;
  }
  const bool began = Work([this] {
    if (const auto user = User()) user->ShowAccount();
    std::lock_guard lock(mutex_);
    showing_ = false;
  });
  if (!began) { std::lock_guard lock(mutex_); showing_ = false; }
}

AccountView AccountService::View() const {
  AccountView view;
  std::shared_ptr<service::UserService> user;
  {
    std::lock_guard lock(mutex_);
    view.failed = failed_; view.action = action_; view.wanted = wanted_;
    user = user_;
  }
  if (!user) return view;
  view.state = user->page().state();
  view.membership = user->page().Membership();
  view.account_page = user->page().AccountPage();
  view.privacy_page = user->page().PrivacyPage();
  view.host = HostOf(view.account_page);
  return view;
}

void AccountService::Observe(std::function<void()> handler) {
  std::lock_guard lock(mutex_);
  handler_ = std::move(handler);
}

void AccountService::ObserveOffer(std::function<void(const std::optional<std::string>&)> handler) {
  std::lock_guard lock(mutex_);
  offer_handler_ = std::move(handler);
}

void AccountService::Changed() {
  std::function<void()> handler;
  bool tell = false;
  {
    std::lock_guard lock(mutex_);
    if (closing_) return;
    handler = handler_;
    if (offer_handler_ && !telling_) tell = telling_ = true;
  }
  if (handler) handler();
  if (tell && !Work([this] { Tell(); })) { std::lock_guard lock(mutex_); telling_ = false; }
}

// Until the service has answered nothing is known, and what is set up stays.
void AccountService::Tell() {
  for (;;) {
    const auto user = Existing();
    const auto state = user ? user->page().state() : service::ServiceAccountState{};
    std::function<void(const std::optional<std::string>&)> handler;
    {
      std::lock_guard lock(mutex_);
      if (closing_ || !state.loaded || !state.ai_checked || (offer_known_ && offer_ == state.ai)) { telling_ = false; return; }
      offer_known_ = true; offer_ = state.ai;
      handler = offer_handler_;
    }
    if (handler) handler(state.ai);
  }
}

bool AccountService::Do(AccountAction action, bool wanted, std::function<void(service::UserService&)> work) {
  {
    std::lock_guard lock(mutex_);
    if (closing_ || action_ != AccountAction::kNone) return false;
    action_ = action; wanted_ = wanted;
  }
  const auto finish = [this] {
    { std::lock_guard lock(mutex_); action_ = AccountAction::kNone; }
    Changed();
  };
  const bool began = Work([this, work = std::move(work), finish] {
    try { if (const auto user = User()) work(*user); } catch (...) {}
    finish();
  });
  if (!began) finish();
  else Changed();
  return began;
}

bool AccountService::SignIn() {
  return Do(AccountAction::kSignIn, true, [this](service::UserService& user) {
    // Whoever is quick meets a store that nobody has read yet.
    if (!user.page().state().loaded) user.page().Load();
    if (user.page().state().phase == Phase::SignedOut)
      user.page().SignIn([this](const std::string& page) { return sign_in_.Open(page); });
  });
}
void AccountService::CancelSignIn() { sign_in_.Cancel(); }
bool AccountService::Answer(const std::string& address) { return sign_in_.Answer(address); }

bool AccountService::Retry() {
  return Do(AccountAction::kRetry, true, [](service::UserService& user) {
    if (user.page().state().loaded) user.page().Refresh(); else user.page().Load();
  });
}

bool AccountService::SignOut() {
  return Do(AccountAction::kSignOut, true, [](service::UserService& user) { user.page().SignOut(); });
}

namespace {
// Why it was not done, unless the sign-in has ended meanwhile, which shows by itself. The page
// would show the error at its top, where nobody looks who has just used something further down.
AccountOutcome Outcome(service::UserService& user, AccountAction action, bool wanted, bool done, const std::string& otherwise = {}) {
  AccountOutcome outcome{action, wanted, done, {}};
  const auto state = user.page().state();
  if (done || state.phase != Phase::SignedIn) return outcome;
  outcome.message = state.error ? service::service_text::Message(*state.error, true) : otherwise;
  user.page().ClearError();
  return outcome;
}
}  // namespace

bool AccountService::DeleteAccount(std::string password) {
  return Do(AccountAction::kDeleteAccount, true, [this, password = std::move(password)](service::UserService& user) mutable {
    const bool done = user.page().DeleteAccount(password);
    SecureZeroMemory(password.data(), password.size());
    auto outcome = Outcome(user, AccountAction::kDeleteAccount, true, done);
    std::lock_guard lock(mutex_); outcomes_.push_back(std::move(outcome));
  });
}
bool AccountService::ConfirmDeleted() {
  return Do(AccountAction::kConfirmDeleted, true, [this](service::UserService& user) {
    const bool done = user.page().ConfirmDeletedOnSite();
    auto outcome = Outcome(user, AccountAction::kConfirmDeleted, true, done, service::service_text::StillThere(true));
    std::lock_guard lock(mutex_); outcomes_.push_back(std::move(outcome));
  });
}
bool AccountService::Improve(bool agree) {
  return Do(AccountAction::kImprove, agree, [this, agree](service::UserService& user) {
    const bool done = user.page().SetImprovement(agree);
    auto outcome = Outcome(user, AccountAction::kImprove, agree, done);
    std::lock_guard lock(mutex_); outcomes_.push_back(std::move(outcome));
  });
}
bool AccountService::ForgetConversations() {
  return Do(AccountAction::kForgetConversations, true, [this](service::UserService& user) {
    const bool done = user.page().ForgetConversations();
    auto outcome = Outcome(user, AccountAction::kForgetConversations, true, done);
    std::lock_guard lock(mutex_); outcomes_.push_back(std::move(outcome));
  });
}
std::vector<AccountOutcome> AccountService::TakeOutcomes() {
  std::lock_guard lock(mutex_);
  std::vector<AccountOutcome> taken(outcomes_.begin(), outcomes_.end());
  outcomes_.clear();
  return taken;
}

std::string AccountService::Unavailable() const {
  constexpr char kSignInFirst[] = "请先在设置 > 账号中登录。";
  const auto user = Existing();
  if (!user) {
    std::error_code ignored;
    return std::filesystem::exists(parts_.folder, ignored) ? "" : kSignInFirst;
  }
  const auto state = user->page().state();
  return state.loaded && state.phase != Phase::SignedIn ? kSignInFirst : "";
}

bool AccountService::Generate(const Settings&, const Generation& job,
                              const std::function<bool(const std::string&)>& chunk,
                              const std::function<bool()>& cancelled, std::string* error) {
  const auto fail = [&](const std::string& message) { if (error) *error = message; return false; };
  const auto kept = [](std::string message) { return message + (message.ends_with("。") ? "" : "。") + "原文已保留。"; };
  const auto missing = Unavailable();
  if (!missing.empty()) return fail(missing);
  const auto user = User();
  if (!user) return fail(kept(service::service_text::Message(service::ServiceError::StoreLocked(), true)));

  service::CancelSource stop;
  std::string previous;
  // Like the other connectors: the whole text so far where it is wanted, otherwise what is new.
  const auto publish = [&](const std::string& text) {
    if (cancelled()) return false;
    if (job.snapshot) return job.snapshot(text);
    if (!text.starts_with(previous)) return false;
    const auto added = text.substr(previous.size());
    previous = text;
    return added.empty() || chunk(added);
  };
  // While no word has come yet nothing else looks at `cancelled`.
  std::mutex mutex;
  std::condition_variable_any wake;
  std::jthread watcher([&](std::stop_token ended) {
    std::unique_lock lock(mutex);
    while (!wake.wait_for(lock, ended, kPollCancelled, [&] { return ended.stop_requested(); }))
      if (cancelled()) { stop.Cancel(); return; }
  });
  auto& account = user->account();
  try {
    service::AiQuestion question;
    question.instruction = job.instruction;
    question.source = job.source;
    bool thinking = false;
    const auto answer = account.AskAi(question, [&](const std::string& so_far, const std::string& thought) {
      // Cut like the whole answer: what has been handed on cannot be taken back. The
      // beginning of a tag that announces thinking is not a word of the answer either.
      const auto text = service::Trimmed(so_far);
      if (!text.empty() && !std::string_view("<think>").starts_with(text)) { if (!publish(text)) stop.Cancel(); return; }
      if (thought.empty() || thinking) return;
      thinking = true;
      if (job.progress && !job.progress(false, "模型正在思考…")) stop.Cancel();
    }, stop.token());
    return publish(answer) || fail("请求失败，原文已保留");
  } catch (const service::ServiceError& refusal) {
    return fail(kept(account.Explain(refusal, true, stop.token())));
  } catch (const service::NetworkError&) {
    return fail(kept(service::built_in_ai::UnreachableMessage(true)));
  } catch (const service::SystemError& trouble) {
    return fail(kept(service::service_text::Message(account.Trouble(trouble), true)));
  } catch (const service::AnswerError& problem) {
    return fail(problem.kind == service::AnswerError::Kind::TooLarge ? "文字太长，请分成几段再试。原文已保留。" : "回答没有完成，请再试一次。原文已保留。");
  } catch (const service::CancelledError&) {
    return fail("Cancelled.");
  } catch (...) {
    return fail("请求失败，原文已保留");
  }
}

void AccountService::Close() {
  // The window and the program both end it. Whoever comes second waits as well:
  // until then an observer may still hold what they are about to take away.
  std::lock_guard ending(ending_);
  std::shared_ptr<service::UserService> user;
  std::list<Worker> workers;
  {
    std::lock_guard lock(mutex_);
    closing_ = true;
    handler_ = {}; offer_handler_ = {};
  }
  sign_in_.Close();
  {
    // One that is being made is waited for, and finds out that it is not wanted.
    std::lock_guard making(making_);
    std::lock_guard lock(mutex_);
    user = user_;
    workers.swap(workers_);
  }
  if (user) user->Close();
  for (auto& worker : workers) if (worker.thread.joinable()) worker.thread.join();
  // Whoever still asks 犀术AI holds the service itself, which stays until they are through.
  std::lock_guard lock(mutex_);
  user_.reset();
}
}  // namespace rimes::windows::workbench
