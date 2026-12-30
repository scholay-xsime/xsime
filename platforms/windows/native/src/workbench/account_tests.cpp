// The account in the Broker, against stand-ins for the service: no network, no browser and
// nothing of the user who runs them.
#include <Windows.h>
#include <commctrl.h>

#include <atomic>
#include <filesystem>
#include <memory>

#include "../../../../../Shared/ServiceCore/service_ai.hpp"
#include "../../../../../Shared/ServiceCore/service_text.hpp"
#include "../../../../../Shared/ServiceCore/tests/whole_site.hpp"
#include "account_page.hpp"
#include "account_service.hpp"
#include "official_plugins.hpp"
#include "runtime.hpp"
#include "settings_ui.hpp"
#include "tool_window.hpp"
#include "window_picture.hpp"

namespace xsime::service::testing {
namespace {
namespace wb = rimes::windows::workbench;
using wb::AccountAction; using wb::AccountCommand; using wb::AccountItem;
using Phase = ServiceAccountState::Phase;

const std::string kWord = "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"你好\"}}\n\n";
const FakeSite::AiAnswer kGood{200, kWord + "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n"
                                            "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n"};
// A whole answer that arrives in these parts.
FakeSite::AiAnswer Said(const std::vector<std::string>& parts) {
  std::string events;
  for (const auto& part : parts)
    events += "event: content_block_delta\ndata: " + Json{{"type", "content_block_delta"}, {"delta", {{"type", "text_delta"}, {"text", part}}}}.dump() + "\n\n";
  return {200, events + kGood.body.substr(kWord.size())};
}
FakeSite::AiAnswer Refusal(int status, const std::string& code) { return {status, Json{{"error", {{"code", code}, {"message", code}}}}.dump()}; }

struct Program {
  Program() { Open(); }
  ~Program() { service.reset(); }
  void Open() {
    service.reset();
    wb::AccountService::Parts parts;
    parts.folder = folder / "Service";
    parts.open = [this](const std::string& page) {
      const std::lock_guard lock(mutex);
      opened = page;
      return has_browser.load();
    };
    parts.make = [this](const std::filesystem::path&) {
      ++made;
      if (broken) throw std::runtime_error("no place");
      UserServiceParts made_parts;
      made_parts.transport = site;
      made_parts.secrets = secrets;
      made_parts.device_secrets = device_secrets;
      made_parts.platform = Platform::Windows;
      made_parts.device_name = "书房的电脑";
      // The stand-in plays the official service. Which one is used is what the user set, as in the program.
      made_parts.official = "https://svc.test";
      made_parts.pace = 0.03;
      return made_parts;
    };
    service = std::make_unique<wb::AccountService>(std::move(parts));
  }
  std::string Page() {
    const std::lock_guard lock(mutex);
    return opened;
  }
  // The page is open in the browser; Windows puts a slash into the address it comes back with.
  std::string Agreed() {
    auto address = site->account.Agree(Page());
    const std::string plain = "xsime://sign-in?";
    if (address.starts_with(plain)) address = "xsime://sign-in/?" + address.substr(plain.size());
    return address;
  }
  void AwaitBrowser() {
    { const std::lock_guard lock(mutex); opened.clear(); }
    REQUIRE(service->SignIn());
    EVENTUALLY(!Page().empty());
    EVENTUALLY(service->View().state.phase == Phase::SigningIn);
  }
  void SignIn() {
    AwaitBrowser();
    EVENTUALLY(service->Answer(Agreed()));
    Settled();
    REQUIRE(service->View().state.phase == Phase::SignedIn);
  }
  void Settled() {
    EVENTUALLY(service->View().action == AccountAction::kNone && !service->View().state.busy);
  }
  std::vector<AccountItem> Items() { return wb::AccountItems(service->View(), Now()); }
  std::pair<bool, std::string> Ask(std::string* shown = nullptr, const std::function<bool()>& cancelled = [] { return false; }) {
    wb::Generation job;
    job.instruction = "润色"; job.source = "你好";
    std::string error;
    const bool good = service->Generate({}, job, [&](const std::string& text) { if (shown) *shown += text; return true; }, cancelled, &error);
    return {good, error};
  }

