#include "site_cloud.hpp"
#include "device_storage.hpp"
#include "json_reading.hpp"
#include "url.hpp"

namespace xsime::service {
using json::Json;
using ErrorKind = CloudError::Kind;

namespace {

CloudError BadResponse() { return CloudError::Other("bad_response"); }

/// Reads a refusal. A 401 stays a `ServiceError`, which is what makes the account trade its tokens.
[[noreturn]] void Refuse(int status, std::string_view body) {
    const auto error = ServiceError::FromBody(status, body);
    if (error.code == "account_device_stale") {
        const Json answer = json::Object(body);
        const auto text = json::Text(json::At(answer, "error"), "seq").value_or("");
        std::uint64_t sequence = 0;
        bool is_number = !text.empty() && text.size() <= 20;
        for (const char digit : text) {
            const auto value = static_cast<std::uint64_t>(digit - '0');
            is_number = is_number && digit >= '0' && digit <= '9' && sequence <= (UINT64_MAX - value) / 10;
            if (!is_number) break;
            sequence = sequence * 10 + value;
        }
        if (is_number) throw CloudError::StaleRecord(sequence);
    }
    throw error;
}

/// Runs work at the service and puts what goes wrong in the terms the devices act on.
template <typename Work> auto Translated(Work&& work) {
    try {
        return work();
    } catch (const ServiceError& error) {
        throw SiteDeviceCloud::ErrorFor(error.status, error.code);
    } catch (const NetworkError&) {
        throw CloudError(ErrorKind::Offline);
    } catch (const SystemError&) {
        throw CloudError(ErrorKind::Offline);
    }
}

Json Answer(const std::string& body) {
    Json answer = Json::parse(body, nullptr, false);
    if (!answer.is_object()) throw BadResponse();
    return answer;
}

std::optional<std::uint64_t> Version(const Json& value) {
    const Json& version = json::At(value, "version");
    if (version.is_number_unsigned()) return version.get<std::uint64_t>();
    return std::nullopt;
}

CloudObject ReadObject(const Json& value, std::int64_t epoch) {
    const auto version = Version(value);
    if (!version) throw BadResponse();
    const auto text = json::Text(value, "ciphertext");
    if (!text) return {epoch, *version, {}};
    // An object that cannot be read must not look like one that is not there.
    return {epoch, *version, Base64Decode(*text).value_or(Bytes())};
}

const Json& List(const Json& value, const char* name) {
    const Json& list = json::At(value, name);
    if (!list.is_array()) throw BadResponse();
    return list;
}

} // namespace

CloudError SiteDeviceCloud::ErrorFor(int status, const std::string& code) {
    static const std::map<std::string, ErrorKind> kinds{
        {"account_device_bound", ErrorKind::DeviceBound},        {"account_device_removed", ErrorKind::DeviceRemoved},
        {"relay_device_required", ErrorKind::NotRegistered},     {"relay_membership_required", ErrorKind::Membership},
        {"storage_membership_required", ErrorKind::Membership},  {"relay_recipient_unknown", ErrorKind::UnknownRecipient},
        {"relay_inbox_full", ErrorKind::RecipientFull},          {"relay_too_large", ErrorKind::TooLarge},
        {"storage_too_large", ErrorKind::TooLarge},              {"storage_full", ErrorKind::TooLarge},
        {"storage_epoch_changed", ErrorKind::EpochChanged},      {"account_rate_limited", ErrorKind::Busy},
        {"relay_rate_limited", ErrorKind::Busy},                 {"storage_rate_limited", ErrorKind::Busy},
        {"account_events_busy", ErrorKind::Busy},                {"service_unavailable", ErrorKind::Unavailable},
    };
    if (const auto known = kinds.find(code); known != kinds.end()) return known->second;
    if (status == 401) return ErrorKind::SignedOut;
    // A site that does not have these routes.
    if (status == 404 || status == 405) return ErrorKind::Unavailable;
    // The Center refuses a very large body before it looks at it, and in words of its own.
    if (status == 413) return ErrorKind::TooLarge;
    if (status == 429) return ErrorKind::Busy;
    if (status >= 500) return ErrorKind::Offline;
    return CloudError::Other(code);
}

std::string SiteDeviceCloud::Call(const char* method, const std::string& path, const std::string& body, const CancelToken& cancel) {
    return Translated([&] {
        return account_->Authorized([&](const ServiceClient& client, const std::string& token) {
            HttpResponse answer = client.Ask(method, path, token, body, cancel);
            if (answer.status < 200 || answer.status >= 300) Refuse(answer.status, answer.body);
            return std::move(answer.body);
        });
    });
}

std::optional<std::set<std::string>> SiteDeviceCloud::Entitlements() {
    std::optional<ServiceCredentials> credentials;
    try {
        credentials = account_->Stored();
    } catch (const SystemError&) {
        throw StorageError(StorageError::Kind::Unavailable);
    }
    if (!credentials) return std::nullopt;
    if (!credentials->membership || !credentials->membership->IsActive(now_())) return std::set<std::string>();
    const auto& names = credentials->membership->entitlements;
    return std::set<std::string>(names.begin(), names.end());
}

bool SiteDeviceCloud::MayKeysBeLost() {
    const auto credentials = account_->Credentials();
    return credentials && credentials->has_replaced_unreadable;
}
void SiteDeviceCloud::KeysAreSettled() { account_->KeysAreSettled(); }

void SiteDeviceCloud::SignOut() { account_->SignOut(); }

// Devices

void SiteDeviceCloud::Register(const Bytes& record, const CancelToken& cancel) {
    (void)Answer(Call("POST", "api/account/device", json::Write({{"signedRecord", Base64Encode(record)}}), cancel));
}

CloudDeviceList SiteDeviceCloud::Devices(const CancelToken& cancel) {
    const Json answer = Answer(Call("GET", "api/account/devices", {}, cancel));
    // Without the account's name nobody could tell that the user signed in to another one, and
    // the devices of the last one would still be trusted.
    const auto account = json::Text(answer, "account");
    if (!account || account->empty()) throw BadResponse();
    CloudDeviceList list{*account, {}};
    for (const auto& device : List(answer, "devices")) {
        const auto record = Base64Decode(json::Text(device, "signedRecord").value_or("?"));
        if (!record) continue;
        const auto last_seen = json::Text(device, "lastSeenAt");
        list.devices.push_back({*record, last_seen ? ParseTime(*last_seen) : std::nullopt, json::Flag(device, "current").value_or(false)});
    }
    return list;
}

void SiteDeviceCloud::Remove(const DeviceId& device, const CancelToken& cancel) {
    (void)Answer(Call("POST", "api/account/devices/remove", json::Write({{"deviceId", device.text()}}), cancel));
}

// Relay

void SiteDeviceCloud::Send(const Bytes& bytes, const Bytes& id, const DeviceId& to, std::optional<WallTime> expires_at, const CancelToken& cancel) {
    Json body{{"to", to.text()}, {"id", Base64Encode(id)}, {"ciphertext", Base64Encode(bytes)}};
    if (expires_at) body["expiresAt"] = FormatTime(*expires_at);
    try {
        (void)Answer(Call("POST", "api/relay/send", json::Write(body), cancel));
    } catch (const CloudError& error) {
        // The rest of it is as the service wants it, whatever the user sends.
        if (expires_at && error == CloudError::Other("relay_invalid_request")) throw CloudError(ErrorKind::Expired);
        throw;
    }
}

CloudInbox SiteDeviceCloud::Inbox(const std::optional<std::string>& after, const CancelToken& cancel) {
    const Json answer = Answer(Call("GET", "api/relay/inbox?limit=50" + (after ? "&after=" + PercentEncode(*after) : std::string()), {}, cancel));
    CloudInbox inbox;
    for (const auto& envelope : List(answer, "envelopes")) {
        const auto receipt = json::Text(envelope, "receipt"), text = json::Text(envelope, "ciphertext");
        // What is not written properly is passed on as nothing, to be dropped and acknowledged like any other bad envelope.
        if (receipt) inbox.items.push_back({*receipt, (text ? Base64Decode(*text) : std::nullopt).value_or(Bytes())});
    }
    inbox.more = json::Flag(answer, "more").value_or(false);
    return inbox;
}

void SiteDeviceCloud::Acknowledge(const std::vector<std::string>& receipts, const CancelToken& cancel) {
    (void)Answer(Call("POST", "api/relay/ack", json::Write({{"receipts", receipts}}), cancel));
}

// Storage

CloudObject SiteDeviceCloud::Object(const std::string& class_name, const std::string& object, const CancelToken& cancel) {
    // Only the service can read a cursor. It goes back as it came.
    std::string after = "0";
    for (int page = 0; page < 100; ++page) {
        Json answer;
        try {
            answer = Answer(Call("GET", "api/storage/changes?collection=" + PercentEncode(class_name) + "&after=" + PercentEncode(after), {}, cancel));
        } catch (const CloudError& error) {
            if (after == "0" || error != CloudError::Other("storage_cursor_expired")) throw;
            after = "0";
            continue;
        }
        const auto epoch = json::Whole(answer, "epoch");
        if (!epoch) throw BadResponse();
        for (const auto& change : List(answer, "changes"))
            if (json::Text(change, "collection") == class_name && json::Text(change, "id") == object) return ReadObject(change, *epoch);
        if (json::Flag(answer, "more") != true) return {*epoch, 0, {}};
        // A list that cannot be read to its end does not say that the object is not there.
        const auto cursor = json::Text(answer, "cursor");
        if (!cursor || *cursor == after) break;
        after = *cursor;
    }
    throw BadResponse();
}

CloudWrite SiteDeviceCloud::Write(const Bytes& bytes, const std::string& class_name, const std::string& object, const CloudObject& current, const CancelToken& cancel) {
    const Json entry{{"collection", class_name}, {"id", object}, {"base", current.version}, {"ciphertext", Base64Encode(bytes)}};
    const Json answer = Answer(Call("POST", "api/storage/write", json::Write({{"epoch", current.epoch}, {"writes", Json::array({entry})}}), cancel));
    const auto epoch = json::Whole(answer, "epoch");
    const Json& results = List(answer, "results");
    if (!epoch || results.empty() || !results[0].is_object()) throw BadResponse();
    const Json& result = results[0];
    if (const auto refusal = json::Text(result, "error")) {
        const Json& now = json::At(result, "current");
        if (*refusal != "storage_conflict" || !now.is_object()) throw ErrorFor(200, *refusal);
        return {0, ReadObject(now, *epoch)};
    }
    const auto version = Version(result);
    if (!version) throw BadResponse();
    return {*version};
}

void SiteDeviceCloud::Clear(std::int64_t epoch, const CancelToken& cancel) { (void)Answer(Call("POST", "api/storage/reset", json::Write({{"epoch", epoch}}), cancel)); }

// Notifications

namespace {

/// Reads the event stream. Every event is an `event:` line and one `data:` line.
class EventReader {
  public:
    explicit EventReader(const std::function<bool(CloudEvent)>& event) : event_(event) {}

