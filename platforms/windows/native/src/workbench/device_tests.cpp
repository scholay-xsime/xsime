// The user's own devices in the Broker: pairing, sending, receiving into Mailbox and synced
// settings, against stand-ins for the service and a second program on the same account.
#include <Windows.h>
#include <commctrl.h>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <memory>

#include "../../../../../Shared/ServiceCore/device_link_text.hpp"
#include "../../../../../Shared/ServiceCore/service_text.hpp"
#include "../../../../../Shared/ServiceCore/tests/whole_site.hpp"
#include "../peripherals/store.hpp"
#include "account_page.hpp"
#include "account_service.hpp"
#include "device_inbox.hpp"
#include "phone_sending.hpp"
#include "runtime.hpp"
#include "synced_values.hpp"
#include "tool_window.hpp"
#include "translation_languages.hpp"

namespace xsime::service::testing {
namespace {
namespace wb = rimes::windows::workbench;
namespace store = rimes::windows::peripherals;
namespace names = synced_settings;
namespace words = device_link_text;
using wb::AccountAction; using wb::AccountCommand; using wb::AccountItem; using wb::AccountTab;
using Phase = ServiceAccountState::Phase;
using Pairing = DevicePairingState::Kind;
using Sync = SettingsSyncState::Kind;

struct OwnFolder {
  OwnFolder() {
    wchar_t value[32768]{};
    GetEnvironmentVariableW(L"LOCALAPPDATA", value, 32768);
    previous = value;
    std::filesystem::create_directories(folder / "RIMES");
    SetEnvironmentVariableW(L"LOCALAPPDATA", (folder / "RIMES").parent_path().c_str());
  }
  ~OwnFolder() { SetEnvironmentVariableW(L"LOCALAPPDATA", previous.c_str()); }
  const TemporaryFolder folder;
  std::wstring previous;
};
double Took(const std::function<void()>& work) {
  const auto start = std::chrono::steady_clock::now();
  work();
  return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

// The way to the service, on which the word that a text has arrived can get lost.
class Way final : public Transport {
 public:
  explicit Way(std::shared_ptr<Transport> site) : site_(std::move(site)) {}
  std::atomic_bool loses_word = false;
  std::atomic_int lost = 0;
  void Stream(const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data, const CancelToken& cancel) override {
    if (loses_word && request.url.find("/api/relay/ack") != std::string::npos) { ++lost; throw NetworkError("lost"); }
    site_->Stream(request, status, data, cancel);
  }

 private:
  const std::shared_ptr<Transport> site_;
};

// This computer as the Broker puts it together, with its settings and its Mailbox.
struct Computer {
  explicit Computer(std::shared_ptr<ContractSite> devices, bool member = true) : site(std::make_shared<WholeSite>(std::move(devices))) {
    if (!member) site->account.Set([](auto& s) { s.membership = nullptr; });
    runtime.reset(new wb::Runtime([this](const wb::Settings&, const wb::Generation&, const std::function<bool(const std::string&)>& chunk, const std::function<bool()>& cancelled, std::string*) {
      while (writes && !cancelled()) ::Sleep(5);
      return !cancelled() && chunk("Hello.\n");
    }, {}, [] { return GetTickCount64(); }, [] { return std::uint32_t{0}; }));
    Open();
  }
  ~Computer() { service.reset(); runtime->Stop(); }
  void Open() {
    service.reset();
    wb::AccountService::Parts parts;
    parts.folder = folder / "Service";
    parts.open = [this](const std::string& page) { const std::lock_guard lock(mutex); opened = page; return true; };
    parts.make = [this](const std::filesystem::path&) {
      UserServiceParts made;
      made.transport = way;
      made.secrets = secrets;
      made.device_secrets = device_secrets;
      made.platform = Platform::Windows;
      made.device_name = "书房的电脑";
      made.address = "https://svc.test";
      made.official = "https://svc.test"; // the stand-in plays the official service
      made.pace = 0.03;
      return made;
    };
    inbox = std::make_shared<wb::DeviceInbox>(folder / "Library");
    settings = std::make_shared<wb::SyncedSettings>(*runtime, patience);
    service = std::make_unique<wb::AccountService>(std::move(parts));
    service->Provide(inbox, settings, [settings = settings] { settings->Stop(); });
  }
  void Settled() { EVENTUALLY(service->View().action == AccountAction::kNone && !service->View().state.busy); }
  void SignIn() {
    REQUIRE(service->SignIn());
    EVENTUALLY([&] { const std::lock_guard lock(mutex); return !opened.empty(); }());
    EVENTUALLY(service->View().state.phase == Phase::SigningIn);
    EVENTUALLY([&] { const std::lock_guard lock(mutex); return service->Answer(site->account.Agree(opened)); }());
    Settled();
    REQUIRE(service->View().state.phase == Phase::SignedIn);
    EVENTUALLY(service->DeviceState().is_signed_in);
  }
  std::vector<AccountItem> Items(AccountTab tab, bool may_allow = false) {
    auto view = service->View();
    view.may_allow = may_allow;
    return wb::AccountItems(view, Now(), tab);
  }
  std::vector<rimes::windows::core::Json> Mail() {
    std::vector<rimes::windows::core::Json> all;
    for (const auto& record : store::Store(folder / "Library").List(store::Module::Inbox)) all.push_back(record);
    return all;
  }
  // The last word on what was sent just now.
  wb::SendNote Told(std::uint64_t id) {
    wb::SendNote last;
    EVENTUALLY([&] {
      for (auto& note : service->TakeSendNotes()) if (note.id == id && note.last) last = std::move(note);
      return last.id == id;
    }());
    return last;
  }
  wb::Settings Stored() { return *runtime->StoredSettings(); }

  const OwnFolder own;
  const TemporaryFolder folder;
  const std::shared_ptr<WholeSite> site;
  const std::shared_ptr<Way> way = std::make_shared<Way>(site);
  const std::shared_ptr<MemoryStore> secrets = std::make_shared<MemoryStore>();
  const std::shared_ptr<MemoryDeviceSecretStore> device_secrets = std::make_shared<MemoryDeviceSecretStore>();
  std::atomic_bool writes = false;
  std::chrono::milliseconds patience = std::chrono::seconds(20);
  std::mutex mutex;
  std::string opened;
  std::unique_ptr<wb::Runtime> runtime;
  std::shared_ptr<wb::DeviceInbox> inbox;
  std::shared_ptr<wb::SyncedSettings> settings;
  std::unique_ptr<wb::AccountService> service;
};

// A phone with the same account: another program built on ServiceCore.
struct PhoneProgram {
  explicit PhoneProgram(std::shared_ptr<ContractSite> devices, std::string name = "口袋里的手机", SettingValues start = {})
      : site(std::make_shared<WholeSite>(std::move(devices))), name(std::move(name)), settings(std::make_shared<TestSettings>(start)) {
    Open();
    service->page().SignIn([&](const std::string& page) { return site->account.Agree(page); });
    REQUIRE(service->page().state().phase == Phase::SignedIn);
    EVENTUALLY(link().State().is_signed_in);
  }
  void Open() {
    UserServiceParts parts;
    parts.transport = site;
    parts.secrets = secrets;
    parts.device_secrets = device_secrets;
    parts.folder = folder / "service";
    parts.platform = Platform::Ios;
    parts.device_name = name;
    parts.inbox = inbox;
    parts.settings = settings;
    parts.address = "https://svc.test";
    parts.official = "https://svc.test"; // the stand-in plays the official service
    parts.pace = 0.03;
    service = std::make_unique<UserService>(std::move(parts));
  }
  DeviceLink& link() { return service->devices(); }

  const std::shared_ptr<WholeSite> site;
  const std::string name;
  const TemporaryFolder folder;
  const std::shared_ptr<MemoryStore> secrets = std::make_shared<MemoryStore>();
  const std::shared_ptr<MemoryDeviceSecretStore> device_secrets = std::make_shared<MemoryDeviceSecretStore>();
  const std::shared_ptr<TestInbox> inbox = std::make_shared<TestInbox>();
  const std::shared_ptr<TestSettings> settings;
  std::unique_ptr<UserService> service;
};

void Pair(Computer& computer, PhoneProgram& phone) {
  computer.service->ShowDevices();
  phone.service->ShowDevices();
  EVENTUALLY(computer.service->DeviceState().is_loaded);
  EVENTUALLY(computer.service->ShowCode());
  EVENTUALLY(computer.service->DeviceState().pairing.kind == Pairing::Showing);
  phone.link().Scan(computer.service->DeviceState().pairing.code);
  EVENTUALLY(computer.service->DeviceState().pairing.kind == Pairing::Asking);
  computer.service->AllowPairing();
  EVENTUALLY(phone.link().State().pairing.kind == Pairing::Paired && computer.service->DeviceState().pairing.kind == Pairing::Paired);
  const auto has = [&] {
    for (const auto& device : computer.service->DeviceState().Phones()) if (device.name == phone.name) return true;
    return false;
  };
  EVENTUALLY(has() && !phone.link().State().Recipients().empty());
  computer.Settled();
}
wb::Phone PhoneOf(Computer& computer, const std::string& name = "口袋里的手机") {
  for (const auto& phone : wb::OfferPhones(computer.service->DeviceState()).phones) if (phone.name == name) return phone;
  REQUIRE(false);
  return {};
}
std::uint64_t Send(Computer& computer, const std::string& text, const wb::Phone& to, const std::string& title = {}) {
  return computer.service->SendText(text, title, *DeviceId::FromText(to.id), to.name);
}

std::string All(const std::vector<AccountItem>& items) {
  std::string all;
  for (const auto& item : items) {
    all += item.title + "\n" + item.text + "\n" + item.detail + "\n" + item.countdown + "\n";
    for (const auto& button : item.buttons) all += button.title + "\n";
  }
  return all;
}
bool Has(const std::vector<AccountItem>& items, std::string_view part) { return All(items).find(part) != std::string::npos; }
const AccountItem* Find(const std::vector<AccountItem>& items, std::string_view title) {
  for (const auto& item : items) if (item.title == title) return &item;
  return nullptr;
}
// Nothing may sound as if a membership could be bought, or say where the server stands.
void CheckWords(const std::vector<AccountItem>& items) {
  const auto all = All(items);
  for (const auto* word : {"购买", "开通", "升级", "续费", "订阅", "兑换", "RIMES", "Center", "香港", "这台 Mac"}) CHECK_MSG(all.find(word) == std::string::npos, word);
}
ReceivedDeviceText Text(const std::string& id, const std::string& text, const std::string& title = {}) {
  return {id, text, title, DeviceIdentity::Create().id(), "口袋里的手机", Platform::Ios, Now()};
}
}  // namespace

TEST(devices, NothingHappensForWhoeverIsNotSignedIn) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.service->Resume();
  CHECK(!computer.service->DeviceState().is_loaded);
  CHECK(wb::OfferPhones(computer.service->DeviceState()).phones.empty());
  computer.service->Refresh();
  computer.service->SettingsChanged();
  computer.service->InboxHasRoom();
  computer.service->ShowDevices();
  EVENTUALLY(computer.service->View().state.loaded);
  // All three pages offer the same: signing in.
  for (const auto tab : {AccountTab::kAccount, AccountTab::kDevices, AccountTab::kSync}) {
    const auto items = computer.Items(tab);
    // 账号 also says which service it is, and nowhere else.
    REQUIRE(items.size() == (tab == AccountTab::kAccount ? 3u : 1u));
    CHECK_EQ(items.at(0).title, "登录犀术IME 账号");
    CHECK(Has(items, "会员还可以在自己的手机和电脑之间传文字、同步设置。"));
    CheckWords(items);
  }
  const auto id = computer.service->SendText("你好", "", DeviceIdentity::Create().id(), "手机");
  const auto note = computer.Told(id);
  CHECK(note.problem);
  CHECK_EQ(note.text, words::Sending(DeviceSendError::Kind::SignedOut, true));
  CHECK_MSG(devices->paths().empty(), "nothing was asked");
  CHECK(computer.Mail().empty());
}

TEST(devices, WhoIsNotAMemberIsToldSoAndNothingMore) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices, false);
  computer.SignIn();
  computer.service->ShowDevices();
  EVENTUALLY(computer.service->DeviceState().is_loaded);
  auto items = computer.Items(AccountTab::kDevices);
  CheckWords(items);
  REQUIRE(Find(items, "配对手机"));
  CHECK_EQ(Find(items, "配对手机")->text, words::MembersOnly(true));
  CHECK(!Find(items, "配对手机")->buttons.at(0).enabled);
  items = computer.Items(AccountTab::kSync);
  CheckWords(items);
  const auto* row = Find(items, "在我的设备之间同步设置");
  REQUIRE(row);
  CHECK_EQ(row->text, words::MembersOnly(true));
  CHECK(row->on == false && !row->buttons.at(0).enabled);
}