  const TemporaryFolder folder;
  const std::shared_ptr<WholeSite> site = std::make_shared<WholeSite>(std::make_shared<ContractSite>());
  const std::shared_ptr<MemoryStore> secrets = std::make_shared<MemoryStore>();
  const std::shared_ptr<MemoryDeviceSecretStore> device_secrets = std::make_shared<MemoryDeviceSecretStore>();
  std::atomic_bool has_browser = true, broken = false;
  std::atomic_int made = 0;
  std::mutex mutex;
  std::string opened;
  std::unique_ptr<wb::AccountService> service;
};

std::string All(const std::vector<AccountItem>& items) {
  std::string all;
  for (const auto& item : items) {
    all += item.title + "\n" + item.text + "\n" + item.detail + "\n";
    if (item.link) all += item.link->title + "\n";
    for (const auto& button : item.buttons) all += button.title + "\n";
  }
  return all;
}
bool Has(const std::vector<AccountItem>& items, std::string_view part) { return All(items).find(part) != std::string::npos; }
const AccountItem* Find(const std::vector<AccountItem>& items, std::string_view title) {
  for (const auto& item : items) if (item.title == title) return &item;
  return nullptr;
}
// Nothing on the page may sound as if a membership could be bought.
void CheckWords(const std::vector<AccountItem>& items) {
  const auto all = All(items);
  for (const auto* word : {"购买", "开通", "升级", "续费", "订阅", "兑换", "RIMES", "Center"}) CHECK_MSG(all.find(word) == std::string::npos, word);
}
double Took(const std::function<void()>& work) {
  const auto start = std::chrono::steady_clock::now();
  work();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}
}  // namespace

TEST(account, NothingHappensForWhoeverNeverSignsIn) {
  Program program;
  program.service->Resume();
  Sleep(0.1);
  CHECK_EQ(program.made.load(), 0);
  CHECK(wb::AccountItems(program.service->View(), Now()).empty());
  const auto [good, error] = program.Ask();
  CHECK(!good);
  CHECK_EQ(error, "请先在设置 > 账号中登录。");
  program.service->Show();
  EVENTUALLY(program.service->View().state.loaded);
  const auto items = program.Items();
  REQUIRE(items.size() == 3);
  CHECK_EQ(items.at(0).title, "登录犀术IME 账号");
  CHECK_EQ(items.at(0).text, "登录后直接能用犀术AI，不用填 API Key。会员还可以在自己的手机和电脑之间传文字、同步设置。\n\n" + service_text::SignedOutNote(true));
  CHECK_EQ(items.at(0).buttons.at(0).title, "登录或注册…");
  CHECK_EQ(items.at(1).title, "服务器");
  CHECK(items.at(2).title == "服务器地址" && items.at(2).text == "官方服务");
  CHECK(items.at(2).buttons.at(0).command == AccountCommand::kChangeServer && items.at(2).buttons.at(0).title == "更改…" && items.at(2).buttons.at(0).enabled);
  for (const auto tab : {wb::AccountTab::kDevices, wb::AccountTab::kSync})
    CHECK_MSG(wb::AccountItems(program.service->View(), Now(), tab).size() == 1, "the address is on a page it does not belong to");
  CheckWords(items);
  CHECK_MSG(program.site->devices->paths().empty(), "nothing was asked");
  if (std::filesystem::exists(program.folder / "Service"))
    CHECK_MSG(std::filesystem::is_empty(program.folder / "Service"), "and nothing was written");
}

TEST(account, SignsInThroughTheBrowser) {
  std::mutex mutex;
  std::vector<std::optional<std::string>> offers;
  Program program;
  program.service->ObserveOffer([&](const auto& offer) { const std::lock_guard lock(mutex); offers.push_back(offer); });
  const auto last = [&] { const std::lock_guard lock(mutex); return offers.empty() ? std::nullopt : offers.back(); };
  program.AwaitBrowser();
  auto items = program.Items();
  const auto* card = Find(items, "登录犀术IME 账号");
  REQUIRE(card);
  CHECK_EQ(card->buttons.at(0).title, "正在等待浏览器里的登录…");
  CHECK(!card->buttons.at(0).enabled);
  CHECK_EQ(card->buttons.at(1).title, "取消");
  REQUIRE(Find(items, "服务器地址"));
  CHECK_MSG(!Find(items, "服务器地址")->buttons.at(0).enabled, "not while a browser is on its way to the old address");
  CHECK_MSG(!program.service->SignIn(), "one sign-in at a time");
  CHECK(program.service->Answer(program.Agreed()));
  program.Settled();
  REQUIRE(program.service->View().state.phase == Phase::SignedIn);
  EVENTUALLY(program.service->View().state.ai.has_value());
  EVENTUALLY(last().has_value());
  CHECK_EQ(*last(), *program.service->View().state.ai);

  items = program.Items();
  CheckWords(items);
  CHECK(Find(items, "邮箱"));
  REQUIRE(Find(items, "会员"));
  CHECK_EQ(Find(items, "会员")->text, "长期有效");
  REQUIRE(Find(items, "文本 AI"));
  CHECK_EQ(Find(items, "文本 AI")->buttons.at(0).title, "用作文本 AI");
  CHECK(Find(items, "模型") && Find(items, "退出登录") && Find(items, "注销账号") && Find(items, "举报犀术AI 的回答"));
  CHECK_MSG(!Find(items, service_text::ImproveName(true)), "the site offers no choice");
  auto view = program.service->View();
  view.uses_service_ai = true;
  CHECK_EQ(Find(wb::AccountItems(view, Now()), "文本 AI")->text, "正在使用");

  // The next start goes on with it, without a page or a browser.
  program.Open();
  program.service->ObserveOffer([&](const auto& offer) { const std::lock_guard lock(mutex); offers.push_back(offer); });
  program.service->Resume();
  EVENTUALLY(program.service->View().state.phase == Phase::SignedIn);
  EVENTUALLY(program.service->Unavailable().empty());

  REQUIRE(program.service->SignOut());
  program.Settled();
  CHECK(program.service->View().state.phase == Phase::SignedOut);
  CHECK_EQ(program.service->Unavailable(), "请先在设置 > 账号中登录。");
  EVENTUALLY(!last());
}

TEST(account, ASignInCanBeCancelled) {
  Program program;
  program.AwaitBrowser();
  const auto late = program.Agreed();
  program.service->CancelSignIn();
  program.Settled();
  CHECK(program.service->View().state.phase == Phase::SignedOut);
  CHECK_MSG(!program.service->View().state.error, "nobody is told of what they did themselves");
  CHECK_MSG(!program.service->Answer(late), "nobody waits for it any more");
  CHECK(program.service->View().state.phase == Phase::SignedOut);
  program.SignIn();
}

TEST(account, AnAnswerThatIsNotOursSignsNobodyIn) {
  Program program;
  CHECK_MSG(!program.service->Answer("xsime://sign-in/?code=a&state=b"), "nobody is signing in");
  for (const auto* address : {"xsime://sign-in/?code=stolen&state=somebody", "xsime://other/?code=a", "xsime://sign-in"}) {
    program.AwaitBrowser();
    CHECK_MSG(!program.service->Answer(address), address);
    Sleep(0.05);
    CHECK_MSG(program.service->View().state.phase == Phase::SigningIn, "it goes on waiting");
    CHECK_MSG(!program.service->View().state.error, address);
    program.service->CancelSignIn();
    program.Settled();
    CHECK_MSG(program.service->View().state.phase == Phase::SignedOut, address);
    CHECK_MSG(program.site->account.seen().device_names.empty(), address);
    CHECK_MSG(!program.service->View().state.error, address);
  }
  // Every web page can open such an address: the user's own answer still counts.
  program.AwaitBrowser();
  CHECK(!program.service->Answer("xsime://sign-in/?code=stolen&state=somebody"));
  CHECK(program.service->Answer(program.Agreed()));
  program.Settled();
  CHECK(program.service->View().state.phase == Phase::SignedIn);
}

TEST(account, WithoutABrowserItSaysSo) {
  Program program;
  program.has_browser = false;
  REQUIRE(program.service->SignIn());
  program.Settled();
  CHECK(program.service->View().state.phase == Phase::SignedOut);
  CHECK(program.service->View().state.error.has_value());
}

TEST(account, OfflineEverythingStaysAndSaysWhy) {
  std::atomic_int withdrawn = 0;
  Program program;
  program.site->account.Set([](auto& s) { s.offline = true; });
  program.AwaitBrowser();
  CHECK(program.service->Answer(program.Agreed()));
  program.Settled();
  CHECK(program.service->View().state.phase == Phase::SignedOut);
  CHECK(program.service->View().state.error.has_value());
  program.site->account.Set([](auto& s) { s.offline = false; });
  program.SignIn();

  program.site->account.Set([](auto& s) { s.offline = true; });
  program.service->ObserveOffer([&](const auto& offer) { if (!offer) ++withdrawn; });
  REQUIRE(program.service->Retry());
  program.Settled();
  CHECK(program.service->View().state.phase == Phase::SignedIn);
  CHECK(Has(program.Items(), "重试"));
  const auto [good, error] = program.Ask();
  CHECK(!good);
  CHECK_EQ(error, built_in_ai::UnreachableMessage(true) + (built_in_ai::UnreachableMessage(true).ends_with("。") ? "" : "。") + "原文已保留。");
  CHECK_MSG(withdrawn == 0, "what is set up stays while nothing is known");
}

TEST(account, NothingIsSaidOfTheAiBeforeTheServiceHasAnswered) {
  std::atomic_int withdrawn = 0;
  Program program;
  program.SignIn();
  EVENTUALLY(program.service->View().state.ai.has_value());
  program.site->account.Set([](auto& s) { s.offline = true; });
  program.Open();
  program.service->ObserveOffer([&](const auto& offer) { if (!offer) ++withdrawn; });
  program.service->Resume();
  EVENTUALLY(program.service->View().state.phase == Phase::SignedIn);
  Sleep(0.2);
  auto view = program.service->View();
  CHECK(!view.state.ai_checked);
  CHECK_MSG(withdrawn == 0, "what is set up stays");
  CHECK(program.service->Unavailable().empty());
  // Whatever else is known meanwhile.
  view.state.ai_allowance = ServiceAiAllowance(20, 0);
  const auto items = wb::AccountItems(view, Now());
  CHECK(Find(items, "退出登录") && !Find(items, "文本 AI") && !Find(items, "模型"));
  CHECK(!Has(items, service_text::NoAllowance(true, true)) && !Has(items, service_text::NoAllowance(false, true)));
}

TEST(account, AnEndedSignInTakesTheAiWithIt) {
  std::atomic_int offered = 0, withdrawn = 0;
  Program program;
  program.service->ObserveOffer([&](const auto& offer) { ++(offer ? offered : withdrawn); });
  program.SignIn();
  EVENTUALLY(offered == 1);
  withdrawn = 0;
  program.site->End();
  program.site->account.ExpireAccessToken();
  REQUIRE(program.service->Retry());
  program.Settled();
  EVENTUALLY(program.service->View().state.phase == Phase::SignedOut);
  EVENTUALLY(withdrawn == 1);
  CHECK(Has(program.Items(), "登录或注册…"));
  CHECK_EQ(program.Ask().second, "请先在设置 > 账号中登录。");
}

TEST(account, AnswersAndRefusalsAreWorded) {
  Program program;
  program.SignIn();
  program.site->account.PlanAi({kGood});
  std::string shown;
  const auto [good, nothing] = program.Ask(&shown);
  CHECK_MSG(good, nothing);
  CHECK_EQ(shown, "你好");
  const auto body = Json::parse(program.site->account.seen().ai_bodies.at(0));
  CHECK(body.dump(-1, ' ', false).find("你好") != std::string::npos);

  program.site->account.Set([](auto& s) { s.windows = Json::parse(R"([{"period":"month","limit":300,"remaining":0,"resetsAt":"2100-01-22T12:00:00.000Z"}])"); });
  for (const auto* code : {"ai_monthly_limit", "ai_content_refused", "service_unavailable"}) {
    program.site->account.PlanAi({Refusal(std::string(code) == "ai_monthly_limit" ? 429 : 403, code)});
    const auto [accepted, reason] = program.Ask();
    CHECK_MSG(!accepted, code);
    CHECK_MSG(reason.ends_with("。原文已保留。") && reason.find(code) == std::string::npos, reason);
    for (const auto* word : {"购买", "开通", "升级", "续费", "订阅"}) CHECK_MSG(reason.find(word) == std::string::npos, reason);
  }
  // Cut off in the middle.
  program.site->account.PlanAi({{200, kWord}});
  CHECK_EQ(program.Ask().second, "回答没有完成，请再试一次。原文已保留。");
  // Used up, as the page has it.
  REQUIRE(program.service->Retry());
  program.Settled();
  const auto items = program.Items();
  const auto* month = Find(items, service_text::AllowanceTitle(ServiceAiPeriod::Month, true));
  REQUIRE(month);
  CHECK(month->text.find(service_text::AllowanceCount(300, 0, true)) == 0 && month->text.find(" · ") != std::string::npos);
  CHECK(!program.Ask(nullptr, [] { return true; }).first);
}

TEST(account, AWholeAnswerIsNeverLost) {
  Program program;
  program.SignIn();
  const std::vector<std::pair<std::vector<std::string>, std::string>> answers{
      {{"\n\n你好", "。\n第二句", "。\n"}, "你好。\n第二句。"},
      {{" ", "你好"}, "你好"},
      {{"你好", " \n", "\n"}, "你好"},
      {{"<thi", "nk>想一想</think>\n\n", "你好"}, "你好"},
      {{"<", "你好>"}, "<你好>"}};
  for (const auto& [parts, whole] : answers) {
    program.site->account.PlanAi({Said(parts)});
    std::string shown;
    const auto [good, error] = program.Ask(&shown);
    CHECK_MSG(good, whole + ": " + error);
    CHECK_EQ(shown, whole);
  }
}

TEST(account, WhoeverClosesSecondWaitsAsWell) {
  Program program;
  program.SignIn();
  std::atomic_bool inside = false, leave = false, first = false, second = false;
  program.service->Observe([&, here = std::this_thread::get_id()] {
    if (std::this_thread::get_id() == here) return;
    inside = true;
    while (!leave) Sleep(0.005);
  });
  REQUIRE(program.service->Retry());
  EVENTUALLY(inside.load());
  std::thread one([&] { program.service->Close(); first = true; });
  Sleep(0.1);
  std::thread two([&] { program.service->Close(); second = true; });
  Sleep(0.2);
  const bool early = first || second;
  leave = true;
  one.join(); two.join();
  CHECK_MSG(!early, "an observer was still at work");
}

TEST(account, WhoIsNotAMemberSeesNoRowForIt) {
  Program program;
  program.site->account.Set([](auto& s) { s.membership = nullptr; });
  program.SignIn();
  EVENTUALLY(program.service->View().state.ai_checked);
  auto items = program.Items();
  CHECK(!Find(items, "会员"));
  CHECK(Find(items, "文本 AI"));
  CheckWords(items);
  auto view = program.service->View();
  view.state.ai.reset();
  items = wb::AccountItems(view, Now());
  REQUIRE(Find(items, "文本 AI"));
  CHECK_EQ(Find(items, "文本 AI")->text, service_text::NoAllowance(false, true));
  CHECK(Find(items, "文本 AI")->buttons.empty());
  CheckWords(items);
}

TEST(account, AStoreThatCannotBeUsedKeepsNobodyWaiting) {
  Program program;
  program.broken = true;
  program.service->Show();
  EVENTUALLY(program.service->View().failed);
  auto items = program.Items();
  REQUIRE(items.size() == 1);
  CHECK_EQ(items.at(0).text, service_text::Message(ServiceError::StoreLocked(), true));
  CHECK_EQ(items.at(0).buttons.at(0).title, "重试");
  CHECK(!program.Ask().first);
  program.broken = false;
  REQUIRE(program.service->Retry());
  program.Settled();
  CHECK(!program.service->View().failed && program.service->View().state.loaded);

  program.SignIn();
  program.secrets->is_closed = true;
  program.Open();
  program.service->Resume();
  EVENTUALLY(program.service->View().state.error.has_value());
  CHECK(!program.service->View().state.loaded);
  items = program.Items();
  CHECK(Has(items, "重试") && Has(items, "登录或注册…"));
  program.secrets->is_closed = false;
  REQUIRE(program.service->Retry());
  program.Settled();
  CHECK(program.service->View().state.phase == Phase::SignedIn);
}

TEST(account, NobodyWaitsForTheService) {
  Program program;
  program.SignIn();
  program.site->account.Set([](auto& s) { s.me_delay = 30; });
  CHECK(Took([&] { CHECK(program.service->Retry()); }) < 1);
  CHECK(Took([&] {
    for (int i = 0; i < 100; ++i) { program.service->View(); program.service->Unavailable(); program.service->Show(); }
  }) < 1);
  CHECK(!program.service->SignOut());
  CHECK_MSG(Took([&] { program.service->Close(); }) < 10, "closing gives up what is under way");
  CHECK(!program.service->Retry());
  // And one that is waiting for the browser.
  Program other;
  other.AwaitBrowser();
  CHECK(Took([&] { other.service->Close(); }) < 10);
}

TEST(account, TellsHowAWishWent) {
  Program program;
  program.site->account.Set([](auto& s) { s.improve = true; });
  program.SignIn();
  EVENTUALLY(program.service->View().state.Improvement() == true);
  REQUIRE(Find(program.Items(), service_text::ImproveName(true)));
  CHECK(Find(program.Items(), service_text::ImproveName(true))->on == true);
  REQUIRE(program.service->Improve(false));
  program.Settled();
  CHECK(Find(program.Items(), service_text::ImproveName(true))->on == false);
  auto outcomes = program.service->TakeOutcomes();
  REQUIRE(outcomes.size() == 1);
  CHECK(outcomes.at(0).done && outcomes.at(0).message.empty());

  program.site->account.Set([](auto& s) { s.offline = true; });
  REQUIRE(program.service->Improve(true));
  program.Settled();
  outcomes = program.service->TakeOutcomes();
  REQUIRE(outcomes.size() == 1);
  CHECK(!outcomes.at(0).done && outcomes.at(0).wanted && !outcomes.at(0).message.empty());
  CHECK_MSG(!program.service->View().state.error, "said once, where it was asked for");
  program.site->account.Set([](auto& s) { s.offline = false; });

  const int forgotten = program.site->account.seen().forgotten;
  REQUIRE(program.service->ForgetConversations());
  program.Settled();
  CHECK_EQ(program.site->account.seen().forgotten, forgotten + 1);
  CHECK(program.service->TakeOutcomes().at(0).done);

  REQUIRE(program.service->DeleteAccount("not it"));
  program.Settled();
  outcomes = program.service->TakeOutcomes();
  CHECK(!outcomes.at(0).done && !outcomes.at(0).message.empty());
  CHECK(program.service->View().state.phase == Phase::SignedIn);
  REQUIRE(program.service->DeleteAccount(program.site->account.password));
  program.Settled();
  CHECK(program.site->account.seen().deleted);
  CHECK_EQ(program.Items().at(0).title, "账号已注销");
}

// 服务器地址: kept for the next start, and going there signs out where the account was. On a
// server of the user's own nobody is a member and there is no 犀术AI, whatever it answers.
TEST(account, AServerOfTheUsersOwnIsKept) {
  Program program;
  program.site->account.Set([](auto& s) { s.improve = true; });
  const auto kept = std::filesystem::path(program.folder / "Service") / "server-address";
  program.SignIn();
  EVENTUALLY(program.service->View().state.ai_checked);
  auto items = program.Items();
  REQUIRE(Find(items, "服务器地址"));
  CHECK_EQ(Find(items, "服务器地址")->text, "官方服务");
  CHECK(Find(items, "会员") && Find(items, "文本 AI") && Find(items, service_text::ImproveName(true)));

  // An address that cannot be used changes nothing, and why is said where it was asked for.
  REQUIRE(program.service->UseServer("http://example.org"));
  program.Settled();
  auto outcomes = program.service->TakeOutcomes();
  REQUIRE(outcomes.size() == 1);
  CHECK(outcomes.at(0).action == AccountAction::kUseServer && !outcomes.at(0).done);
  CHECK_EQ(outcomes.at(0).message, service_text::ServerInvalid(true));
  CHECK(program.service->View().state.phase == Phase::SignedIn && !program.service->View().state.error);
  CHECK(program.service->View().state.is_official && !std::filesystem::exists(kept));

  const auto revoked = program.site->account.seen().revoked.size();
  REQUIRE(program.service->UseServer(" own.example:8443/ "));
  program.Settled();
  outcomes = program.service->TakeOutcomes();
  REQUIRE(outcomes.size() == 1);
  CHECK(outcomes.at(0).done && outcomes.at(0).message.empty());
  auto view = program.service->View();
  CHECK(view.state.phase == Phase::SignedOut && !view.state.is_official);
  CHECK_EQ(view.state.address, "https://own.example:8443");
  CHECK_EQ(program.site->account.seen().revoked.size(), revoked + 1);
  CHECK(std::filesystem::exists(kept));
  items = program.Items();
  REQUIRE(items.size() == 3);
  CHECK_EQ(items.at(0).text, service_text::OwnServerPitch(true) + "\n\n" + service_text::SignedOutNote(true, "https://own.example:8443"));
  CHECK_EQ(items.at(2).text, "own.example:8443");
  CHECK(!Has(items, "犀术AI") && !Has(items, "会员") && !Has(items, "xsime.com"));
  CheckWords(items);

  // The next start is there as well, and so is the sign-in.
  program.Open();
  program.service->Show();
  EVENTUALLY(program.service->View().state.loaded);
  CHECK_EQ(program.service->View().state.address, "https://own.example:8443");
  program.SignIn();
  CHECK_MSG(program.Page().starts_with("https://own.example:8443/account/authorize/?"), program.Page());
  if (program.service->Retry()) program.Settled();
  EVENTUALLY(program.service->View().state.ai_checked);
  view = program.service->View();
  CHECK(!view.membership && !view.state.ai && !view.state.ai_allowance && !view.state.Improvement());
  CHECK_EQ(view.host, "own.example:8443");
  items = program.Items();
  CHECK(Find(items, "邮箱") && Find(items, "退出登录") && Find(items, "注销账号"));
  CHECK(!Find(items, "会员") && !Find(items, "文本 AI") && !Find(items, "模型") && !Find(items, service_text::ImproveName(true)) && !Has(items, "犀术AI"));
  REQUIRE(Find(items, "服务器地址"));
  CHECK_EQ(Find(items, "服务器地址")->text, "own.example:8443");
  CheckWords(items);
  // Not even if something of it were left in what the page draws from.
  view.state.ai = "https://own.example:8443/api/ai/v1";
  view.state.ai_allowance = ServiceAiAllowance(300, 0);
  items = wb::AccountItems(view, Now());
  CHECK(!Find(items, "文本 AI") && !Find(items, "模型") && !Has(items, "犀术AI"));

  // An empty field is the official service again.
  REQUIRE(program.service->UseServer(""));
  program.Settled();
  CHECK(program.service->TakeOutcomes().at(0).done);
  view = program.service->View();
  CHECK(view.state.phase == Phase::SignedOut && view.state.is_official && !std::filesystem::exists(kept));
  CHECK_EQ(program.Items().at(0).text, "登录后直接能用犀术AI，不用填 API Key。会员还可以在自己的手机和电脑之间传文字、同步设置。\n\n" + service_text::SignedOutNote(true));
  // Nothing to change: that is no failure.
  REQUIRE(program.service->UseServer(" "));
  program.Settled();
  CHECK(program.service->TakeOutcomes().at(0).done);
}

TEST(account, OnlyPagesOfTheWebGoToTheBrowser) {
  for (const auto* page : {"https://xsime.com/account/", "https://own.example:8443/account/authorize/?state=a", "http://127.0.0.1:8080/account/",
                           "http://192.168.1.20/account/?next=b", "http://localhost:3000", "http://nas.local/account/", "http://[::1]:8080/account/"})
    CHECK_MSG(wb::MayOpenInBrowser(page), page);
  // Plain HTTP only where 服务器地址 takes it; and nothing that the shell would run.
  for (const auto* other : {"http://example.org/account/", "http://127.0.0.1@example.org/", "http://example.org/?http://127.0.0.1/", "http://example.org#@127.0.0.1",
                            "http://", "HTTP://127.0.0.1/", "file:///C:/Windows/notepad.exe", "C:\\Windows\\notepad.exe", "mailto:name@example.com",
                            "javascript:alert(1)", "ms-settings:", " https://xsime.com", ""})
    CHECK_MSG(!wb::MayOpenInBrowser(other), other);
}

namespace {
wb::Settings Fresh() {
  wb::Settings settings;
  wb::MigrateConnections(&settings);
  wb::SelectConnection(&settings, settings.connections.front().id);
  return settings;
}
const std::optional<std::string> kOffer = "https://svc.test/api/ai/v1";
}  // namespace

TEST(service_ai, IsUsedOnlyWhereNobodyChoseAnother) {
  auto settings = Fresh();
  CHECK(wb::SyncServiceAi(&settings, kOffer, false));
  CHECK(wb::AsksServiceAi(settings));
  CHECK_EQ(settings.base_url, *kOffer);
  CHECK(!wb::SyncServiceAi(&settings, kOffer, false));
  // Signing out takes it away, and the next sign-in brings it back.
  CHECK(wb::SyncServiceAi(&settings, std::nullopt, false));
  CHECK(!wb::AsksServiceAi(settings));
  CHECK(std::none_of(settings.connections.begin(), settings.connections.end(), [](const auto& c) { return c.id == wb::kServiceAiConnection; }));
  CHECK(wb::SyncServiceAi(&settings, kOffer, true));
  CHECK_MSG(wb::AsksServiceAi(settings), "it had been in use");

  // ChatGPT, signed in to, though nobody ever touched the choice.
  settings = Fresh();
  CHECK(wb::SyncServiceAi(&settings, kOffer, true));
  CHECK(!wb::AsksServiceAi(settings));

  // A service of the user's own.
  settings = Fresh();
  settings.connections.push_back({"mine", "Mine", wb::kApiKind, "https://mine.test/v1", "a-model", ""});
  CHECK(wb::SelectConnection(&settings, "mine"));
  CHECK(wb::SyncServiceAi(&settings, kOffer, false));
  CHECK_EQ(settings.active_connection, "mine");
  CHECK_EQ(settings.model, "a-model");
  CHECK(wb::SyncServiceAi(&settings, std::nullopt, false));
  CHECK_EQ(settings.active_connection, "mine");
  // Chosen by hand once: that stays, whatever was in use before.
  settings = Fresh();
  settings.text_ai_choice = "own";
  wb::SyncServiceAi(&settings, kOffer, false);
  CHECK(!wb::AsksServiceAi(settings));
}

TEST(service_ai, AnEditorCannotTakeItAwayOrBringItBack) {
  auto current = Fresh();
  const auto before = current;
  wb::SyncServiceAi(&current, kOffer, false);
  auto edited = before;
  wb::KeepServiceAi(current, &edited);
  CHECK(std::any_of(edited.connections.begin(), edited.connections.end(), [](const auto& c) { return c.id == wb::kServiceAiConnection; }));
  auto stale = current;
  wb::KeepServiceAi(before, &stale);
  CHECK(!wb::AsksServiceAi(stale));
  CHECK_EQ(stale.connections.size(), before.connections.size());
}

namespace {
struct OwnSettings {
  OwnSettings() {
    wchar_t value[32768]{};
    GetEnvironmentVariableW(L"LOCALAPPDATA", value, 32768);
    previous = value;
    std::filesystem::create_directories(folder / "RIMES");
    SetEnvironmentVariableW(L"LOCALAPPDATA", (folder / "RIMES").parent_path().c_str());
  }
  ~OwnSettings() { SetEnvironmentVariableW(L"LOCALAPPDATA", previous.c_str()); }
  const TemporaryFolder folder;
  std::wstring previous;
};
}  // namespace

TEST(service_ai, TheRuntimeTakesItUpAndKeepsTheChoice) {
  const OwnSettings own;
  bool ready = false;
  const auto probe = [&](const wb::Settings&, const std::function<bool()>&) { return wb::Runtime::Readiness{ready, {}}; };
  const auto nothing = [](const wb::Settings&, const wb::Generation&, const std::function<bool(const std::string&)>&, const std::function<bool()>&, std::string*) { return false; };
  const auto clock = [] { return GetTickCount64(); };
  {
    wb::Runtime runtime(nothing, {}, clock, [] { return std::uint32_t{0}; }, probe);
    CHECK_MSG(!runtime.UseServiceAi(), "not offered yet");
    runtime.ServiceAiOffered(kOffer);
    CHECK(wb::AsksServiceAi(runtime.Configuration()));
    auto edited = runtime.Configuration();
    CHECK(wb::SelectConnection(&edited, "codex"));
    std::string error;
    CHECK_MSG(runtime.Configure(edited, L"", false, &error), error);
    CHECK_EQ(runtime.Configuration().text_ai_choice, "own");
    runtime.ServiceAiOffered(std::nullopt);
    runtime.ServiceAiOffered(kOffer);
    CHECK_MSG(!wb::AsksServiceAi(runtime.Configuration()), "the user's choice stays");
    CHECK(runtime.UseServiceAi());
    runtime.Stop();
  }
  wb::Runtime again(nothing, {}, clock, [] { return std::uint32_t{0}; }, probe);
  CHECK_MSG(wb::AsksServiceAi(again.Configuration()), "also after a restart");
  CHECK_EQ(again.Configuration().text_ai_choice, "service");
  again.ServiceAiOffered(std::nullopt);
  CHECK_EQ(again.Configuration().active_connection, "codex");
  again.ServiceAiOffered(kOffer);
  CHECK(wb::AsksServiceAi(again.Configuration()));
  again.Stop();
}

namespace {
const auto kNothing = [](const wb::Settings&, const wb::Generation&, const std::function<bool(const std::string&)>&, const std::function<bool()>&, std::string*) { return false; };
const auto kClock = [] { return GetTickCount64(); };
const auto kNobody = [] { return std::uint32_t{0}; };
wb::ConnectionProfile Own(const std::string& id) { return {id, id, wb::kApiKind, "https://" + id + ".test/v1", "model-of-" + id, ""}; }
// The stand-in for the ChatGPT program; its name says how it stands with the sign-in.
struct ChatGpt {
  std::string Is(const std::wstring& state) {
    wchar_t self[32768]{};
    GetModuleFileNameW(nullptr, self, 32768);
    const auto program = folder.path() / (L"codex-" + state + L".exe");
    std::filesystem::copy_file(std::filesystem::path(self).parent_path() / "RimesCodexFixture.exe", program, std::filesystem::copy_options::overwrite_existing);
    return wb::Utf8(program.wstring());
  }
  const TemporaryFolder folder;
};
}  // namespace

TEST(service_ai, NobodyIsMovedAwayFromChatGptOnAGuess) {
  ChatGpt chatgpt;
  for (const auto& [state, moved] : std::vector<std::pair<std::wstring, bool>>{{L"out", true}, {L"in", false}, {L"broken", false}, {L"gone", false}}) {
    const OwnSettings own;
    wb::Runtime runtime(kNothing, {}, kClock, kNobody, wb::Runtime::ConnectorReadiness);
    auto config = runtime.Configuration();
    const auto program = chatgpt.Is(state);
    if (state == L"gone") std::filesystem::remove(chatgpt.folder.path() / L"codex-gone.exe");
    config.codex_path = program;
    for (auto& connection : config.connections) if (connection.kind == wb::kCodexKind) connection.executable = program;
    std::string error;
    REQUIRE(runtime.Configure(config, L"", false, &error));
    CHECK(runtime.Configuration().text_ai_choice.empty());
    runtime.ServiceAiOffered(kOffer);
    CHECK_MSG(wb::AsksServiceAi(runtime.Configuration()) == moved, wb::Utf8(state));
    runtime.Stop();
  }
}

TEST(service_ai, ChatGptOnceInUseStaysTheChoice) {
  const OwnSettings own;
  bool ready = true;
  const auto probe = [&](const wb::Settings&, const std::function<bool()>&) { return wb::Runtime::Readiness{ready, {}}; };
  {
    wb::Runtime runtime(kNothing, {}, kClock, kNobody, probe);
    runtime.ServiceAiOffered(kOffer);
    CHECK(!wb::AsksServiceAi(runtime.Configuration()));
    CHECK_EQ(runtime.Configuration().text_ai_choice, "own");
    runtime.Stop();
  }
  // Signed out of ChatGPT meanwhile.
  ready = false;
  wb::Runtime again(kNothing, {}, kClock, kNobody, probe);
  again.ServiceAiOffered(kOffer);
  CHECK(!wb::AsksServiceAi(again.Configuration()));
  again.Stop();
}

TEST(service_ai, WhenItGoesTheOneBeforeComesBack) {
  const OwnSettings own;
  const auto probe = [](const wb::Settings&, const std::function<bool()>&) { return wb::Runtime::Readiness{false, {}}; };
  const auto start = [&] { return std::make_unique<wb::Runtime>(kNothing, wb::Runtime::TranslationResources{}, kClock, kNobody, probe); };
  std::string error;
  auto runtime = start();
  auto config = runtime->Configuration();
  config.connections.push_back(Own("unused"));
  config.connections.push_back(Own("mine"));
  REQUIRE(runtime->Configure(config, L"", false, &error));
  // ChatGPT was in place, and the one never used stays so.
  runtime->ServiceAiOffered(kOffer);
  REQUIRE(wb::AsksServiceAi(runtime->Configuration()));
  runtime->ServiceAiOffered(std::nullopt);
  CHECK_EQ(runtime->Configuration().active_connection, "codex");
  // Chosen on the page of the connections, with an editor that knew nothing of it, and kept over a restart.
  for (const bool in_editor : {false, true}) {
    config = runtime->Configuration();
    REQUIRE(wb::SelectConnection(&config, "mine"));
    REQUIRE(runtime->Configure(config, L"", false, &error));
    runtime->ServiceAiOffered(kOffer);
    if (in_editor) {
      auto edited = runtime->Configuration();
      REQUIRE(wb::SelectConnection(&edited, wb::kServiceAiConnection));
      REQUIRE(runtime->Configure(edited, L"", false, &error));
    } else REQUIRE(runtime->UseServiceAi());
    REQUIRE(wb::AsksServiceAi(runtime->Configuration()));
    runtime->Stop();
    runtime = start();
    REQUIRE(wb::AsksServiceAi(runtime->Configuration()));
    runtime->ServiceAiOffered(std::nullopt);
    CHECK_EQ(runtime->Configuration().active_connection, "mine");
  }
  // It is gone as well: still not the one that was never used.
  runtime->ServiceAiOffered(kOffer);
  REQUIRE(runtime->UseServiceAi());
  config = runtime->Configuration();
  std::erase_if(config.connections, [](const auto& connection) { return connection.id == "mine"; });
  REQUIRE(runtime->Configure(config, L"", false, &error));
  runtime->ServiceAiOffered(std::nullopt);
  CHECK_EQ(runtime->Configuration().active_connection, "codex");
  runtime->Stop();
}

TEST(service_ai, TranslatesInTheBuffer) {
  const OwnSettings own;
  Program program;
  program.SignIn();
  program.site->account.PlanAi({Said({"Hel", "lo.", "\n"})});
  const wb::TextGenerator service = [&](const auto& config, const auto& job, const auto& chunk, const auto& cancelled, std::string* error) {
    return program.service->Generate(config, job, chunk, cancelled, error);
  };
  wb::Runtime runtime([&](const wb::Settings& config, const wb::Generation& job, const auto& chunk, const auto& cancelled, std::string* error) {
    return wb::GenerateTextWith(service, config, job, chunk, cancelled, error);
  }, {}, kClock, kNobody);
  auto config = runtime.Configuration();
  config.translation_provider = "ai";
  std::string error;
  REQUIRE(runtime.Configure(config, L"", false, &error));
  runtime.ServiceAiOffered(kOffer);
  REQUIRE(wb::AsksServiceAi(runtime.Configuration()));
  runtime.Bind(0);
  runtime.Paste("你好。");
  runtime.Generate(true);
  EVENTUALLY(!runtime.Snapshot().value("busy", true) && !program.site->account.seen().ai_bodies.empty());
  CHECK_EQ(runtime.Snapshot().value("result", ""), "Hello. ");
  runtime.Stop();
}

// The runtime gives every job a `snapshot`, whoever answers it.
TEST(service_ai, ClaudeTranslatesAsWell) {
  ChatGpt program;
  auto settings = Fresh();
  settings.translation_provider = "ai";
  settings.target_language = "Chinese";
  settings.connections.push_back({"claude", "Claude", wb::kClaudeKind, "", "", program.Is(L"claude")});
  REQUIRE(wb::SelectConnection(&settings, "claude"));
  wb::Generation job;
  job.instruction = "Translate."; job.source = "Hello. Second."; job.translation = true;
  job.model = "claude-opus-5-5"; job.effort = "high";
  job.snapshot = [](const std::string&) { return true; };
  std::string error, text;
  CHECK_MSG(wb::GenerateTextWith({}, settings, job, [&](const std::string& more) { text += more; return true; }, [] { return false; }, &error), error);
  CHECK_EQ(text, "你好。第二句💡。");
}

TEST(service_ai, OnlyItsConnectionGoesToTheAccount) {
  int asked = 0;
  const wb::TextGenerator service = [&](const auto&, const auto&, const auto& chunk, const auto&, std::string*) { ++asked; return chunk("好"); };
  auto settings = Fresh();
  wb::SyncServiceAi(&settings, kOffer, false);
  wb::Generation job;
  job.instruction = "润色"; job.source = "你好";
  std::string error, text;
  const auto take = [&](const std::string& more) { text += more; return true; };
  CHECK_MSG(wb::GenerateTextWith(service, settings, job, take, [] { return false; }, &error), error);
  CHECK(asked == 1 && text == "好");
  CHECK(!wb::GenerateText(settings, job, take, [] { return false; }, &error));
  CHECK_EQ(error, "请先在设置 > 账号中登录。");
}

namespace {
// The page in a window nobody sees.
struct Shown {
  explicit Shown(wb::AccountView first, unsigned dpi = 96) : view(std::move(first)) {
    parent = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 900, 700, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    wb::AccountPageActions actions;
    actions.view = [this] { return view; };
    actions.shown = [this] { done.push_back("shown"); };
    actions.sign_in = [this] { done.push_back("sign_in"); };
    actions.cancel_sign_in = [this] { done.push_back("cancel"); };
    actions.retry = [this] { done.push_back("retry"); };
    actions.sign_out = [this] { done.push_back("sign_out"); };
    actions.confirm_deleted = [this] { done.push_back("confirm_deleted"); };
    actions.forget_conversations = [this] { done.push_back("forget"); };
    actions.use_service_ai = [this] { done.push_back("use"); };
    actions.delete_account = [this](std::string password) { done.push_back("delete " + password); };
    actions.improve = [this](bool agree) { done.push_back(agree ? "improve" : "do not improve"); };
    actions.use_server = [this](std::string address) { done.push_back("server " + address); };
    actions.outcomes = [this] { return std::exchange(outcomes, {}); };
    actions.open = [this](const std::string& address) { done.push_back("open " + address); return can_open; };
    actions.ask = [this](HWND, const std::string& title, const std::string&) { done.push_back("ask " + title); return agrees; };
    actions.tell = [this](HWND, const std::string& title, const std::string& text) { done.push_back("tell " + title + " " + text); };
    page = std::make_unique<wb::AccountPage>(parent, std::move(actions));
    page->Layout(true, 0, {0, 0, 650, 600}, dpi, rimes::windows::ui::DefaultThemeId());
  }
  ~Shown() { page.reset(); DestroyWindow(parent); }
  HWND Button(AccountCommand command) { return GetDlgItem(page->window(), wb::AccountPage::ControlId(command)); }
  bool Offers(AccountCommand command) {
    const auto button = Button(command);
    return button && (GetWindowLongPtrW(button, GWL_STYLE) & WS_VISIBLE) && IsWindowEnabled(button);
  }
  void Press(AccountCommand command) {
    REQUIRE(Button(command));
    SendMessageW(page->window(), WM_COMMAND, MAKEWPARAM(wb::AccountPage::ControlId(command), BN_CLICKED), reinterpret_cast<LPARAM>(Button(command)));
  }
  void Update(const std::function<void(wb::AccountView&)>& change) { change(view); page->Refresh(); }
  std::string Last() const { return done.empty() ? "" : done.back(); }

