// The one call that takes and gives JSON.
#include "../device_link_text.hpp"
#include "../service_bridge.hpp"
#include "../service_text.hpp"
#include "whole_site.hpp"

namespace xsime::service::testing {
namespace {

/// A page in another language, on one device.
struct Page {
    Page(const std::shared_ptr<ContractSite>& devices, Platform platform, const std::string& name) : site(std::make_shared<WholeSite>(devices)) {
        UserServiceParts parts;
        parts.transport = site;
        parts.secrets = secrets;
        parts.device_secrets = device_secrets;
        parts.folder = folder / "service";
        parts.platform = platform;
        parts.device_name = name;
        parts.inbox = inbox;
        parts.settings = std::make_shared<TestSettings>(SettingValues{});
        parts.address = "https://svc.test";
        parts.official = "https://svc.test"; // the stand-in plays the official service
        parts.pace = 0.03;
        bridge = std::make_unique<ServiceBridge>(
            std::move(parts),
            [this](const std::string& url) {
                const std::lock_guard<std::mutex> lock(mutex);
                page = url;
                return true;
            },
            [this] { ++changes; });
    }
    Json Ask(const std::string& name, const Json& arguments = Json::object()) const { return Json::parse(bridge->Call(name, arguments.dump())); }
    Json Get(const std::string& name, const Json& arguments = Json::object()) const {
        const Json answer = Ask(name, arguments);
        CHECK_MSG(answer.contains("result"), name + " " + answer.dump());
        return answer.value("result", Json());
    }
    Json State() const { return Get("state"); }
    std::string opened() const {
        const std::lock_guard<std::mutex> lock(mutex);
        return page;
    }
    /// The browser answers in its own time, from another thread.
    void SignIn() const {
        auto work = std::async(std::launch::async, [&] { return Get("signIn"); });
        EVENTUALLY(!opened().empty());
        CHECK(State()["account"]["phase"] == "signingIn");
        CHECK(Get("answer", {{"address", site->account.Agree(opened())}}) == true);
        CHECK(work.get() == true);
    }

    const std::shared_ptr<WholeSite> site;
    const TemporaryFolder folder;
    const std::shared_ptr<MemoryStore> secrets = std::make_shared<MemoryStore>();
    const std::shared_ptr<MemoryDeviceSecretStore> device_secrets = std::make_shared<MemoryDeviceSecretStore>();
    const std::shared_ptr<TestInbox> inbox = std::make_shared<TestInbox>();
    std::atomic<int> changes{0};
    mutable std::mutex mutex;
    std::string page;
    std::unique_ptr<ServiceBridge> bridge;
};
} // namespace

TEST(bridge, AccountAndAi) {
    const Page page(std::make_shared<ContractSite>(), Platform::Android, "口袋里的手机");
    CHECK(page.Get("wasUsed") == false);
    page.Get("showAccount");
    auto account = page.State()["account"];
    CHECK(account["phase"] == "signedOut" && account["loaded"] == true && account["error"].is_null() && account["name"].is_null());
    page.site->account.Set([](auto& s) { s.improve = true; });
    page.SignIn();
    CHECK(page.changes > 0);
    account = page.State()["account"];
    CHECK_EQ(account["phase"], "signedIn");
    CHECK_EQ(account["name"], "reader@example.test");
    CHECK_EQ(account["accountPage"], "https://svc.test/account/");
    CHECK(account["membership"].is_string() && account["hasPassword"] == true && account["improvement"] == true);
    CHECK(account["ai"]["isOffered"] == true && account["ai"]["allowance"].size() == 1);
    CHECK_EQ(account["ai"]["allowance"][0]["title"], service_text::AllowanceTitle(ServiceAiPeriod::Day, true));
    CHECK(account["ai"]["model"].get<std::string>().find("ZheJiang-") != std::string::npos);
    CHECK(page.Get("state", {{"chinese", false}})["account"]["membership"] != account["membership"]);
    CHECK(page.Get("setImprovement", {{"on", false}}) == true && page.State()["account"]["improvement"] == false);

    page.site->account.PlanAi({{200, "event: message_start\ndata: {\"type\":\"message_start\"}\n\n"
                                     "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"你好\"}}\n\n"
                                     "event: message_delta\ndata: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"}}\n\n"
                                     "event: message_stop\ndata: {\"type\":\"message_stop\"}\n\n"},
                               {403, Json{{"error", {{"code", "ai_content_refused"}, {"message", "x"}}}}.dump()}});
    std::string shown;
    const auto answer = Json::parse(page.bridge->Call("ask", Json{{"instruction", "译"}, {"source", "hello"}}.dump(), [&](const std::string& text, const std::string&) { shown = text; }));
    CHECK_EQ(answer["result"], "你好");
    CHECK_EQ(shown, "你好");
    const auto refused = page.Ask("ask", {{"source", "x"}})["error"];
    CHECK(refused["kind"] == "service" && refused["code"] == "ai_content_refused");
    CHECK_EQ(refused["message"], built_in_ai::Message(ServiceError(403, "ai_content_refused"), std::nullopt, 0, true));
    CancelSource source;
    source.Cancel();
    CHECK_EQ(Json::parse(page.bridge->Call("ask", "{\"source\":\"x\"}", {}, source.token()))["error"]["kind"], "cancelled");
    page.site->account.Set([](auto& s) { s.offline = true; });
    CHECK_EQ(page.Ask("ask", {{"source", "x"}})["error"]["kind"], "network");
    page.Get("refreshAccount");
    page.site->account.Set([](auto& s) { s.offline = false; });
    // The store for the sign-in does not open now: a sentence, and not what the system calls it.
    page.secrets->is_closed = true;
    const auto locked = page.Ask("ask", {{"source", "x"}})["error"];
    CHECK(locked["kind"] == "system" && locked["code"] == "store_locked");
    CHECK_EQ(locked["message"], service_text::Message(ServiceError::StoreLocked(), true));
    page.secrets->is_closed = false;

    CHECK(page.Get("deleteAccount", {{"password", "wrong"}}) == false);
    CHECK_EQ(page.State()["account"]["error"]["message"], "密码不正确。");
    page.Get("clearError");
    CHECK(page.State()["account"]["error"].is_null());
    page.Get("signOut");
    CHECK_EQ(page.State()["account"]["phase"], "signedOut");
}

