// The devices over the site's routes.
#include "../site_cloud.hpp"
#include "../text.hpp"
#include "link_fakes.hpp"

namespace xsime::service::testing {
namespace {
constexpr const char* kStoredCredentials = ServiceAccount::kCredentialsKey;
const std::string kClass = "settings.v1";

/// A site that takes and answers what the Center's contract (`rssd/SITE-SERVICES.md`: Devices,
/// Notifications, The device relay, Storage) says, and nothing else, over the service in memory.
class ContractSite final : public Transport {
  public:
    explicit ContractSite(std::shared_ptr<MemoryDeviceCloud> cloud = std::make_shared<MemoryDeviceCloud>()) : cloud(std::move(cloud)) {}
    const std::shared_ptr<MemoryDeviceCloud> cloud;

    struct SignedIn {
        std::shared_ptr<ServiceAccount> account;
        std::shared_ptr<SiteDeviceCloud> cloud;
        std::shared_ptr<MemoryStore> store;
    };

    /// Refuses the next request with this.
    void Refuse(int status, const std::string& code, Json extra = Json::object()) {
        const std::lock_guard<std::mutex> lock(mutex_);
        refusals_.push_back({status, code, std::move(extra)});
    }
    /// Answers the next request with this, whatever it was.
    void AnswerNext(int status, std::string body) {
        const std::lock_guard<std::mutex> lock(mutex_);
        raw_ = HttpResponse{status, std::move(body)};
    }
    /// Answers this path so from now on.
    void Answer(const std::string& path, Json json) {
        const std::lock_guard<std::mutex> lock(mutex_);
        answers_[path] = std::move(json);
    }
    /// Why every sign-in here is over, as a refresh says it.
    void EndSignIns(const std::string& reason) {
        const std::lock_guard<std::mutex> lock(mutex_);
        ending_ = reason;
    }
    /// Ends the next list of objects with this in place of its last page.
    void BreakNextList(Json page) {
        const std::lock_guard<std::mutex> lock(mutex_);
        broken_page_ = std::move(page);
    }
    /// Refuses to go on with the next list of objects, once.
    void ExpireNextCursor() {
        const std::lock_guard<std::mutex> lock(mutex_);
        expires_cursor_ = true;
    }
    /// What the next stream says, and then ends.
    void Say(std::vector<std::string> lines) {
        const std::lock_guard<std::mutex> lock(mutex_);
        lines_ = std::move(lines);
    }
    std::vector<std::string> problems() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return problems_;
    }
    std::vector<std::string> paths() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return paths_;
    }
    bool HasSeen(const std::string& path) const {
        const auto all = paths();
        return std::find(all.begin(), all.end(), path) != all.end();
    }

    static SignedIn SignIn(const std::shared_ptr<ContractSite>& site) {
        const std::string token = "at-" + Base64Encode(TheCrypto().Random(9));
        {
            const auto connection = site->cloud->SignIn();
            const std::lock_guard<std::mutex> lock(site->mutex_);
            site->connections_[token] = connection;
        }
        ServiceCredentials credentials;
        credentials.address = "https://site.example";
        credentials.email = "a@example.test";
        credentials.access_token = token;
        credentials.access_expires_at = Now() + 3'600;
        credentials.refresh_token = "rt-" + token;
        credentials.membership = ServiceMembership{"member", std::nullopt, {"ai", "relay", "sync"}};
        SignedIn out;
        out.store = std::make_shared<MemoryStore>();
        out.store->Write(kStoredCredentials, credentials.Encode());
        out.account = std::make_shared<ServiceAccount>(out.store, site);
        out.cloud = std::make_shared<SiteDeviceCloud>(out.account);
        return out;
    }