  HWND parent = nullptr;
  wb::AccountView view;
  std::vector<wb::AccountOutcome> outcomes;
  bool agrees = false, can_open = true;
  std::vector<std::string> done;
  std::unique_ptr<wb::AccountPage> page;
};
wb::AccountView SignedIn(bool with_password = true) {
  wb::AccountView view;
  view.state.loaded = view.state.ai_checked = true;
  view.state.phase = Phase::SignedIn;
  ServiceCredentials credentials;
  if (with_password) credentials.email = "name@example.com";
  credentials.improvement = true;
  view.state.credentials = credentials;
  view.state.ai = *kOffer;
  view.state.ai_allowance = ServiceAiAllowance(300, 298);
  view.host = "svc.test"; view.account_page = "https://svc.test/account/"; view.privacy_page = "https://svc.test/privacy/";
  return view;
}
}  // namespace

TEST(account_page, FollowsTheAccount) {
  wb::AccountView signed_out;
  signed_out.state.loaded = true;
  Shown shown(signed_out);
  CHECK_EQ(shown.Last(), "shown");
  CHECK(shown.Offers(AccountCommand::kSignIn) && !shown.Offers(AccountCommand::kSignOut));
  shown.Press(AccountCommand::kSignIn);
  CHECK_EQ(shown.Last(), "sign_in");
  shown.Update([](auto& view) { view.state.phase = Phase::SigningIn; view.state.busy = true; });
  CHECK(!shown.Offers(AccountCommand::kSignIn) && shown.Offers(AccountCommand::kCancelSignIn));
  shown.Press(AccountCommand::kSignIn);
  CHECK_MSG(shown.Last() == "sign_in" && shown.done.size() == 2, "a button that waits does nothing");
  shown.Press(AccountCommand::kCancelSignIn);
  CHECK_EQ(shown.Last(), "cancel");
  shown.Update([](auto& view) { view = SignedIn(); });
  CHECK(!shown.Offers(AccountCommand::kSignIn) && shown.Offers(AccountCommand::kSignOut) && shown.Offers(AccountCommand::kUseServiceAi));
  shown.Press(AccountCommand::kUseServiceAi);
  CHECK_EQ(shown.Last(), "use");
  shown.Press(AccountCommand::kPrivacy);
  CHECK_EQ(shown.Last(), "open https://svc.test/privacy/");
  // Asked first, and nothing happens on a no.
  shown.Press(AccountCommand::kSignOut);
  CHECK_EQ(shown.Last(), "ask 退出登录？");
  shown.agrees = true;
  shown.Press(AccountCommand::kSignOut);
  CHECK_EQ(shown.Last(), "sign_out");
  shown.Press(AccountCommand::kForgetConversations);
  CHECK_EQ(shown.Last(), "forget");
}

TEST(account_page, ASwitchStaysWhereItWasPut) {
  Shown shown(SignedIn());
  const auto name = [&] { wchar_t text[128]{}; GetWindowTextW(shown.Button(AccountCommand::kImprove), text, 128); return std::wstring(text); };
  CHECK(name().ends_with(L"，已打开"));
  shown.Press(AccountCommand::kImprove);
  CHECK_EQ(shown.Last(), "do not improve");
  shown.Update([](auto& view) { view.action = AccountAction::kImprove; view.wanted = false; });
  CHECK(name().ends_with(L"，已关闭"));
  CHECK(!shown.Offers(AccountCommand::kImprove));
  shown.outcomes = {{AccountAction::kImprove, false, false, "连不上"}};
  shown.Update([](auto& view) { view.action = AccountAction::kNone; });
  CHECK(name().ends_with(L"，已打开"));
  CHECK_EQ(shown.Last(), "tell 没有关掉 连不上");
  shown.outcomes = {{AccountAction::kForgetConversations, true, true, {}}};
  shown.page->Refresh();
  CHECK_EQ(shown.Last(), "tell " + service_text::ConversationsDeleted(true).first + " " + service_text::ConversationsDeleted(true).second);
  shown.can_open = false;
  shown.Press(AccountCommand::kReport);
  CHECK(shown.Last().starts_with("tell 没有可用的邮件 App"));
}

TEST(account_page, DeletingAsksForThePasswordOnceMore) {
  Shown shown(SignedIn());
  const auto window = [] { const auto found = wb::ToolWindow::Find(L"Rimes.AccountDeletion"); return found ? found->window() : nullptr; };
  shown.Press(AccountCommand::kDeleteAccount);
  REQUIRE(window());
  constexpr int kPassword = 4, kProblem = 5, kDelete = 7;
  CHECK(!IsWindowEnabled(GetDlgItem(window(), kDelete)));
  CHECK((GetWindowLongPtrW(GetDlgItem(window(), kPassword), GWL_STYLE) & ES_PASSWORD) != 0);
  SetWindowTextW(GetDlgItem(window(), kPassword), L"stand-in");
  SendMessageW(window(), WM_COMMAND, MAKEWPARAM(kPassword, EN_CHANGE), reinterpret_cast<LPARAM>(GetDlgItem(window(), kPassword)));
  CHECK(IsWindowEnabled(GetDlgItem(window(), kDelete)));
  SendMessageW(window(), WM_COMMAND, MAKEWPARAM(kDelete, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(window(), kDelete)));
  CHECK_EQ(shown.Last(), "delete stand-in");
  shown.outcomes = {{AccountAction::kDeleteAccount, true, false, "密码不对"}};
  shown.page->Refresh();
  wchar_t problem[128]{}; GetWindowTextW(GetDlgItem(window(), kProblem), problem, 128);
  CHECK(std::wstring(problem) == L"密码不对");
  // Gone, and so is the window.
  shown.Update([](auto& view) { view.state = {}; view.state.loaded = view.state.account_deleted = true; });
  CHECK(!window());

  Shown other(SignedIn(false));
  other.Press(AccountCommand::kDeleteAccount);
  REQUIRE(window());
  CHECK_MSG(!GetDlgItem(window(), kPassword), "no password to ask for");
  CHECK(GetDlgItem(window(), 8) && GetDlgItem(window(), 9));
  other.page.reset();
  CHECK(!window());
}

namespace {
wb::AccountView OnOwnServer(wb::AccountView view) {
  view.state.address = "https://192.168.1.20:8443";
  view.state.is_official = false;
  if (view.state.phase != Phase::SignedIn) return view;
  view.state.credentials->address = view.state.address;
  // As the service hands it on there: no 犀术AI and no choice about it.
  view.state.ai.reset(); view.state.ai_allowance.reset();
  view.host = "192.168.1.20:8443"; view.account_page = "https://192.168.1.20:8443/account/"; view.privacy_page = "https://192.168.1.20:8443/privacy/";
  return view;
}
HWND ServerWindow() {
  const auto found = wb::ToolWindow::Find(L"Rimes.ServerAddress");
  return found ? found->window() : nullptr;
}
}  // namespace

TEST(account_page, TheServerAddressIsAskedInAWindow) {
  constexpr int kEdit = 2, kSave = 4, kWarning = 5;
  wb::AccountView signed_out;
  signed_out.state.loaded = true;
  Shown shown(signed_out);
  CHECK(shown.Offers(AccountCommand::kChangeServer));
  shown.Press(AccountCommand::kChangeServer);
  REQUIRE(ServerWindow());
  CHECK_MSG(!GetDlgItem(ServerWindow(), kWarning), "nobody is signed in: nothing to warn of");
  CHECK_MSG(GetWindowTextLengthW(GetDlgItem(ServerWindow(), kEdit)) == 0, "the official service is an empty field");
  SetWindowTextW(GetDlgItem(ServerWindow(), kEdit), L"192.168.1.20:8443");
  SendMessageW(ServerWindow(), WM_COMMAND, MAKEWPARAM(kSave, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(ServerWindow(), kSave)));
  CHECK_EQ(shown.Last(), "server 192.168.1.20:8443");
  DestroyWindow(ServerWindow());
  CHECK(!ServerWindow());
  // Why not is said afterwards.
  shown.outcomes = {{AccountAction::kUseServer, true, false, service_text::ServerInvalid(true)}};
  shown.page->Refresh();
  CHECK_EQ(shown.Last(), "tell 没有更改 " + service_text::ServerInvalid(true));
  shown.outcomes = {{AccountAction::kUseServer, true, true, {}}};
  const auto told = shown.done.size();
  shown.page->Refresh();
  CHECK_MSG(shown.done.size() == told, "done shows by itself");

  // Signed in at a server of the user's own: the warning, and the address in use for a change of one digit.
  shown.Update([](auto& view) { view = OnOwnServer(SignedIn()); });
  shown.Press(AccountCommand::kChangeServer);
  REQUIRE(ServerWindow());
  CHECK(GetDlgItem(ServerWindow(), kWarning));
  REQUIRE(Find(wb::AccountItems(shown.view, Now()), "服务器地址"));
  CHECK_EQ(Find(wb::AccountItems(shown.view, Now()), "服务器地址")->text, "192.168.1.20:8443");
  wchar_t held[300]{};
  GetWindowTextW(GetDlgItem(ServerWindow(), kEdit), held, 300);
  CHECK(std::wstring(held) == L"https://192.168.1.20:8443");
  // Nothing lies on anything else, and all of it is inside the window.
  {
    RECT client{};
    GetClientRect(ServerWindow(), &client);
    std::vector<RECT> boxes;
    for (const int id : {1, kWarning, kEdit, 3, kSave}) {
      RECT box{};
      GetWindowRect(GetDlgItem(ServerWindow(), id), &box);
      MapWindowPoints(nullptr, ServerWindow(), reinterpret_cast<POINT*>(&box), 2);
      CHECK_MSG(box.left >= 0 && box.top >= 0 && box.right <= client.right && box.bottom <= client.bottom, std::to_string(id) + " is cut off");
      RECT both{};
      for (const auto& other : boxes) CHECK_MSG(!IntersectRect(&both, &box, &other), std::to_string(id) + " lies on another");
      boxes.push_back(box);
    }
  }
  // Signed out meanwhile: what the window says of signing out is no longer so.
  shown.Update([&](auto& view) { view = OnOwnServer(signed_out); });
  CHECK(!ServerWindow());
  shown.Press(AccountCommand::kChangeServer);
  REQUIRE(ServerWindow());
  shown.page.reset();
  CHECK(!ServerWindow());
}

// For whoever reviews the page. Only where XSIME_TEST_PICTURES names a folder.
TEST(account_page, PicturesOfTheServerAddress) {
  wchar_t folder[1024]{};
  if (!GetEnvironmentVariableW(L"XSIME_TEST_PICTURES", folder, 1024)) return;
  const auto com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  const std::filesystem::path pictures(folder);
  // A window is drawn once it has had its messages.
  const auto settle = [] {
    const auto end = GetTickCount64() + 400;
    while (GetTickCount64() < end) {
      MSG message{};
      while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) { TranslateMessage(&message); DispatchMessageW(&message); }
      ::Sleep(10);
    }
  };
  wb::AccountView signed_out;
  signed_out.state.loaded = true;
  const auto page = [&](const wb::AccountView& view, const wchar_t* name) {
    wb::SettingsUiCallbacks callbacks;
    callbacks.load = [] { return Fresh(); };
    callbacks.account.view = [view] { return view; };
    wb::SettingsUiHost host(std::move(callbacks));
    host.OpenPage(nullptr, rimes::windows::ui::SettingsPage::kAccount);
    REQUIRE(host.hwnd());
    settle();
    wb::SaveWindowPicture(host.hwnd(), pictures / name);
  };
  page(signed_out, L"account-server-official-signed-out.png");
  page(OnOwnServer(signed_out), L"account-server-own-signed-out.png");
  page(OnOwnServer(SignedIn()), L"account-server-own-signed-in.png");
  const auto window = [&](const wb::AccountView& view, const wchar_t* name) {
    Shown shown(view);
    shown.Press(AccountCommand::kChangeServer);
    REQUIRE(ServerWindow());
    settle();
    wb::SaveWindowPicture(ServerWindow(), pictures / name);
  };
  window(signed_out, L"account-server-window-signed-out.png");
  window(OnOwnServer(SignedIn()), L"account-server-window-signed-in.png");
  if (SUCCEEDED(com)) CoUninitialize();
}