/// 服务器地址, for a page written in another language.
TEST(bridge, TheServerAddress) {
    const Page page(std::make_shared<ContractSite>(), Platform::Android, "口袋里的手机");
    page.Get("showAccount");
    const Json words = page.Get("words");
    for (const char* name : {"serverTitle", "serverNote", "serverPlaceholder", "serverChangeWarning", "serverSave", "serverReset", "ownServerPitch"})
        CHECK_MSG(words.value(name, "").size() > 3, name);
    auto account = page.State()["account"];
    CHECK(account["server"]["isOfficial"] == true && account["server"]["address"] == "https://svc.test");
    // The stand-in plays the official service: the page says of it what it says of that, in every text.
    CHECK_EQ(account["signedOutNote"], service_text::SignedOutNote(true));
    CHECK_EQ(account["server"]["value"], service_text::ServerValue(service_address::kOfficial, true));
    page.SignIn();
    CHECK(page.State()["account"]["membership"].is_string());
    page.Get("load");
    CHECK(page.State()["account"]["ai"].is_object());

    CHECK(page.Get("useServer", {{"address", "http://example.org"}}) == false);
    account = page.State()["account"];
    CHECK(account["error"]["code"] == "invalid_address" && account["phase"] == "signedIn");
    CHECK_EQ(account["error"]["message"], service_text::ServerInvalid(true));

    CHECK(page.Get("useServer", {{"address", "192.168.1.20:8443"}}) == true);
    account = page.State()["account"];
    CHECK(account["phase"] == "signedOut" && account["error"].is_null());
    CHECK(account["server"]["isOfficial"] == false && account["server"]["address"] == "https://192.168.1.20:8443" && account["server"]["value"] == "192.168.1.20:8443");
    CHECK(account["signedOutNote"].get<std::string>().find("192.168.1.20:8443") != std::string::npos);
    CHECK_EQ(account["accountPage"], "https://192.168.1.20:8443/account/");
    CHECK(page.State()["devices"]["signedIn"] == false);
    // Signed in there, the page is given no member and nothing of 犀术AI to draw.
    auto work = std::async(std::launch::async, [&] { return page.Get("signIn"); });
    EVENTUALLY(page.opened().rfind("https://192.168.1.20:8443/account/authorize/?", 0) == 0);
    CHECK(page.Get("answer", {{"address", page.site->account.Agree(page.opened())}}) == true);
    CHECK(work.get() == true);
    page.Get("load");
    account = page.State()["account"];
    CHECK(account["phase"] == "signedIn" && account["error"].is_null());
    CHECK(account["membership"].is_null() && account["ai"].is_null() && account["improvement"].is_null() && account["aiBenefit"].is_null());

    // Without an address it is the official service again.
    CHECK(page.Get("useServer") == true);
    CHECK(page.State()["account"]["server"]["isOfficial"] == true);
}

