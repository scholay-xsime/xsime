#pragma once
#include "../site_cloud.hpp"
#include "../text.hpp"
#include "link_fakes.hpp"

namespace xsime::service::testing {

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

    /// Makes this token stand for a new sign-in.
    void Admit(const std::string& token) {
        const auto connection = cloud->SignIn();
        const std::lock_guard<std::mutex> lock(mutex_);
        connections_[token] = connection;
    }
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
        site->Admit(token);
        ServiceCredentials credentials;
        credentials.address = "https://site.example";
        credentials.email = "a@example.test";
        credentials.access_token = token;
        credentials.access_expires_at = Now() + 3'600;
        credentials.refresh_token = "rt-" + token;
        credentials.membership = ServiceMembership{"member", std::nullopt, {"ai", "relay", "sync"}};
        SignedIn out;
        out.store = std::make_shared<MemoryStore>();
        out.store->Write(ServiceAccount::kCredentialsKey, credentials.Encode());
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

} // namespace xsime::service::testing