TEST(account_page, EverythingCanBeReachedAtEveryScale) {
  for (const unsigned dpi : {96U, 144U, 192U}) {
    Shown shown(SignedIn(), dpi);
    shown.page->Layout(true, 0, {0, 0, 620, 300}, dpi, rimes::windows::ui::DefaultThemeId());
    RECT page{}; GetClientRect(shown.page->window(), &page);
    const auto inside = [&](AccountCommand command) {
      RECT box{}; GetWindowRect(shown.Button(command), &box);
      MapWindowPoints(nullptr, shown.page->window(), reinterpret_cast<POINT*>(&box), 2);
      return box.left >= 0 && box.right <= page.right && box.top >= 0 && box.bottom <= page.bottom;
    };
    CHECK(inside(AccountCommand::kManage));
    CHECK(!inside(AccountCommand::kDeleteAccount));
    SendMessageW(shown.page->window(), WM_VSCROLL, SB_BOTTOM, 0);
    CHECK(inside(AccountCommand::kDeleteAccount));
    for (int step = 0; step < 40; ++step) SendMessageW(shown.page->window(), WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
    CHECK(inside(AccountCommand::kManage));
  }
}

TEST(account_page, TheProgramCanEndWhileItAsksOrTells) {
  constexpr UINT_PTR kEverySoOften = 11;
  for (const bool timer : {true, false}) {
    // Whoever still reads the settings once they are gone does not get past this.
    void* const place = VirtualAlloc(nullptr, sizeof(wb::SettingsUiHost), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    REQUIRE(place);
    wb::SettingsUiHost* host = nullptr;
    int told = 0;
    bool have = false;
    wb::SettingsUiCallbacks callbacks;
    callbacks.load = [] { return Fresh(); };
    callbacks.account.view = [] { return SignedIn(); };
    callbacks.account.outcomes = [&] {
      return std::exchange(have, false) ? std::vector<wb::AccountOutcome>{{AccountAction::kForgetConversations, true, true, {}},
                                                                          {AccountAction::kForgetConversations, true, true, {}}}
                                        : std::vector<wb::AccountOutcome>{};
    };
    callbacks.account.tell = [&](HWND, const std::string&, const std::string&) {
      if (++told > 1) return;
      host->~SettingsUiHost();
      DWORD before = 0;
      VirtualProtect(place, sizeof(wb::SettingsUiHost), PAGE_NOACCESS, &before);
    };
    host = new (place) wb::SettingsUiHost(std::move(callbacks));
    host->OpenPage(nullptr, rimes::windows::ui::SettingsPage::kAccount, 0, false);
    const HWND window = host->hwnd();
    REQUIRE(window);
    have = true;
    if (timer) SendMessageW(window, WM_TIMER, kEverySoOften, 0);
    else host->AccountChanged();
    CHECK_EQ(told, 1);
    CHECK(!IsWindow(window));
    VirtualFree(place, 0, MEM_RELEASE);
  }
}
}  // namespace xsime::service::testing