    void Stream(const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data, const CancelToken& cancel) override {
        const auto url = Url::Parse(request.url);
        REQUIRE(url.has_value());
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            paths_.push_back(request.method + " " + url->path);
        }
        if (url->path == "/api/account/events") return StreamEvents(request, status, data, cancel);
        const auto answer = AnswerTo(request, *url, cancel);
        if (status(answer.status)) (void)data(answer.body);
    }

  private:
    struct Refusal {
        int status;
        std::string code;
        Json extra = Json::object();
    };
    using Query = std::map<std::string, std::string>;

    void Complain(const std::string& text) {
        const std::lock_guard<std::mutex> lock(mutex_);
        problems_.push_back(text);
    }
    static std::string Header(const HttpRequest& request, const std::string& name) {
        for (const auto& [key, value] : request.headers)
            if (key == name) return value;
        return {};
    }
    std::shared_ptr<DeviceCloud> ConnectionOf(const HttpRequest& request) const {
        const auto header = Header(request, "Authorization");
        if (header.rfind("Bearer ", 0) != 0) return nullptr;
        const std::lock_guard<std::mutex> lock(mutex_);
        const auto found = connections_.find(header.substr(7));
        return found == connections_.end() ? nullptr : found->second;
    }
    static HttpResponse Refused(const Refusal& refusal) {
        Json error{{"code", refusal.code}, {"message", "在页面上显示的文字"}};
        error.update(refusal.extra);
        return {refusal.status, Json{{"error", error}}.dump()};
    }
    std::optional<Refusal> NextRefusal() {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (refusals_.empty()) return std::nullopt;
        const Refusal refusal = refusals_.front();
        refusals_.pop_front();
        return refusal;
    }

    static Refusal RefusalFor(const CloudError& error, bool storage) {
        switch (error.kind) {
        case ErrorKind::Offline: throw NetworkError("offline");
        case ErrorKind::SignedOut: return {401, "account_token_invalid"};
        case ErrorKind::NotRegistered: return {409, "relay_device_required"};
        case ErrorKind::DeviceBound: return {409, "account_device_bound"};
        case ErrorKind::DeviceRemoved: return {409, "account_device_removed"};
        case ErrorKind::StaleRecord: return {409, "account_device_stale", {{"seq", std::to_string(error.sequence)}}};
        case ErrorKind::Membership: return {403, storage ? "storage_membership_required" : "relay_membership_required"};
        case ErrorKind::UnknownRecipient: return {404, "relay_recipient_unknown"};
        case ErrorKind::RecipientFull: return {409, "relay_inbox_full"};
        case ErrorKind::TooLarge: return {413, "relay_too_large"};
        case ErrorKind::Expired: return {400, "relay_invalid_request"};
        case ErrorKind::EpochChanged: return {409, "storage_epoch_changed", {{"epoch", 2}}};
        case ErrorKind::Busy: return {429, "relay_rate_limited"};
        case ErrorKind::Unavailable: return {404, "not_found"};
        case ErrorKind::Other: break;
        }
        return {400, error.code};
    }

    HttpResponse AnswerTo(const HttpRequest& request, const Url& url, const CancelToken& cancel) {
        const std::string& path = url.path;
        const auto starts = [&](const char* prefix) { return path.rfind(prefix, 0) == 0; };
        Query query;
        for (const auto& [name, value] : url.QueryItems()) query[name] = value;
        std::string reason;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (raw_) {
                auto answer = std::move(*raw_);
                raw_.reset();
                return answer;
            }
            if (const auto found = answers_.find(path); found != answers_.end()) return {200, found->second.dump()};
            reason = ending_;
        }
        // Tokens are not what is tested here: a refresh ends the sign-in.
        if (!starts("/api/relay/") && !starts("/api/storage/") && !starts("/api/account/device"))
            return Refused({401, "account_grant_invalid", reason.empty() ? Json::object() : Json{{"reason", reason}}});
        auto refusal = NextRefusal();
        if (path == "/api/storage/changes" && query["after"] != "0") {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (std::exchange(expires_cursor_, false)) refusal = Refusal{410, "storage_cursor_expired", {{"epoch", 1}}};
        }
        if (refusal) return Refused(*refusal);
        if (url.scheme != "https") Complain("not HTTPS");
        const auto connection = ConnectionOf(request);
        if (!connection) return Refused({401, "account_token_invalid"});
        try {
            return {200, Handle(request, path, query, *connection, cancel).dump()};
        } catch (const CloudError& error) {
            return Refused(RefusalFor(error, starts("/api/storage/")));
        }
    }

    [[noreturn]] void Invalid(const std::string& what, const char* code = "invalid_request") {
        Complain(what);
        throw CloudError::Other(code);
    }
    Json Body(const HttpRequest& request, const std::set<std::string>& fields, const std::string& optional = {}) {
        const Json json = Json::parse(request.body, nullptr, false);
        std::set<std::string> names;
        if (json.is_object())
            for (const auto& [name, value] : json.items())
                if (name != optional) names.insert(name);
        if (request.method != "POST" || Header(request, "Content-Type") != "application/json" || names != fields) Invalid("body of " + request.url);
        return json;
    }
    Bytes Decoded(const Json& value, const std::string& name) {
        const auto data = Base64Decode(json::Text(value, name.c_str()).value_or(""));
        if (!data || data->empty()) Invalid(name);
        return *data;
    }
    static Json ObjectJson(const CloudObject& object) {
        return {{"version", object.version}, {"deleted", false}, {"ciphertext", object.bytes ? Json(Base64Encode(*object.bytes)) : Json()}, {"updatedAt", FormatTime(Now())}};
    }

    Json Handle(const HttpRequest& request, const std::string& path, Query& query, DeviceCloud& connection, const CancelToken& cancel) {
        const std::string route = request.method + " " + path;
        if (route == "POST /api/account/device") {
            connection.Register(Decoded(Body(request, {"signedRecord"}), "signedRecord"), cancel);
            return {{"device", Json::object()}};
        }
        if (route == "GET /api/account/devices") {
            const auto list = connection.Devices(cancel);
            Json devices = Json::array();
            for (const auto& device : list.devices) {
                const auto record = DeviceRecord(device.record);
                devices.push_back({{"deviceId", record.id().text()}, {"signedRecord", Base64Encode(device.record)}, {"platform", Name(record.platform())}, {"name", record.name()},
                                   {"registeredAt", FormatTime(Now())}, {"lastSeenAt", FormatTime(device.last_seen.value_or(Now()))}, {"current", device.is_current}});
            }
            return {{"account", list.account}, {"devices", devices}};
        }
        if (route == "POST /api/account/devices/remove") {
            const auto device = DeviceId::FromText(json::Text(Body(request, {"deviceId"}), "deviceId").value_or(""));
            if (!device) Invalid("deviceId");
            bool is_there = false;
            const auto list = connection.Devices(cancel);
            for (const auto& one : list.devices) is_there = is_there || DeviceRecord(one.record).id() == *device;
            connection.Remove(*device, cancel);
            // The Center also answers this way when somebody else was quicker. That is no failure.
            return {{"removed", is_there}};
        }
        if (route == "POST /api/relay/send") {
            const Json json = Body(request, {"to", "id", "ciphertext"}, "expiresAt");
            const auto to = DeviceId::FromText(json::Text(json, "to").value_or(""));
            const auto id = json::Text(json, "id").value_or(""), time = json::Text(json, "expiresAt").value_or("");
            const auto expires = ParseTime(time);
            const bool is_id = id.size() >= 16 && id.size() <= 64
                               && id.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") == std::string::npos;
            if (!to || !is_id || json.contains("expiresAt") != expires.has_value()) Invalid("send", "relay_invalid_request");
            const auto sent = Decoded(json, "ciphertext");
            // An envelope says when it is over. A message of a pairing leaves that to the service.
            if ((sent.rfind("XSP", 0) == 0) == expires.has_value()) Complain("expiresAt");
            connection.Send(sent, id, *to, expires, cancel);
            return {{"id", id}, {"stored", true}, {"expiresAt", FormatTime(expires.value_or(Now() + 7 * 86'400))}};
        }
        if (route == "GET /api/relay/inbox") {
            const bool has_after = query.count("after") == 1;
            if (query["limit"] != "50" || query.size() != (has_after ? 2u : 1u)) Invalid("inbox", "relay_invalid_request");
            const auto inbox = connection.Inbox(has_after ? std::optional(query["after"]) : std::nullopt, cancel);
            Json envelopes = Json::array();
            for (const auto& item : inbox.items)
                envelopes.push_back({{"receipt", item.receipt}, {"id", "x"}, {"from", "x"}, {"sentAt", FormatTime(Now())}, {"expiresAt", FormatTime(Now())}, {"ciphertext", Base64Encode(item.bytes)}});
            return {{"envelopes", envelopes}, {"more", inbox.more}};
        }
        if (route == "POST /api/relay/ack") {
            const Json json = Body(request, {"receipts"});
            const Json& receipts = json.at("receipts");
            if (!receipts.is_array() || receipts.empty() || receipts.size() > 200) Invalid("ack", "relay_invalid_request");
            connection.Acknowledge(receipts.get<std::vector<std::string>>(), cancel);
            return {{"deleted", receipts.size()}};
        }
        if (route == "GET /api/storage/changes") {
            const std::string collection = query["collection"], next = "100-151";
            // The object comes on the second page. What a cursor looks like is up to the service.
            const auto found = connection.Object(collection, "shared", cancel);
            if (query["after"] == "0") {
                const Json other{{"collection", collection}, {"id", "other"}, {"version", 1}, {"deleted", true}, {"ciphertext", Json()}};
                return {{"epoch", found.epoch}, {"cursor", next}, {"more", true}, {"changes", Json::array({other})}};
            }
            if (query["after"] != next) Invalid("cursor", "storage_invalid_request");
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                if (!broken_page_.is_null()) return std::exchange(broken_page_, Json());
            }
            Json changes = Json::array();
            if (found.version != 0) {
                Json change = ObjectJson(found);
                change["collection"] = collection;
                change["id"] = "shared";
                changes.push_back(change);
            }
            return {{"epoch", found.epoch}, {"cursor", "152"}, {"more", false}, {"changes", changes}};
        }
        if (route == "POST /api/storage/write") {
            const Json json = Body(request, {"epoch", "writes"});
            const auto epoch = json::Whole(json, "epoch");
            const Json& writes = json.at("writes");
            if (!epoch || !writes.is_array() || writes.size() != 1 || writes[0].size() != 4 || !json::At(writes[0], "base").is_number_unsigned())
                Invalid("write", "storage_invalid_request");
            const Json& entry = writes[0];
            const auto name = json::Text(entry, "collection").value_or(""), id = json::Text(entry, "id").value_or("");
            Json result{{"collection", name}, {"id", id}};
            const auto written = connection.Write(Decoded(entry, "ciphertext"), name, id, {*epoch, entry.at("base").get<std::uint64_t>()}, cancel);
            if (written.conflict) {
                result["error"] = "storage_conflict";
                result["current"] = ObjectJson(*written.conflict);
            } else {
                result["version"] = written.version;
            }
            return {{"epoch", *epoch}, {"results", Json::array({result})}};
        }
        if (route == "POST /api/storage/reset") {
            const auto epoch = json::Whole(Body(request, {"epoch"}), "epoch");
            if (!epoch) Invalid("reset", "storage_invalid_request");
            connection.Clear(*epoch, cancel);
            return {{"epoch", *epoch + 1}, {"cursor", "0"}};
        }
        Invalid(route);
    }

    void StreamEvents(const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data, const CancelToken& cancel) {
        if (request.method != "GET" || Header(request, "Accept") != "text/event-stream" || request.idle_timeout <= 25 || request.total_timeout != 0) Complain("stream");
        const auto refuse = [&](const Refusal& refusal) {
            const auto answer = Refused(refusal);
            if (status(answer.status)) (void)data(answer.body);
        };
        if (const auto refusal = NextRefusal()) return refuse(*refusal);
        std::optional<std::vector<std::string>> lines;
        {
            const std::lock_guard<std::mutex> lock(mutex_);
            lines.swap(lines_);
        }
        if (lines) {
            std::string all;
            for (const auto& line : *lines) all += line + "\r\n";
            if (!status(200)) return;
            // In pieces, as a network does.
            for (std::size_t start = 0; start < all.size(); start += 5)
                if (!data(std::string_view(all).substr(start, 5))) return;
            return;
        }
        const auto connection = ConnectionOf(request);
        if (!connection) return refuse({401, "account_token_invalid"});
        bool is_open = false;
        const auto open = [&] {
            if (!is_open) is_open = status(200);
            return is_open;
        };
        try {
            connection->Events(
                [&](CloudEvent event) {
                    if (!open()) return false;
                    switch (event) {
                    case CloudEvent::Ready: return data("event: ready\ndata: {\"relay\":{\"waiting\":false},\"storage\":{\"epoch\":1,\"cursor\":\"0\"},\"heartbeat\":25}\n\n");
                    case CloudEvent::Relay: return data("event: relay\ndata: {\"waiting\":true}\n\n");
                    case CloudEvent::Storage: return data("event: storage\ndata: {\"epoch\":1,\"cursor\":\"43\"}\n\n");
                    case CloudEvent::Devices: return data("event: devices\ndata: {}\n\n");
                    case CloudEvent::Replaced: break;
                    }
                    return data("event: end\ndata: {\"reason\":\"replaced\"}\n\n");
                },
                cancel);
        } catch (const CloudError& error) {
            if (error.kind != ErrorKind::SignedOut) throw NetworkError("lost");
            if (open()) (void)data("event: end\ndata: {\"reason\":\"signed_out\"}\n\n");
        }
    }

    mutable std::mutex mutex_;
    std::map<std::string, std::shared_ptr<DeviceCloud>> connections_;
    std::deque<Refusal> refusals_;
    std::optional<HttpResponse> raw_;
    std::map<std::string, Json> answers_;
    std::string ending_;
    std::optional<std::vector<std::string>> lines_;
    /// What `changes` hands out in place of the last page, once.
    Json broken_page_;
    bool expires_cursor_ = false;
    std::vector<std::string> problems_, paths_;
};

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