TEST(devices, AMembershipThatEndsTakesSendingWithIt) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.SignIn();
  PhoneProgram phone(devices);
  Pair(computer, phone);
  const auto to = PhoneOf(computer);
  auto offer = wb::OfferPhones(computer.service->DeviceState());
  CHECK(offer.allowed && offer.title == L"发送到手机" && offer.help == L"发送到“口袋里的手机”");
  computer.site->account.Set([](auto& s) { s.membership = nullptr; });
  REQUIRE(computer.service->Retry());
  EVENTUALLY(!computer.service->DeviceState().can_send);
  offer = wb::OfferPhones(computer.service->DeviceState());
  CHECK(!offer.allowed && offer.title == L"发送到手机（会员功能）" && offer.help == wb::Wide(words::MembersOnly(true)));
  const auto note = computer.Told(Send(computer, "你好", to));
  CHECK(note.problem && note.text == words::Sending(DeviceSendError::Kind::Membership, true));
  CHECK(phone.inbox->texts().empty());
}

TEST(devices, WithoutAPairedPhoneNothingIsOffered) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.SignIn();
  PhoneProgram phone(devices);
  phone.service->ShowDevices();
  computer.service->ShowDevices();
  EVENTUALLY(!computer.service->DeviceState().unpaired.empty());
  CHECK(wb::OfferPhones(computer.service->DeviceState()).phones.empty());
  const auto items = computer.Items(AccountTab::kDevices);
  CHECK(Find(items, "账号里的其他设备") && Find(items, "口袋里的手机"));
  CHECK_MSG(Find(items, "口袋里的手机")->buttons.empty(), "there is nothing to remove yet");
  const auto device = computer.service->DeviceState().unpaired.at(0);
  const auto note = computer.Told(computer.service->SendText("你好", "", device.id, device.name));
  CHECK(note.problem && note.text == words::Sending(DeviceSendError::Kind::NotPaired, true));
}