TEST(bridge, TwoDevices) {
    const auto devices = std::make_shared<ContractSite>();
    const Page computer(devices, Platform::Linux, "书房的电脑"), phone(devices, Platform::Android, "口袋里的手机");
    for (const auto* one : {&computer, &phone}) {
        one->SignIn();
        one->Get("showDevices");
    }
    computer.Get("showDevices");
    CHECK_EQ(computer.State()["devices"]["unpaired"][0]["name"], "口袋里的手机");
    computer.Get("showCode");
    const auto pairing = [](const Page& page) { return page.State()["devices"]["pairing"]; };
    REQUIRE(pairing(computer)["state"] == "showing");
    phone.Get("scan", {{"text", pairing(computer)["code"]}});
    EVENTUALLY(pairing(computer)["state"] == "asking");
    CHECK(pairing(computer)["question"].get<std::string>().find("口袋里的手机") != std::string::npos);
    computer.Get("allowPairing");
    EVENTUALLY(pairing(phone)["state"] == "paired" && phone.State()["devices"]["recipients"].size() == 1);
    phone.Get("closePairing");
    const auto to = phone.State()["devices"]["recipients"][0];
    const auto sent = phone.Get("send", {{"text", "从手机来 🙂"}, {"device", to}, {"title", "标题"}});
    CHECK(sent["device"] == to && sent["stateText"].is_string());
    EVENTUALLY(computer.inbox->texts() == std::vector<std::string>{"从手机来 🙂"});
    const auto received = Json::parse(ServiceBridge::TextJson(computer.inbox->all()[0]));
    CHECK(received["text"] == "从手机来 🙂" && received["title"] == "标题" && received["deviceName"] == "口袋里的手机" && received["platform"] == "android" && received["sentAt"].is_number());
    EVENTUALLY(phone.State()["devices"]["transfers"][0]["state"] == "delivered");
    phone.Get("setSync", {{"on", true}});
    EVENTUALLY(phone.State()["devices"]["sync"]["state"] == "upToDate");
    phone.Get("rename", {{"name", "新名字"}});
    CHECK_EQ(phone.State()["devices"]["name"], "新名字");

    CHECK_EQ(phone.Ask("send", {{"text", ""}, {"device", to}})["error"]["kind"], "send");
    computer.Get("remove", {{"device", computer.State()["devices"]["devices"][0]["id"]}});
    EVENTUALLY(phone.State()["account"]["phase"] == "signedOut" || !phone.State()["devices"]["signedIn"].get<bool>());
}

TEST(bridge, AProblemOfSyncSaysWhatItIs) {
    const auto devices = std::make_shared<ContractSite>();
    const Page page(devices, Platform::Android, "口袋里的手机");
    page.SignIn();
    page.Get("showDevices");
    const auto sync = [&] { return page.State()["devices"]["sync"]; };
    // The link syncs by itself as well, and a call that comes meanwhile does not wait for it.
    const auto is_fine = [&] { return sync()["state"] == "upToDate"; };

    // No reset helps who may not write.
    devices->cloud->SetMember(false);
    page.Get("setSync", {{"on", true}});
    EVENTUALLY(sync()["problemKind"] == "membership");
    CHECK(sync()["state"] == "failed" && sync()["needsReset"] == false);
    devices->cloud->SetMember(true);
    page.Get("syncNow");
    EVENTUALLY(is_fine());
    CHECK(sync()["problemKind"].is_null() && sync()["needsReset"] == false);

    // What the service holds cannot be read, and then is older than what was seen.
    const std::string name = "settings/shared";
    const auto good = devices->cloud->objects().at(name);
    devices->cloud->ReplaceObject(name, good.version, "no settings");
    page.Get("syncNow");
    EVENTUALLY(sync()["problemKind"] == "unreadable");
    CHECK(sync()["state"] == "failed" && sync()["needsReset"] == true);
    page.Get("resetSync");
    EVENTUALLY(is_fine());
    CHECK(sync()["problemKind"].is_null() && sync()["needsReset"] == false);
    devices->cloud->ReplaceObject(name, good.version, good.bytes);
    page.Get("syncNow");
    EVENTUALLY(sync()["problemKind"] == "rolledBack");
    CHECK(sync()["needsReset"] == true);
}