    /// False once the stream is over.
    bool Append(std::string_view data) {
        pending_.append(data);
        std::size_t start = 0;
        for (std::size_t end = 0; (end = pending_.find('\n', start)) != std::string::npos; start = end + 1) {
            std::string_view line = std::string_view(pending_).substr(start, end - start);
            if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
            if (!Line(line)) return false;
        }
        pending_.erase(0, start);
        // No line of this service comes anywhere near that.
        return pending_.size() <= 65'536;
    }
    bool is_signed_out() const { return is_signed_out_; }

  private:
    static std::optional<std::string_view> Value(std::string_view field, std::string_view line) {
        if (line.substr(0, field.size()) != field) return std::nullopt;
        line.remove_prefix(field.size());
        if (!line.empty() && line.front() == ' ') line.remove_prefix(1);
        return line;
    }
    bool Line(std::string_view line) {
        if (const auto name = Value("event:", line)) name_ = std::string(*name);
        const auto data = Value("data:", line);
        if (!data) return true;
        const std::string name = std::move(name_);
        name_.clear();
        if (name == "ready") return event_(CloudEvent::Ready);
        if (name == "relay") return event_(CloudEvent::Relay);
        if (name == "storage") return event_(CloudEvent::Storage);
        if (name == "devices") return event_(CloudEvent::Devices);
        if (name != "end") return true;
        const auto reason = json::Text(json::Object(*data), "reason").value_or("");
        if (reason == "replaced") (void)event_(CloudEvent::Replaced);
        is_signed_out_ = reason == "signed_out" || reason == "device_removed";
        return false;
    }