TEST(devices, APhoneIsPairedByItsCode) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.SignIn();
  PhoneProgram phone(devices);
  computer.service->ShowDevices();
  phone.service->ShowDevices();
  EVENTUALLY(computer.service->DeviceState().is_loaded);
  CHECK_EQ(Find(computer.Items(AccountTab::kDevices), "配对手机")->text, "");
  REQUIRE(computer.service->ShowCode());
  EVENTUALLY(computer.service->DeviceState().pairing.kind == Pairing::Showing);
  computer.Settled();
  auto items = computer.Items(AccountTab::kDevices);
  const auto* code = Find(items, "用手机扫描");
  REQUIRE(code);
  CHECK(code->kind == AccountItem::Kind::kCode && !code->code.empty());
  CHECK_EQ(code->text, words::PairingSteps(true));
  CHECK(code->countdown.starts_with("还有 ") && code->countdown.find(':') != std::string::npos);
  CHECK_MSG(!Has(items, code->code), "the code is drawn and never written out");
  CheckWords(items);

  phone.link().Scan(code->code);
  EVENTUALLY(computer.service->DeviceState().pairing.kind == Pairing::Asking);
  items = computer.Items(AccountTab::kDevices);
  const auto* question = Find(items, words::PairingQuestion("口袋里的手机", Platform::Ios, true));
  REQUIRE(question);
  CHECK_EQ(question->text, words::PairingConsequences(true));
  CHECK(question->buttons.at(0).title == "不允许" && question->buttons.at(0).enabled);
  CHECK_MSG(question->buttons.at(1).title == "允许" && !question->buttons.at(1).enabled, "not before it was read");
  CHECK(Find(computer.Items(AccountTab::kDevices, true), question->title)->buttons.at(1).enabled);
  computer.service->AllowPairing();
  EVENTUALLY(computer.service->DeviceState().pairing.kind == Pairing::Paired);
  CHECK(Has(computer.Items(AccountTab::kDevices), "已和“口袋里的手机”配对"));
  EVENTUALLY(!wb::OfferPhones(computer.service->DeviceState()).phones.empty());
  CHECK_EQ(Find(computer.Items(AccountTab::kDevices), "口袋里的手机")->buttons.at(0).title, "移除…");

  // How it went has been read when the page is opened again.
  computer.service->HideDevices();
  computer.service->ShowDevices();
  EVENTUALLY(computer.service->DeviceState().pairing.kind == Pairing::Idle);
}

TEST(devices, ARefusedPhoneIsNotPaired) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.SignIn();
  PhoneProgram phone(devices);
  computer.service->ShowDevices();
  phone.service->ShowDevices();
  EVENTUALLY(computer.service->DeviceState().is_loaded);
  REQUIRE(computer.service->ShowCode());
  EVENTUALLY(computer.service->DeviceState().pairing.kind == Pairing::Showing);
  phone.link().Scan(computer.service->DeviceState().pairing.code);
  EVENTUALLY(computer.service->DeviceState().pairing.kind == Pairing::Asking);
  computer.service->DeclinePairing();
  EVENTUALLY(phone.link().State().pairing.kind == Pairing::Failed);
  CHECK(phone.link().State().pairing.failure->kind == DevicePairingFailure::Kind::Declined);
  EVENTUALLY(computer.service->DeviceState().pairing.kind != Pairing::Asking);
  CHECK(computer.service->DeviceState().Recipients().empty() && phone.link().State().Recipients().empty());
}

TEST(devices, AnExpiredCodeSaysSo) {
  wb::AccountView view;
  view.state.loaded = true;
  view.state.phase = Phase::SignedIn;
  view.devices.is_loaded = view.devices.is_signed_in = view.devices.can_send = view.devices.can_sync = true;
  view.devices.name = "书房的电脑";
  view.devices.pairing = DevicePairingState::Showing("code", 1000);
  CHECK_EQ(Find(wb::AccountItems(view, 1000 - 65.2, AccountTab::kDevices), "用手机扫描")->countdown, "还有 1:06");
  CHECK_EQ(Find(wb::AccountItems(view, 2000, AccountTab::kDevices), "用手机扫描")->countdown, "还有 0:00");
  view.devices.pairing = DevicePairingState::Failed(DevicePairingFailure::Kind::Expired);
  const auto items = wb::AccountItems(view, 1000, AccountTab::kDevices);
  const auto* card = Find(items, "没有配对");
  REQUIRE(card);
  CHECK(card->problem);
  CHECK_EQ(card->text, words::Pairing(DevicePairingFailure{DevicePairingFailure::Kind::Expired}, true));
  CHECK(card->buttons.at(1).title == "重新配对" && card->buttons.at(1).command == AccountCommand::kShowCode && card->buttons.at(1).enabled);
}

TEST(devices, ACodeNobodySeesIsVoid) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.SignIn();
  computer.service->ShowDevices();
  EVENTUALLY(computer.service->DeviceState().is_loaded);
  REQUIRE(computer.service->ShowCode());
  EVENTUALLY(computer.service->DeviceState().pairing.kind == Pairing::Showing);
  // The settings laid themselves out anew: the page is back at once.
  computer.service->HideDevices();
  computer.service->ShowDevices();
  Sleep(0.6);
  CHECK(computer.service->DeviceState().pairing.kind == Pairing::Showing);
  computer.service->HideDevices();
  EVENTUALLY(computer.service->DeviceState().pairing.kind == Pairing::Idle);
  // Left before the code was there.
  computer.Settled();
  REQUIRE(computer.service->ShowCode());
  computer.Settled();
  EVENTUALLY(computer.service->DeviceState().pairing.kind == Pairing::Idle);
}