TEST(bridge, AProblemOfThisDeviceSaysWhatItIs) {
    const Page page(std::make_shared<ContractSite>(), Platform::Android, "口袋里的手机");
    page.SignIn();
    page.Get("showDevices");
    CHECK(page.State()["devices"]["problem"].is_null() && page.State()["devices"]["problemKind"].is_null());
    page.device_secrets->Write("{\"version\":99}");
    page.Get("showDevices");
    CHECK_EQ(page.State()["devices"]["problemKind"], "newerData");
    CHECK(page.State()["devices"]["problem"].is_string());
}

TEST(bridge, ADeviceThatNeverConfirmedCannotBringTheKey) {
    const auto devices = std::make_shared<ContractSite>();
    const Page first(devices, Platform::Android, "口袋里的手机"), second(devices, Platform::Linux, "书房的电脑");
    for (const auto* one : {&first, &second}) {
        one->SignIn();
        one->Get("showDevices");
        one->Get("setSync", {{"on", true}});
    }
    const auto text = [&] { return second.State()["devices"]["sync"]["text"]; };
    const auto waiting = SettingsSyncState{SettingsSyncState::Kind::WaitingForKey};
    EVENTUALLY(text() == device_link_text::Sync(waiting, false, true));
    second.Get("showCode");
    first.Get("scan", {{"text", second.State()["devices"]["pairing"]["code"]}});
    EVENTUALLY(second.State()["devices"]["pairing"]["state"] == "asking");
    first.bridge->Close();
    second.Get("allowPairing");
    REQUIRE(second.State()["devices"]["devices"].size() == 1);
    CHECK_EQ(second.State()["devices"]["devices"][0]["status"], "waiting");
    EVENTUALLY(second.State()["devices"]["sync"]["state"] == "waitingForKey");
    CHECK_EQ_MSG(text(), device_link_text::Sync(waiting, false, true), "it still has to be paired");
}

TEST(bridge, WhatMakesNoSenseIsRefused) {
    const Page page(std::make_shared<ContractSite>(), Platform::Android, "口袋里的手机");
    const auto kind = [&](const std::string& name, const std::string& arguments) { return Json::parse(page.bridge->Call(name, arguments))["error"]["kind"]; };
    CHECK_EQ(kind("no such call", "{}"), "argument");
    CHECK_EQ(kind("state", "[]"), "argument");
    CHECK_EQ(kind("state", "{"), "argument");
    CHECK_EQ(kind("send", "{}"), "argument");
    CHECK_EQ(kind("send", "{\"text\":\"x\",\"device\":\"y\"}"), "argument");
    CHECK_EQ(kind("setSync", "{\"on\":\"yes\"}"), "argument");
    CHECK_EQ(kind("ask", "{\"thinking\":\"a lot\"}"), "argument");
    CHECK(page.Get("answer", {{"address", "xsime://sign-in?code=x"}}) == false);
    for (const bool chinese : {true, false}) {
        const Json all = page.Get("words", {{"chinese", chinese}});
        CHECK_EQ(all.size(), 27u);
        for (const auto& [name, words] : all.items()) CHECK_MSG(words.is_string() ? !words.get<std::string>().empty() : !words.empty(), name);
    }

    const SettingValues values{{"translation/speak", SettingValue::Flag(true)}, {"translation/languages", SettingValue::Text("zh>en")}, {"habit/wubi86/full_shape", SettingValue()}};
    CHECK(ServiceBridge::SettingsFromJson(ServiceBridge::SettingsJson(values)) == values);
    CHECK(ServiceBridge::SettingsFromJson("{\"unknown\":true}").empty());
    for (const char* bad : {"", "[]", "{\"translation/speak\":1}"}) {
        bool is_refused = false;
        try {
            ServiceBridge::SettingsFromJson(bad);
        } catch (const std::invalid_argument&) {
            is_refused = true;
        }
        CHECK_MSG(is_refused, bad);
    }
    // Closing in the middle of a sign-in ends it, and what comes after is an error and no crash.
    auto work = std::async(std::launch::async, [&] { return page.Ask("signIn"); });
    EVENTUALLY(!page.opened().empty());
    page.bridge->Close();
    CHECK(work.get()["result"] == false);
    CHECK(page.Ask("refresh").is_object());
    // A thread that was a little late to ask for the sign-in must not wait for ever.
    CHECK(page.Ask("signIn")["result"] == false);
}

} // namespace xsime::service::testing