    const std::function<bool(CloudEvent)>& event_;
    std::string pending_, name_;
    bool is_signed_out_ = false;
};

} // namespace

void SiteDeviceCloud::Events(const std::function<bool(CloudEvent)>& event, const CancelToken& cancel) {
    const bool is_signed_out = Translated([&] {
        return account_->Authorized([&](const ServiceClient& client, const std::string& token) {
            HttpRequest request = client.Request("GET", "api/account/events", token, {});
            request.headers[0] = {"Accept", "text/event-stream"};
            // The service says something every 25 seconds. A connection that is silent for longer is dead.
            request.idle_timeout = 60;
            EventReader reader(event);
            int answered = 0;
            std::string refusal;
            StreamInto(
                *client.transport(), request,
                [&](int status) {
                    answered = status;
                    return true;
                },
                [&](std::string_view data) {
                    if (answered == 200) return reader.Append(data);
                    refusal.append(data);
                    return refusal.size() < 4'096;
                },
                cancel);
            if (answered != 200) Refuse(answered, refusal);
            return reader.is_signed_out();
        });
    });
    if (!is_signed_out) return;
    // Finds the sign-in gone, and keeps the reason for the account page.
    try {
        account_->CheckSession();
    } catch (const std::exception&) {
    }
    throw CloudError(ErrorKind::SignedOut);
}

} // namespace xsime::service