TEST(devices, TextsGoBothWays) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.SignIn();
  PhoneProgram phone(devices);
  Pair(computer, phone);
  const auto to = PhoneOf(computer);
  const auto note = computer.Told(Send(computer, "从电脑来", to, wb::PhoneTitle("一篇笔记", true)));
  CHECK_MSG(!note.problem, note.text);
  EVENTUALLY(phone.inbox->texts() == std::vector<std::string>{"从电脑来"});
  CHECK_EQ(phone.inbox->all().at(0).title, "AI 生成 · 一篇笔记");
  EVENTUALLY(Has(computer.Items(AccountTab::kDevices), "“口袋里的手机”已收到"));
  CHECK_MSG(!Has(computer.Items(AccountTab::kDevices), "从电脑来"), "the list says when and to whom, not what");

  phone.link().Send("从手机来\n第二行", phone.link().State().Recipients().at(0).id);
  EVENTUALLY(computer.Mail().size() == 1);
  const auto mail = computer.Mail().at(0);
  CHECK_EQ(mail.at("body").get<std::string>(), "从手机来\n第二行");
  CHECK_EQ(mail.at("title").get<std::string>(), "从手机来");
  CHECK_EQ(mail.at("source_name").get<std::string>(), "口袋里的手机");
  CHECK_EQ(wb::RecordDevice(mail.at("source")), to.id);
  CHECK(mail.at("unread").get<bool>() && mail.at("review") == "pending");
  CHECK(computer.inbox->TakeArrival() == std::optional<std::string>("口袋里的手机"));
  CHECK(!computer.inbox->TakeArrival());
  // It waits there. Neither the Buffer nor any other program has seen it.
  const auto buffer = computer.runtime->Snapshot();
  CHECK(!buffer.value("visible", true) && buffer.value("source", "").empty());
  CHECK_MSG(wb::OfferPhones(computer.service->DeviceState(), to.id).phones.empty(), "not back to where it came from");
}

TEST(devices, AClickThatCameTwiceSendsOnce) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.SignIn();
  PhoneProgram phone(devices);
  Pair(computer, phone);
  const auto to = PhoneOf(computer);
  const auto first = Send(computer, "你好", to);
  CHECK(first && !Send(computer, "你好", to));
  CHECK_MSG(Send(computer, "再见", to), "another text goes at once");
  EVENTUALLY(phone.inbox->texts().size() == 2);
  Sleep(1.1);
  CHECK_MSG(Send(computer, "再见", to), "and the same one a while later");
  EVENTUALLY(phone.inbox->texts().size() == 3);
  const auto nothing = computer.Told(Send(computer, "", to));
  CHECK(nothing.problem && nothing.text == words::Sending(DeviceSendError::Kind::Empty, true));
}

TEST(devices, ADeviceThatIsAwayGetsItLater) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.SignIn();
  PhoneProgram phone(devices);
  Pair(computer, phone);
  const auto to = PhoneOf(computer);
  phone.service.reset();
  auto note = computer.Told(Send(computer, "它不在的时候", to));
  CHECK_MSG(!note.problem, note.text);
  EVENTUALLY(Has(computer.Items(AccountTab::kDevices), "已发出，等待“口袋里的手机”接收"));
  phone.Open();
  phone.service->Start();
  EVENTUALLY(phone.inbox->texts() == std::vector<std::string>{"它不在的时候"});

  // This computer is off, and then starts again without a page being opened.
  computer.service.reset();
  phone.link().Send("电脑关着", phone.link().State().Recipients().at(0).id);
  computer.Open();
  computer.service->Resume();
  EVENTUALLY(computer.Mail().size() == 1);
}

TEST(devices, ATextDeliveredTwiceIsThereOnce) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.SignIn();
  PhoneProgram phone(devices);
  Pair(computer, phone);
  computer.way->loses_word = true;
  phone.link().Send("只要一次", phone.link().State().Recipients().at(0).id);
  EVENTUALLY(computer.Mail().size() == 1 && computer.way->lost > 0);
  // The service still has it, and hands it over once more to the program that starts again.
  computer.Open();
  computer.way->loses_word = false;
  computer.service->Resume();
  phone.link().Send("后来的", phone.link().State().Recipients().at(0).id);
  EVENTUALLY(computer.Mail().size() == 2);
  CHECK(computer.Mail().at(0).at("body") != computer.Mail().at(1).at("body"));
}

TEST(devices, ARemovedDeviceGetsNothingMore) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.SignIn();
  PhoneProgram phone(devices), other(devices, "另一部手机");
  Pair(computer, phone);
  Pair(computer, other);
  const auto to = PhoneOf(computer);
  CHECK_EQ(wb::OfferPhones(computer.service->DeviceState()).phones.size(), std::size_t{2});
  CHECK(wb::OfferPhones(computer.service->DeviceState()).help == L"发送到手机");
  // It is removed while a text is on its way to it.
  phone.inbox->Hold();
  const auto id = Send(computer, "第一段", to);
  EVENTUALLY(phone.inbox->held() == 1);
  computer.Settled();
  REQUIRE(computer.service->RemoveDevice(*DeviceId::FromText(to.id)));
  phone.inbox->Release();
  (void)computer.Told(id);
  computer.Settled();
  EVENTUALLY(wb::OfferPhones(computer.service->DeviceState()).phones.size() == 1);
  Sleep(1.1);
  const auto note = computer.Told(Send(computer, "第二段", to));
  CHECK(note.problem && note.text == words::Sending(DeviceSendError::Kind::NotPaired, true));
  // The other one goes on, and the removed one is heard no more.
  CHECK(!computer.Told(Send(computer, "给另一部", PhoneOf(computer, "另一部手机"))).problem);
  EVENTUALLY(other.inbox->texts() == std::vector<std::string>{"给另一部"});
  try {
    if (const auto left = phone.link().State().Recipients(); !left.empty()) phone.link().Send("还在吗", left.at(0).id);
  } catch (const DeviceSendError&) {}
  Sleep(0.4);
  CHECK(computer.Mail().empty());
}

TEST(device_inbox, TheSameTextIsKeptOnce) {
  const TemporaryFolder folder;
  wb::DeviceInbox inbox(folder / "Library");
  store::Store library(folder / "Library");
  CHECK(inbox.Receive(Text("m1", "你好")) == DeviceInboxAnswer::Accepted);
  CHECK_MSG(inbox.Receive(Text("m1", "你好")) == DeviceInboxAnswer::Accepted, "it is there already");
  CHECK_EQ(library.List(store::Module::Inbox).size(), std::size_t{1});
  // Also after the program has started again.
  CHECK(wb::DeviceInbox(folder / "Library").Receive(Text("m1", "你好")) == DeviceInboxAnswer::Accepted);
  CHECK_EQ(library.List(store::Module::Inbox).size(), std::size_t{1});
  CHECK(inbox.Receive(Text("m2", "你好")) == DeviceInboxAnswer::Accepted);
  CHECK_MSG(library.List(store::Module::Inbox).size() == 2, "sent twice is two texts");
}

