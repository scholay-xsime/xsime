// The devices over the site's routes.
#include "contract_site.hpp"

namespace xsime::service::testing {
namespace {
constexpr const char* kStoredCredentials = ServiceAccount::kCredentialsKey;
const std::string kClass = "settings.v1";

TestDevice DeviceOn(const std::shared_ptr<ContractSite>& site, Platform platform, const std::string& name, const SettingValues& settings = {}) {
    return {std::make_shared<TestConnection>(ContractSite::SignIn(site).cloud), platform, name, settings};
}
/// The error `work` ends with.
template <typename Work> std::optional<CloudError> ErrorOf(Work&& work) {
    try {
        work();
    } catch (const CloudError& error) {
        return error;
    }
    return std::nullopt;
}
const CancelToken kNever;
} // namespace

TEST(site_cloud, TwoDevicesOverTheSitesRoutes) {
    const auto site = std::make_shared<ContractSite>();
    const auto habit = synced_settings::Habit("wubi86", "full_shape"), speak = std::string(synced_settings::kSpeakTranslation);
    const auto on = SettingValue::Flag(true), off = SettingValue::Flag(false);
    const auto mac = DeviceOn(site, Platform::Windows, "测试电脑", {{habit, on}}), phone = DeviceOn(site, Platform::Android, "测试手机");
    Pair(mac, phone);
    mac.link->Start();
    EVENTUALLY(site->cloud->ListenerCount() == 1);
    std::string text;
    for (int count = 0; count < 20'000; ++count) text += "字";
    phone.link->Send(text, mac.Id(), "标题");
    EVENTUALLY(mac.inbox->texts() == std::vector<std::string>{text});
    const auto is_delivered = [&] {
        phone.link->Refresh();
        return phone.transfers() == std::vector<TransferState>{TransferState::Delivered};
    };
    EVENTUALLY(is_delivered());

    mac.link->SetSync(true);
    phone.link->SetSync(true);
    const auto has_it = [&] {
        phone.link->Refresh();
        return (*phone.settings)[habit] == on;
    };
    EVENTUALLY(has_it());
    // A change made here is written over what the other has written meanwhile.
    phone.connection->OnNextWrite([&] {
        mac.settings->Set(speak, on);
        mac.link->SyncNow();
    });
    phone.settings->Set(habit, off);
    phone.link->Refresh();
    EVENTUALLY((*mac.settings)[habit] == off);
    CHECK((*phone.settings)[speak] == on);

    // Removing ends the phone's sign-in.
    phone.link->ClearSync();
    CHECK(site->cloud->objects().empty());
    mac.link->Remove(phone.Id());
    phone.link->Refresh();
    CHECK(!phone.State().is_signed_in);
    mac.link->Stop();
    CHECK_EQ(site->problems(), std::vector<std::string>());
    for (const char* path : {"POST /api/account/device", "GET /api/account/devices", "POST /api/account/devices/remove", "GET /api/account/events", "POST /api/relay/send",
                             "GET /api/relay/inbox", "POST /api/relay/ack", "GET /api/storage/changes", "POST /api/storage/write", "POST /api/storage/reset"})
        CHECK_MSG(site->HasSeen(path), path);
}

TEST(site_cloud, Refusals) {
    const auto site = std::make_shared<ContractSite>();
    const auto to = DeviceIdentity::Create().id();
    const auto cloud = ContractSite::SignIn(site).cloud;
    const auto send = [&](std::optional<WallTime> expires) { return ErrorOf([&] { cloud->Send("1", TheCrypto().Random(16), to, expires, kNever); }); };
    const std::tuple<int, const char*, CloudError> cases[] = {
        {400, "relay_invalid_request", ErrorKind::Expired},      {400, "invalid_request", CloudError::Other("invalid_request")},
        {403, "service_unavailable", ErrorKind::Unavailable},    {403, "relay_membership_required", ErrorKind::Membership},
        {404, "relay_recipient_unknown", ErrorKind::UnknownRecipient}, {404, "not_found", ErrorKind::Unavailable},
        {409, "relay_device_required", ErrorKind::NotRegistered}, {409, "relay_inbox_full", ErrorKind::RecipientFull},
        {409, "account_device_bound", ErrorKind::DeviceBound},   {409, "account_device_removed", ErrorKind::DeviceRemoved},
        {413, "relay_too_large", ErrorKind::TooLarge},           {429, "relay_rate_limited", ErrorKind::Busy},
        {429, "anything", ErrorKind::Busy},                      {500, "anything", ErrorKind::Offline},
        {502, "", ErrorKind::Offline},                           {503, "account_events_busy", ErrorKind::Busy},
        {409, "storage_epoch_changed", ErrorKind::EpochChanged},
    };
    for (const auto& [status, code, expected] : cases) {
        site->Refuse(status, code);
        CHECK_MSG(send(Now() + 60) == expected, std::to_string(status) + " " + code);
    }
    // What names no time cannot have expired.
    site->Refuse(400, "relay_invalid_request");
    CHECK(send(std::nullopt) == CloudError::Other("relay_invalid_request"));
    site->Refuse(409, "account_device_stale", {{"seq", "18446744073709551615"}});
    CHECK(ErrorOf([&] { cloud->Register("1", kNever); }) == CloudError::StaleRecord(UINT64_MAX));
    for (const char* wrong : {"18446744073709551616", "", "1x", "-1"}) {
        site->Refuse(409, "account_device_stale", {{"seq", wrong}});
        CHECK_MSG(ErrorOf([&] { cloud->Register("1", kNever); }) == CloudError::Other("account_device_stale"), wrong);
    }
    site->cloud->SetOffline(true);
    CHECK(ErrorOf([&] { cloud->Inbox(std::nullopt, kNever); }) == CloudError(ErrorKind::Offline));
}

/// An object that could not be looked for to the end is not one that is not there: what is written
/// over nothing has to be meant so.
TEST(site_cloud, AListIsReadToItsEnd) {
    const auto site = std::make_shared<ContractSite>();
    const auto cloud = ContractSite::SignIn(site).cloud;
    const auto bytes = Bytes("\1\2\3");
    const auto check = [&](std::uint64_t version, const std::optional<Bytes>& expected) {
        const auto object = cloud->Object(kClass, "shared", kNever);
        CHECK(object.epoch == 1 && object.version == version && object.bytes == expected);
        return object;
    };
    const auto written = cloud->Write(bytes, kClass, "shared", check(0, std::nullopt), kNever);
    CHECK(written.version == 1 && !written.conflict);
    check(1, bytes);

    const Json none = Json::array();
    const Json pages[] = {{{"epoch", 1}, {"more", true}, {"changes", none}}, {{"epoch", 1}, {"more", true}, {"changes", none}, {"cursor", "100-151"}},
                          {{"epoch", 1}, {"more", true}, {"changes", none}, {"cursor", 200}}};
    for (const auto& page : pages) {
        site->BreakNextList(page);
        CHECK(ErrorOf([&] { cloud->Object(kClass, "shared", kNever); }) == CloudError::Other("bad_response"));
    }
    // Something was deleted for good meanwhile. The list begins again.
    site->ExpireNextCursor();
    check(1, bytes);
    CHECK_EQ(site->problems(), std::vector<std::string>());
}

TEST(site_cloud, ASignInThatIsOverLeavesNothingBehind) {
    const auto site = std::make_shared<ContractSite>();
    const auto here = ContractSite::SignIn(site);
    site->Refuse(401, "account_token_invalid");
    CHECK(ErrorOf([&] { here.cloud->Devices(kNever); }) == CloudError(ErrorKind::SignedOut));
    CHECK(!here.store->Read(kStoredCredentials));
    CHECK(!here.cloud->Entitlements());
}

/// Without it nobody could tell that the user has signed in to another account, and the devices of
/// the last one would still be trusted.
TEST(site_cloud, AnAnswerWithoutTheAccountIsNotUsed) {
    const auto site = std::make_shared<ContractSite>();
    const auto mac = DeviceOn(site, Platform::Linux, "电脑");
    const Json none = Json::array();
    for (const Json& json : {Json{{"devices", none}}, Json{{"account", ""}, {"devices", none}}, Json{{"account", Json()}, {"devices", none}}}) {
        site->Answer("/api/account/devices", json);
        mac.link->LoadDevices();
        CHECK(mac.State().problem == (DeviceLinkProblem{ProblemKind::Service, CloudError::Other("bad_response")}));
    }
    CHECK_MSG(site->cloud->devices().empty(), "nothing is registered either");
    CHECK(!mac.Vault().account);
}

/// The Center refuses a very large body before it looks at it, and not in its usual words.
TEST(site_cloud, ARefusalByTheServerItselfIsUnderstood) {
    const auto site = std::make_shared<ContractSite>();
    const auto cloud = ContractSite::SignIn(site).cloud;
    for (const char* body : {"", "<html>Payload Too Large</html>", R"({"statusCode":413,"message":"request entity too large"})"}) {
        site->AnswerNext(413, body);
        CHECK_MSG(ErrorOf([&] { cloud->Send("1", TheCrypto().Random(16), DeviceIdentity::Create().id(), Now() + 60, kNever); }) == CloudError(ErrorKind::TooLarge), body);
    }
}

TEST(site_cloud, ARemovalThatWasDoneAlreadyIsNoFailure) {
    const auto site = std::make_shared<ContractSite>();
    const auto mac = DeviceOn(site, Platform::MacOs, "Mac");
    mac.link->LoadDevices();
    mac.link->Remove(DeviceIdentity::Create().id());
    CHECK(!mac.problem());
    CHECK(mac.Vault().removals_to_report.empty());
    CHECK(site->HasSeen("POST /api/account/devices/remove"));
}

/// The stream ends first. What the account page shows is asked for before the sign-in is gone.
TEST(site_cloud, WhyASignInEndedIsKeptForTheAccountPage) {
    for (const std::string reason : {"device_removed", "signed_out"}) {
        const auto site = std::make_shared<ContractSite>();
        const auto here = ContractSite::SignIn(site);
        site->EndSignIns(reason);
        site->Say({"event: ready", "data: {}", "event: end", R"(data: {"reason":")" + reason + "\"}"});
        CHECK(ErrorOf([&] { here.cloud->Events([](CloudEvent) { return true; }, kNever); }) == CloudError(ErrorKind::SignedOut));
        CHECK(!here.store->Read(kStoredCredentials));
        const auto ending = here.account->Ending();
        REQUIRE(ending.has_value());
        CHECK_EQ(ending->IsDeviceRemoved(), reason == "device_removed");
    }
}

TEST(site_cloud, SigningOutReachesTheSite) {
    const auto site = std::make_shared<ContractSite>();
    const auto here = ContractSite::SignIn(site);
    here.cloud->SignOut();
    CHECK(!here.store->Read(kStoredCredentials));
    CHECK_EQ(site->paths().size(), 1u);
}

TEST(site_cloud, TheStream) {
    const auto site = std::make_shared<ContractSite>();
    using Events = std::vector<CloudEvent>;
    const auto events = [&] {
        const auto cloud = ContractSite::SignIn(site).cloud;
        Events seen;
        const auto error = ErrorOf([&] {
            cloud->Events(
                [&](CloudEvent event) {
                    seen.push_back(event);
                    return true;
                },
                kNever);
        });
        return std::pair(seen, error);
    };
    site->Say({": a comment", "event: ready", R"(data: {"relay":null,"storage":null,"heartbeat":25})", "", "event: ping", "data: {}", "event:relay", "data:{}", "event: later", "data: {}",
               "data: {}", "event: storage", "data: {}", "event: devices", "data: {}", "event: end", R"(data: {"reason":"replaced"})", "event: relay", "data: {}"});
    auto [seen, error] = events();
    CHECK(seen == (Events{CloudEvent::Ready, CloudEvent::Relay, CloudEvent::Storage, CloudEvent::Devices, CloudEvent::Replaced}));
    CHECK(!error);
    site->Say({"event: ready", "data: {}", "event: end", R"(data: {"reason":"signed_out"})"});
    std::tie(seen, error) = events();
    CHECK(seen == Events{CloudEvent::Ready});
    CHECK(error == CloudError(ErrorKind::SignedOut));
    site->Say({"event: end", R"(data: {"reason":"device_removed"})"});
    CHECK(events().second == CloudError(ErrorKind::SignedOut));
    site->Refuse(503, "account_events_busy");
    std::tie(seen, error) = events();
    CHECK(seen.empty());
    CHECK(error == CloudError(ErrorKind::Busy));
}

TEST(site_cloud, AMembershipThatIsOverGivesNothing) {
    const auto site = std::make_shared<ContractSite>();
    const auto here = ContractSite::SignIn(site);
    auto credentials = ServiceCredentials::Decode(here.store->Read(kStoredCredentials).value_or(""));
    REQUIRE(credentials && credentials->membership);
    const auto entitlements = [&] {
        here.store->Write(kStoredCredentials, credentials->Encode());
        const auto found = here.cloud->Entitlements();
        return found ? found->size() : 99;
    };
    CHECK_EQ(entitlements(), 3u);
    credentials->membership->until = Now() - 1;
    CHECK_EQ(entitlements(), 0u);
    credentials->membership.reset();
    CHECK_EQ(entitlements(), 0u);
}

} // namespace xsime::service::testing