TEST(device_inbox, ATextWaitsUntilItCanBeKept) {
  const TemporaryFolder folder;
  auto now = std::chrono::steady_clock::now();
  wb::DeviceInbox inbox(folder / "Library", [&] { return now; });
  store::Store library(folder / "Library");
  CHECK(!inbox.HasRoomAgain());
  library.Enable(store::Module::Inbox, false);
  CHECK(inbox.Receive(Text("m1", "你好")) == DeviceInboxAnswer::Later);
  CHECK(!inbox.HasRoomAgain() && !inbox.TakeArrival());
  library.Enable(store::Module::Inbox, true);
  CHECK_MSG(!inbox.HasRoomAgain(), "it is asked all the time and looks only now and then");
  now += std::chrono::seconds(11);
  CHECK(inbox.HasRoomAgain() && !inbox.HasRoomAgain());
  CHECK(inbox.Receive(Text("m1", "你好")) == DeviceInboxAnswer::Accepted);
  CHECK_MSG(inbox.Receive(Text("m2", std::string(256 * 1024 + 1, 'x'))) == DeviceInboxAnswer::TooLarge, "no record holds that");
  // Nothing can be written: a folder stands where the record belongs.
  const auto blocked = folder / "Library" / "records";
  std::filesystem::rename(blocked, folder / "Library" / "kept");
  { std::ofstream(blocked) << "x"; }
  CHECK(inbox.Receive(Text("m3", "你好")) == DeviceInboxAnswer::Later);
  std::filesystem::remove(blocked);
  std::filesystem::rename(folder / "Library" / "kept", blocked);
  CHECK_MSG(!inbox.HasRoomAgain(), "not at once again");
  now += std::chrono::seconds(61);
  CHECK(inbox.HasRoomAgain());
  CHECK(inbox.Receive(Text("m3", "你好")) == DeviceInboxAnswer::Accepted);
}

TEST(device_inbox, ATextWithoutATitleTakesItsFirstLine) {
  const TemporaryFolder folder;
  wb::DeviceInbox inbox(folder / "Library");
  store::Store library(folder / "Library");
  const auto title = [&](const std::string& id, const std::string& text, const std::string& given = {}) {
    CHECK(inbox.Receive(Text(id, text, given)) == DeviceInboxAnswer::Accepted);
    return library.Get(wb::DeviceInbox::RecordId(id)).at("title").get<std::string>();
  };
  CHECK_EQ(title("1", "\n\n  第一行\r\n第二行"), "第一行");
  CHECK_EQ(title("2", "正文", "题目"), "题目");
  CHECK_EQ(title("3", " \n "), "收到的文字");
  std::string many, first;
  for (int i = 0; i < 60; ++i) { many += "字"; if (i < 44) first += "字"; }
  CHECK_EQ(title("4", many), first);
}

TEST(synced_values, HaveTheNamesAllDevicesUse) {
  wb::Settings settings;
  auto values = wb::SyncedValues(settings);
  CHECK_EQ(values.size(), names::Names().size());
  for (const auto& name : names::Names()) CHECK_MSG(values.contains(name), name);
  CHECK(values.at(names::kTranslationLanguages) == names::Languages("zh-Hans", "en"));
  CHECK(values.at(names::kSpeakTranslation) == SettingValue::Flag(false));
  CHECK(values.at(names::Habit("wubi86", "full_shape")).is_standard());
  for (const auto& [name, value] : names::WithoutDefaults(values)) CHECK_MSG(value.is_standard(), "whoever never chose anything has nothing to say: " + name);

  // Every value that may arrive comes out as it went in, and the settings stay valid.
  for (const auto& known : wb::kTranslationLanguages) {
    const std::string id = known.id, code = id == "zh" ? "zh-Hans" : id == "zh-hant" ? "zh-Hant" : id;
    if (code == "en") continue;
    for (const auto& pair : {names::Languages(code, "en"), names::Languages("en", code)}) {
      wb::AdoptSynced({{names::kTranslationLanguages, pair}}, &settings);
      CHECK_MSG(wb::SyncedValues(settings).at(names::kTranslationLanguages) == pair, code);
      CHECK_MSG(wb::ValidSettings(settings), code);
    }
    CHECK_MSG(settings.target_language == known.name, "the menus know it by this name");
  }
  // A phone sends whatever its system offers. Nothing of that may be changed for all devices here.
  for (const auto& pair : {names::Languages("zh-Hans", "zh-Hant"), names::Languages("th", "zh-Hans"), names::Languages("en", "sr-Latn"),
                           names::Languages("zh-Hans", "en-GB"), names::Languages("pt-PT", "fr-CA"), names::Languages("zh-Hant-HK", "es-419"),
                           names::Languages("en", "en-GB"), names::Languages("fil", "zh")}) {
    wb::AdoptSynced({{names::kTranslationLanguages, pair}}, &settings);
    const auto back = wb::SyncedValues(settings);
    CHECK_MSG(back.contains(names::kTranslationLanguages) && back.at(names::kTranslationLanguages) == pair, pair.text());
    CHECK_MSG(wb::ValidSettings(settings), pair.text());
  }
  CHECK_EQ(wb::TranslationLanguageID("zh-Hant-HK"), "zh-hant");
  // Until the user chooses another one.
  wb::AdoptSynced({{names::kTranslationLanguages, names::Languages("zh-Hans", "en-GB")}}, &settings);
  settings.source_language = "Japanese";
  CHECK(wb::SyncedValues(settings).at(names::kTranslationLanguages) == names::Languages("ja", "en-GB"));
  settings.target_language = "Chinese";
  CHECK(wb::SyncedValues(settings).at(names::kTranslationLanguages) == names::Languages("ja", "zh-Hans"));
  for (const auto& [a, b] : {std::pair{"English", "en"}, std::pair{"Chinese", "zh-CN"}, std::pair{"en-GB", "en-GB"}}) {
    settings.source_language = a; settings.target_language = b;
    CHECK_MSG(!wb::ValidSettings(settings), std::string(a) + " and " + b + " are one language");
  }
  settings.source_language = "Chinese";
  // A language somebody typed in for an AI means nothing elsewhere: it stays here.
  settings.target_language = "粤语";
  CHECK(!wb::SyncedValues(settings).contains(names::kTranslationLanguages));
  settings.target_language = "Klingon";
  CHECK(!wb::SyncedValues(settings).contains(names::kTranslationLanguages));

  const auto habit = names::Habit("lingxi_wubi", "ascii_punct");
  settings.input_options["somebody.else:lingxi_wubi"] = {{"ascii_punct", false}};
  wb::AdoptSynced({{habit, SettingValue::Flag(true)}}, &settings);
  CHECK(settings.input_options.at("builtin:lingxi_wubi").at("ascii_punct") == true);
  CHECK(wb::SyncedValues(settings).at(habit) == SettingValue::Flag(true));
  wb::AdoptSynced({{habit, SettingValue::Standard()}}, &settings);
  CHECK(wb::SyncedValues(settings).at(habit).is_standard());
  CHECK_MSG(settings.input_options.at("somebody.else:lingxi_wubi").at("ascii_punct") == false, "another package's scheme is not touched");
}

TEST(synced_values, ArriveOnlyWhileNothingIsBeingWritten) {
  Computer computer(std::make_shared<ContractSite>());
  auto& runtime = *computer.runtime;
  wb::SyncedSettings hurried(runtime, std::chrono::milliseconds(120));
  CHECK(!hurried.Changed());
  auto config = runtime.Configuration();
  config.translation_provider = "ai";
  std::string error;
  REQUIRE(runtime.Configure(config, L"", false, &error));
  runtime.ServiceAiOffered("https://svc.test/api/ai/v1");
  runtime.Bind(0);
  runtime.Paste("你好。");
  computer.writes = true;
  runtime.Generate(true);
  REQUIRE(runtime.Snapshot().value("busy", false));
  const SettingValues wanted{{names::kSpeakTranslation, SettingValue::Flag(true)}};
  bool refused = false;
  const auto before = hurried.Values();
  try { hurried.Apply(wanted); } catch (const std::exception&) { refused = true; }
  CHECK_MSG(refused && !runtime.Configuration().translation_speech, "the answer is not thrown away for it");
  // ServiceCore puts back what was there. That needs nobody's permission, and is not what is waited for.
  hurried.Apply(before);
  CHECK(!hurried.Changed());
  computer.writes = false;
  EVENTUALLY(!runtime.Snapshot().value("busy", true));
  CHECK(runtime.Snapshot().value("result", "").starts_with("Hello."));
  CHECK_MSG(hurried.Changed() && !hurried.Changed(), "now they can be taken over, and that is said once");
  hurried.Apply(wanted);
  CHECK(runtime.Configuration().translation_speech);
  CHECK_MSG(!hurried.Changed(), "what has arrived is no news for the others");
  runtime.SetTranslationSpeech(false);
  CHECK(hurried.Changed() && !hurried.Changed());
  // Nobody waits for it when the program ends.
  wb::SyncedSettings patient(runtime);
  patient.Stop();
  CHECK(Took([&] { try { patient.Apply(wanted); } catch (const std::exception&) {} }) < 1);
}

TEST(synced_values, NeverReplaceWhatTheUserHasChosenMeanwhile) {
  Computer computer(std::make_shared<ContractSite>());
  auto& runtime = *computer.runtime;
  wb::SyncedSettings settings(runtime, std::chrono::milliseconds(120));
  const auto languages = [&] { return wb::SyncedValues(computer.Stored()).at(names::kTranslationLanguages); };
  const SettingValues arriving{{names::kTranslationLanguages, names::Languages("ja", "zh-Hans")}, {names::kSpeakTranslation, SettingValue::Flag(true)}};
  const auto choose = [&](const char* language) {
    CHECK(runtime.ChangeSettings([&](wb::Settings& s) { s.target_language = language; }) == wb::Runtime::SettingsChange::kDone);
  };
  const auto before = settings.Values();
  choose("French");
  settings.Apply(arriving);
  CHECK(languages() == names::Languages("zh-Hans", "fr"));
  CHECK_MSG(runtime.Configuration().translation_speech, "the others are taken over");
  CHECK_MSG(settings.Changed() && !settings.Changed(), "what the user chose goes out");
  settings.Apply(before);
  CHECK_MSG(languages() == names::Languages("zh-Hans", "fr"), "nor does the way back replace it");
  // Asked again, sync knows about it, and what it has made of that counts.
  settings.Values();
  settings.Apply(arriving);
  CHECK(languages() == names::Languages("ja", "zh-Hans") && !settings.Changed());
}

TEST(settings_sync, SettingsChangedOnBothSidesMeet) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.SignIn();
  PhoneProgram phone(devices);
  Pair(computer, phone);
  const auto habit = names::Habit("wubi86", "rimes_wubi_manual_commit");
  const auto value = [&](const std::string& name) { return wb::SyncedValues(computer.Stored()).at(name); };
  const auto fresh = [](Computer& c) { return c.service->DeviceState().sync.kind == Sync::UpToDate; };
  phone.link().SetSync(true);
  EVENTUALLY(phone.link().State().sync.kind == Sync::UpToDate);
  REQUIRE(computer.service->SetSync(true));
  computer.Settled();
  EVENTUALLY(fresh(computer));
  auto items = computer.Items(AccountTab::kSync);
  CheckWords(items);
  CHECK(Find(items, "在我的设备之间同步设置")->on == true);
  CHECK(Find(items, "在我的设备之间同步设置")->text.starts_with(words::Sync(computer.service->DeviceState().sync, false, true) + " · "));

  // One setting here, another there.
  CHECK(computer.runtime->ChangeSettings([&](wb::Settings& s) { s.input_options["builtin:wubi86"]["rimes_wubi_manual_commit"] = true; }) == wb::Runtime::SettingsChange::kDone);
  CHECK(computer.settings->Changed());
  computer.service->SettingsChanged();
  phone.settings->Set(names::kTranslationLanguages, names::Languages("ja", "zh-Hans"));
  phone.link().SettingsChanged();
  EVENTUALLY(value(names::kTranslationLanguages) == names::Languages("ja", "zh-Hans"));
  EVENTUALLY((*phone.settings)[habit] == SettingValue::Flag(true));
  CHECK_EQ(computer.Stored().source_language, "Japanese");
  CHECK(value(habit) == SettingValue::Flag(true));

  // The same one on both: they end up with one of the two, and with the same.
  phone.settings->Set(habit, SettingValue::Flag(false));
  computer.runtime->SetTranslationSpeech(true);
  phone.settings->Set(names::kSpeakTranslation, SettingValue::Flag(false));
  CHECK(computer.settings->Changed());
  computer.service->SettingsChanged();
  phone.link().SettingsChanged();
  EVENTUALLY(value(habit) == SettingValue::Flag(false));
  EVENTUALLY((*phone.settings)[names::kSpeakTranslation] == value(names::kSpeakTranslation));
  for (const auto& problem : devices->problems()) CHECK_EQ(problem, "");

  REQUIRE(computer.service->ClearSync());
  computer.Settled();
  const auto outcomes = computer.service->TakeOutcomes();
  REQUIRE(outcomes.size() == 1);
  CHECK(outcomes.at(0).action == AccountAction::kClearSync && outcomes.at(0).done);
  CHECK(Find(computer.Items(AccountTab::kSync), "在我的设备之间同步设置")->on == false);
}

TEST(devices, NobodyWaitsForThem) {
  const auto devices = std::make_shared<ContractSite>();
  Computer computer(devices);
  computer.SignIn();
  PhoneProgram phone(devices);
  Pair(computer, phone);
  const auto to = PhoneOf(computer);
  phone.inbox->Hold();
  CHECK(Took([&] {
    for (int i = 0; i < 100; ++i) {
      Send(computer, "第 " + std::to_string(i) + " 段", to);
      computer.service->DeviceState();
      computer.service->TakeSendNotes();
      computer.service->SettingsChanged();
      computer.inbox->TakeArrival();
      computer.inbox->HasRoomAgain();
      computer.settings->Changed();
    }
    computer.service->ShowDevices();
    computer.service->ShowCode();
    computer.service->Rename("新的名称");
    computer.service->HideDevices();
    computer.service->Refresh();
    computer.service->InboxHasRoom();
  }) < 2);
  CHECK_MSG(Took([&] { computer.service->Close(); }) < 10, "closing gives up what is under way");
  CHECK(!Send(computer, "太晚了", to) && !computer.service->ShowCode());
  phone.inbox->Release();
}

namespace {
wb::AccountView View() {
  wb::AccountView view;
  view.state.loaded = true;
  view.state.phase = Phase::SignedIn;
  auto& state = view.devices;
  state.is_loaded = state.is_signed_in = state.can_send = state.can_sync = true;
  state.name = "书房的电脑";
  for (const auto* name : {"口袋里的手机", "旧手机"})
    state.devices.push_back({DeviceIdentity::Create().id(), name, Platform::Ios, LinkedDevice::Status::Paired});
  return view;
}
struct Shown {
  explicit Shown(wb::AccountView first, AccountTab start, unsigned dpi = 96) : view(std::move(first)), tab(start), dpi(dpi) {
    parent = CreateWindowExW(0, L"STATIC", L"", WS_OVERLAPPEDWINDOW, 0, 0, 900, 700, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    ShowWindow(parent, SW_SHOWNOACTIVATE);
    wb::AccountPageActions actions;
    actions.view = [this] { return view; };
    const auto says = [this](const char* what) { return [this, what] { done.push_back(what); }; };
    actions.shown = says("shown"); actions.devices_shown = says("devices shown"); actions.devices_hidden = says("devices hidden");
    actions.show_code = says("code"); actions.close_pairing = says("close"); actions.allow_pairing = says("allow"); actions.decline_pairing = says("decline");
    actions.reset_sync = says("reset"); actions.clear_sync = says("clear");
    actions.rename = [this](std::string name) { done.push_back("rename " + name); };
    actions.remove_device = [this](DeviceId id) { done.push_back("remove " + id.text()); };
    actions.set_sync = [this](bool on) { done.push_back(on ? "sync" : "do not sync"); };
    actions.outcomes = [this] { return std::exchange(outcomes, {}); };
    actions.locked = [this] { return locked; };
    actions.ask = [this](HWND, const std::string& title, const std::string& text) { done.push_back("ask " + title + " " + text); return agrees; };
    actions.tell = [this](HWND, const std::string& title, const std::string& text) { done.push_back("tell " + title + " " + text); };
    page = std::make_unique<wb::AccountPage>(parent, std::move(actions));
    Go(start);
  }
  ~Shown() { page.reset(); DestroyWindow(parent); }
  void Go(AccountTab to) { tab = to; page->Layout(true, static_cast<int>(to), {0, 0, 650, 900}, dpi, rimes::windows::ui::DefaultThemeId()); }
  HWND Named(const std::wstring& name) const {
    for (HWND child = GetWindow(page->window(), GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
      wchar_t text[256]{}; GetWindowTextW(child, text, 256);
      if (text == name && (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)) return child;
    }
    return nullptr;
  }
  bool Offers(const std::wstring& name) const { const auto button = Named(name); return button && IsWindowEnabled(button); }
  void Press(const std::wstring& name) {
    const auto button = Named(name);
    REQUIRE(button);
    SendMessageW(page->window(), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(button), BN_CLICKED), reinterpret_cast<LPARAM>(button));
  }
  std::string Last() const { return done.empty() ? "" : done.back(); }

  HWND parent = nullptr;
  wb::AccountView view;
  AccountTab tab;
  unsigned dpi;
  std::vector<wb::AccountOutcome> outcomes;
  bool agrees = false, locked = false;
  std::vector<std::string> done;
  std::unique_ptr<wb::AccountPage> page;
};
}  // namespace

TEST(devices_page, EveryDeviceHasItsOwnButton) {
  Shown shown(View(), AccountTab::kDevices);
  CHECK_EQ(shown.Last(), "devices shown");
  const auto second = shown.view.devices.devices.at(1);
  shown.Press(L"移除… 旧手机");
  CHECK_EQ(shown.Last(), "ask 移除“旧手机”？ " + words::Removal("旧手机", true));
  shown.agrees = true;
  shown.Press(L"移除… 旧手机");
  CHECK_EQ(shown.Last(), "remove " + second.id.text());
  shown.view.devices.devices.erase(shown.view.devices.devices.begin());
  shown.page->Refresh();
  CHECK(!shown.Named(L"移除… 口袋里的手机"));
  shown.Press(L"移除… 旧手机");
  CHECK_MSG(shown.Last() == "remove " + second.id.text(), "also after the list has changed");
  shown.Press(L"查看说明…");
  CHECK_EQ(shown.Last(), "tell 文字怎样保护 " + words::Protection(true));
  shown.Go(AccountTab::kSync);
  CHECK_EQ(shown.done.at(shown.done.size() - 2), "devices hidden");
  shown.Go(AccountTab::kDevices);
  shown.page.reset();
  CHECK_EQ(shown.Last(), "devices hidden");
}

TEST(devices_page, APhoneIsLetInOnlyOnPurpose) {
  Shown shown(View(), AccountTab::kDevices);
  shown.Press(L"显示二维码…");
  CHECK_EQ(shown.Last(), "code");
  shown.view.devices.pairing = DevicePairingState::Showing(std::string(79, 'a'), Now() + 120);
  shown.page->Refresh();
  CHECK(shown.Offers(L"取消") && !shown.Named(L"显示二维码…"));
  shown.view.devices.pairing = DevicePairingState::Asking("口袋里的手机", Platform::Ios);
  shown.page->Refresh();
  CHECK(shown.Offers(L"不允许") && !shown.Offers(L"允许"));
  shown.Press(L"允许");
  CHECK_EQ(shown.Last(), "code");
  ::Sleep(1050);
  SendMessageW(shown.page->window(), WM_TIMER, 1, 0);
  CHECK(shown.Offers(L"允许"));
  // Another one asks before the answer: it begins anew.
  shown.view.devices.pairing = DevicePairingState::Asking("别人的手机", Platform::Ios);
  shown.Press(L"允许");
  CHECK_EQ(shown.Last(), "code");
  shown.page->Refresh();
  CHECK(!shown.Offers(L"允许"));
  ::Sleep(1050);
  shown.page->Refresh();
  shown.Press(L"允许");
  CHECK_EQ(shown.Last(), "allow");
  shown.Press(L"不允许");
  CHECK_EQ(shown.Last(), "decline");
}

TEST(devices_page, WhatNobodyCanSeeIsNeitherShownNorAnswered) {
  Shown shown(View(), AccountTab::kDevices);
  const auto tick = [&] { SendMessageW(shown.page->window(), WM_TIMER, 1, 0); };
  const auto away = [&](bool gone, bool lock) {
    if (lock) shown.locked = gone;
    else ShowWindow(shown.parent, gone ? SW_SHOWMINNOACTIVE : SW_SHOWNOACTIVATE);
  };
  for (const bool lock : {false, true}) {
    shown.view.devices.pairing = DevicePairingState::Showing(std::string(79, 'a'), Now() + 120);
    shown.page->Refresh();
    away(true, lock);
    tick();
    CHECK_MSG(shown.Last() == "devices hidden", lock ? "locked" : "minimised");
    away(false, lock);
    tick();
    CHECK_EQ(shown.Last(), "devices shown");
    // The time in which nobody could read the question does not count.
    shown.view.devices.pairing = DevicePairingState::Asking("口袋里的手机", Platform::Ios);
    shown.page->Refresh();
    away(true, lock);
    tick();
    ::Sleep(1050);
    tick();
    away(false, lock);
    tick();
    CHECK_MSG(shown.Named(L"允许") && !shown.Offers(L"允许"), lock ? "locked" : "minimised");
    ::Sleep(1050);
    tick();
    CHECK(shown.Offers(L"允许"));
    shown.view.devices.pairing = {};
    shown.page->Refresh();
  }
  // Below the end of a small window.
  shown.view.devices.pairing = DevicePairingState::Asking("口袋里的手机", Platform::Ios);
  shown.page->Layout(true, 1, {0, 0, 650, 150}, 96, rimes::windows::ui::DefaultThemeId());
  ::Sleep(1050);
  tick();
  CHECK(!shown.Offers(L"允许"));
  SendMessageW(shown.page->window(), WM_VSCROLL, SB_BOTTOM, 0);
  for (int up = 0; up < 40 && !shown.Offers(L"允许"); ++up) {
    tick();
    ::Sleep(1050);
    tick();
    if (!shown.Offers(L"允许")) SendMessageW(shown.page->window(), WM_VSCROLL, SB_LINEUP, 0);
  }
  CHECK(shown.Offers(L"允许"));
}

TEST(devices_page, ThisComputerCanBeRenamed) {
  Shown shown(View(), AccountTab::kDevices);
  shown.Press(L"改名…");
  const auto window = [] { const auto found = wb::ToolWindow::Find(L"Rimes.DeviceName"); return found ? found->window() : nullptr; };
  REQUIRE(window());
  wchar_t name[128]{}; GetWindowTextW(GetDlgItem(window(), 2), name, 128);
  CHECK(std::wstring(name) == L"书房的电脑");
  SetWindowTextW(GetDlgItem(window(), 2), L"客厅的电脑");
  SendMessageW(window(), WM_COMMAND, MAKEWPARAM(4, BN_CLICKED), reinterpret_cast<LPARAM>(GetDlgItem(window(), 4)));
  CHECK_EQ(shown.Last(), "rename 客厅的电脑");
  shown.page.reset();
  CHECK(!window());
}

TEST(sync_page, TellsWhatSyncsAndAsksBeforeItIsThrownAway) {
  Shown shown(View(), AccountTab::kSync);
  const std::wstring name = L"在我的设备之间同步设置";
  shown.Press(name + L"，已关闭");
  CHECK_EQ(shown.Last(), "sync");
  shown.view.action = AccountAction::kSetSync; shown.view.wanted = true;
  shown.page->Refresh();
  CHECK_MSG(shown.Named(name + L"，已打开") && !shown.Offers(name + L"，已打开"), "it stays where it was put");
  shown.view.action = AccountAction::kNone;
  shown.view.devices.sync.kind = Sync::WaitingForKey;
  shown.page->Refresh();
  CHECK(shown.Offers(name + L"，已打开"));
  shown.Press(L"重置同步…");
  CHECK_EQ(shown.Last(), "ask 重置同步？ " + words::ResetConsequences(true));
  shown.agrees = true;
  shown.Press(L"重置同步…");
  CHECK_EQ(shown.Last(), "reset");
  shown.Press(L"清空…");
  CHECK_EQ(shown.Last(), "clear");
  shown.outcomes = {{AccountAction::kClearSync, true, false, "连不上"}};
  shown.page->Refresh();
  CHECK_EQ(shown.Last(), "tell 没有清空 连不上");
  for (const auto& group : names::Groups()) CHECK(Has(wb::AccountItems(shown.view, Now(), AccountTab::kSync), group.Detail(true)));

  // While the clock is wrong no key can come, and a reset would only throw away what others have.
  shown.view.devices.problem = DeviceLinkProblem{DeviceLinkProblem::Kind::Clock};
  const auto items = wb::AccountItems(shown.view, Now(), AccountTab::kSync);
  CHECK(Has(items, words::Problem(*shown.view.devices.problem, true)) && !Has(items, "重置同步…"));
}

TEST(sync_page, ResetIsOfferedOnlyWhereItHelps) {
  using Trouble = SettingsSyncProblem::Kind;
  auto view = View();
  auto& sync = view.devices.sync;
  const auto items = [&] { return wb::AccountItems(view, Now(), AccountTab::kSync); };
  for (const auto kind : {Trouble::RolledBack, Trouble::Unreadable, Trouble::NeedsUpdate, Trouble::CouldNotApply, Trouble::Membership, Trouble::Storage}) {
    sync = SettingsSyncState::Failed(kind);
    CHECK(Has(items(), words::Sync(sync, true, true)));
    CHECK_EQ(Has(items(), "重置同步…"), kind == Trouble::RolledBack || kind == Trouble::Unreadable);
  }
  sync = {}; sync.kind = Sync::WaitingForKey;
  CHECK(Has(items(), words::Sync(sync, true, true)) && Has(items(), "重置同步…"));
  // A device whose pairing was never finished cannot send the key.
  for (auto& device : view.devices.devices) device.status = LinkedDevice::Status::Waiting;
  CHECK(Has(items(), words::Sync(sync, false, true)) && !Has(items(), words::Sync(sync, true, true)) && Has(items(), "重置同步…"));
  // With a wrong clock neither the state nor the way out is shown.
  for (const auto kind : {DeviceLinkProblem::Kind::Clock, DeviceLinkProblem::Kind::ClockBehind}) {
    view.devices.problem = DeviceLinkProblem{kind};
    CHECK(Has(items(), words::Problem(*view.devices.problem, true)));
    CHECK(!Has(items(), words::Sync(sync, false, true)) && !Has(items(), "重置同步…"));
  }
}

TEST(devices_page, EverythingCanBeReachedAtEveryScale) {
  for (const unsigned dpi : {96U, 144U, 192U}) {
    Shown shown(View(), AccountTab::kDevices, dpi);
    shown.view.devices.pairing = DevicePairingState::Showing(std::string(79, 'a'), Now() + 120);
    shown.page->Layout(true, 1, {0, 0, 560, 320}, dpi, rimes::windows::ui::DefaultThemeId());
    RECT page{}; GetClientRect(shown.page->window(), &page);
    const auto inside = [&](const std::wstring& name) {
      const auto button = shown.Named(name);
      if (!button) return false;
      RECT box{}; GetWindowRect(button, &box);
      MapWindowPoints(nullptr, shown.page->window(), reinterpret_cast<POINT*>(&box), 2);
      return box.left >= 0 && box.right <= page.right && box.top >= 0 && box.bottom <= page.bottom;
    };
    CHECK(inside(L"改名…"));
    SendMessageW(shown.page->window(), WM_VSCROLL, SB_BOTTOM, 0);
    CHECK(inside(L"查看说明…"));
  }
}
}  // namespace xsime::service::testing
