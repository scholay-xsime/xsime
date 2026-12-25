#include "service_client.hpp"
#include "crypto.hpp"
#include "json_reading.hpp"
#include "text.hpp"
#include "url.hpp"
#include <algorithm>
#include <cctype>

namespace xsime::service {
using json::At;
using json::Flag;
using json::Json;
using json::Text;
using json::Whole;

namespace {
constexpr const char* kPeriodNames[] = {"fiveHours", "day", "week", "month"};
constexpr const char* kLimitCodes[] = {"ai_five_hour_limit", "ai_daily_limit", "ai_weekly_limit", "ai_monthly_limit"};

std::string Lower(std::string text) {
    for (char& c : text)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return text;
}

/// Reads the `membership` of an account. A site that grants none sends null or leaves the
/// field out. One that cannot be read in full is not shown at all: a membership with an end
/// this build cannot read must not be shown as one without an end.
std::optional<ServiceMembership> Membership(const Json& value) {
    const auto plan = Text(value, "plan");
    if (!plan || plan->empty()) return std::nullopt;
    ServiceMembership membership{*plan};
    if (const Json& end = At(value, "until"); !end.is_null()) {
        const auto text = Text(end);
        membership.until = text ? ParseTime(*text) : std::nullopt;
        if (!membership.until) return std::nullopt;
    }
    if (const Json& names = At(value, "entitlements"); names.is_array())
        for (const auto& name : names)
            if (name.is_string()) membership.entitlements.push_back(name.get<std::string>());
    return membership;
}

/// Reads the `account` of an answer.
std::optional<ServiceAccountInfo> Account(const Json& value) {
    if (!value.is_object()) return std::nullopt;
    ServiceAccountInfo info{Text(value, "email").value_or("")};
    if (const Json& identities = At(value, "identities"); identities.is_array())
        for (const auto& item : identities)
            if (const auto platform = Text(item, "platform"); platform && !platform->empty()) info.identities.push_back({*platform, Text(item, "label").value_or("")});
    // An account is known by its address or by a platform; one with neither is not an answer.
    if (info.email.empty() && info.identities.empty()) return std::nullopt;
    info.membership = Membership(At(value, "membership"));
    info.improvement = Flag(value, "improve");
    return info;
}

ServiceTokens Tokens(const Json& answer) {
    const auto type = Text(answer, "tokenType"), access = Text(answer, "accessToken"), refresh = Text(answer, "refreshToken");
    const auto ttl = Whole(answer, "expiresIn");
    auto account = Account(At(answer, "account"));
    if (!type || Lower(*type) != "bearer" || !access || access->empty() || !ttl || *ttl <= 0 || !refresh || refresh->empty() || !account) throw ServiceError::BadResponse();
    return {*access, *ttl, *refresh, *std::move(account)};
}

/// Reads the periods the account is counted over. Nothing when the answer lists none, as an
/// older site's does not. A period this build does not know, or cannot read, is left out.
std::optional<std::vector<ServiceAiWindow>> Windows(const Json& value) {
    if (!value.is_array()) return std::nullopt;
    std::vector<ServiceAiWindow> windows;
    for (const auto period : kServiceAiPeriods)
        for (const auto& item : value) {
            if (Text(item, "period") != kPeriodNames[static_cast<int>(period)]) continue;
            const auto limit = Whole(item, "limit"), remaining = Whole(item, "remaining");
            if (!limit || !remaining) continue;
            const auto resets = Text(item, "resetsAt");
            windows.push_back({period, *limit, *remaining, resets ? ParseTime(*resets) : std::nullopt});
            break;
        }
    return windows;
}

/// Reads `disclosure`, the site owner's words for the model notice. Both are null until they
/// are filled in, and one without a model says nothing.
std::optional<ServiceAiModelNotice> ModelNotice(const Json& value) {
    ServiceAiModelNotice notice{Trimmed(Text(value, "model").value_or("")), Trimmed(Text(value, "filing").value_or(""))};
    if (notice.name.empty()) return std::nullopt;
    return notice;
}

Json Read(std::string_view text) { return Json::parse(text.begin(), text.end(), nullptr, false); }

/// The first characters of a name, as the service takes no longer one.
std::string FirstCharacters(const std::string& text, std::size_t count) {
    std::string result = text;
    while (CharacterCount(result) > count) result = PrefixBytes(result, result.size() - 1);
    return result;
}
} // namespace

ServiceError::ServiceError(int status, std::string code, std::string message, std::optional<std::string> reason)
    : status(status), code(std::move(code)), message(std::move(message)), reason(std::move(reason)) {}

ServiceError ServiceError::FromBody(int status, std::string_view body) {
    const Json answer = json::Object(body);
    const Json& error = At(answer, "error");
    return {status, Text(error, "code").value_or("http_" + std::to_string(status)), Text(error, "message").value_or(""), Text(error, "reason")};
}

std::string ServiceIdentity::PlatformName() const {
    if (platform == "linuxdo") return "LINUX DO";
    if (platform == "apple") return "Apple";
    if (platform == "google") return "Google";
    return platform;
}

std::optional<ServiceAiPeriod> UsedUp(const ServiceError& refusal) {
    for (const auto period : kServiceAiPeriods)
        if (refusal.code == kLimitCodes[static_cast<int>(period)]) return period;
    return std::nullopt;
}

ServiceAiAllowance::ServiceAiAllowance(std::int64_t limit, std::int64_t remaining, std::optional<std::vector<ServiceAiWindow>> windows)
    : limit(limit), remaining(remaining), windows(windows ? *std::move(windows) : std::vector<ServiceAiWindow>{{ServiceAiPeriod::Day, limit, remaining}}) {}

const ServiceAiWindow* ServiceAiAllowance::WindowFor(const ServiceError& refusal) const {
    const auto period = UsedUp(refusal);
    const auto found = std::find_if(windows.begin(), windows.end(), [&](const auto& window) { return window.period == period; });
    return found == windows.end() ? nullptr : &*found;
}

ServiceClient::ServiceClient(std::string_view address, std::shared_ptr<Transport> transport) : origin_(Normalize(address)), transport_(std::move(transport)) {}

std::string ServiceClient::Normalize(std::string_view address) {
    std::string text = Trimmed(address);
    while (!text.empty() && text.back() == '/') text.pop_back();
    if (text.find("://") == std::string::npos) text = "https://" + text;
    const auto url = Url::Parse(text);
    if (!url || url->host.empty() || url->has_user || url->query || url->fragment || !url->path.empty()) throw ServiceError::InvalidAddress();
    const bool is_loopback = url->host == "localhost" || url->host == "127.0.0.1" || url->host == "::1";
    if (url->scheme != "https" && !(url->scheme == "http" && is_loopback)) throw ServiceError::InvalidAddress();
    return url->Origin();
}

HttpRequest ServiceClient::Request(const char* method, std::string_view path, const std::string& token, const std::string& body) const {
    HttpRequest request;
    request.method = method;
    request.url = origin_ + "/" + std::string(path);
    request.headers = {{"Accept", "application/json"}, {"Cache-Control", "no-cache"}};
    if (!token.empty()) request.headers.emplace_back("Authorization", "Bearer " + token);
    if (!body.empty()) {
        request.headers.emplace_back("Content-Type", "application/json");
        request.body = body;
    }
    return request;
}

std::string ServiceClient::Call(const char* method, std::string_view path, const std::string& token, const std::string& body, const CancelToken& cancel) const {
    HttpResponse response = Ask(method, path, token, body, cancel);
    if (response.status < 200 || response.status >= 300) throw ServiceError::FromBody(response.status, response.body);
    return std::move(response.body);
}

ServiceSignInRequest ServiceClient::SignInRequest() const {
    return SignInRequest(Base64Encode(TheCrypto().Random(32)), Base64Encode(TheCrypto().Random(16)));
}

ServiceSignInRequest ServiceClient::SignInRequest(std::string verifier, std::string state) const {
    // The PKCE challenge for a verifier: the base64url of its SHA-256.
    const std::string url = origin_ + "/account/authorize/?client_id=" + kClientId + "&redirect_uri=" + kRedirectUri
                            + "&code_challenge=" + Base64Encode(TheCrypto().Sha256(verifier)) + "&code_challenge_method=S256&state=" + PercentEncode(state);
    return {origin_, std::move(state), std::move(verifier), url};
}

std::string ServiceClient::CodeFrom(std::string_view callback, const ServiceSignInRequest& request) {
    const auto url = Url::Parse(callback);
    // Windows writes a slash behind the host of an address that has no path.
    if (!url || Lower(url->scheme) != kCallbackScheme || Lower(url->host) != "sign-in" || url->has_user || !url->port.empty() || (!url->path.empty() && url->path != "/"))
        throw ServiceError::SignInMismatch();
    std::optional<std::string> state, code;
    bool is_refused = false;
    for (const auto& [name, value] : url->QueryItems()) {
        if (name == "state") state = value;
        if (name == "code") code = value;
        if (name == "error") is_refused = true;
    }
    if (state != request.state) throw ServiceError::SignInMismatch();
    if (is_refused) throw ServiceError::SignInCancelled();
    if (!code || code->empty()) throw ServiceError::SignInMismatch();
    return *code;
}

ServiceTokens ServiceClient::Exchange(const std::string& code, const ServiceSignInRequest& request, const std::string& device_name, const CancelToken& cancel) const {
    Json body{{"grantType", "authorization_code"}, {"code", code}, {"codeVerifier", request.code_verifier}, {"clientId", kClientId}, {"redirectUri", kRedirectUri}};
    if (!device_name.empty()) body["deviceName"] = FirstCharacters(device_name, 80);
    return Tokens(json::Object(Call("POST", "api/account/token", {}, json::Write(body), cancel)));
}

ServiceTokens ServiceClient::Refresh(const std::string& refresh_token, const CancelToken& cancel) const {
    const Json body{{"grantType", "refresh_token"}, {"refreshToken", refresh_token}, {"clientId", kClientId}};
    return Tokens(json::Object(Call("POST", "api/account/token", {}, json::Write(body), cancel)));
}

ServiceAccountInfo ServiceClient::Account(const std::string& token, const CancelToken& cancel) const {
    const Json answer = json::Object(Call("GET", "api/account/me", token, {}, cancel));
    auto account = service::Account(At(answer, "account"));
    if (!account) throw ServiceError::BadResponse();
    return *std::move(account);
}

void ServiceClient::SetImprovement(bool agree, const std::string& notice, const std::string& token, const CancelToken& cancel) const {
    const Json answer = json::Object(Call("POST", "api/account/improve", token, json::Write({{"agree", agree}, {"notice", notice}}), cancel));
    // Any other answer would have the switch say something the service does not hold to.
    if (Flag(answer, "improve") != agree) throw ServiceError::BadResponse();
}

void ServiceClient::Revoke(const std::string& refresh_token, const CancelToken& cancel) const {
    (void)Call("POST", "api/account/token/revoke", {}, json::Write({{"refreshToken", refresh_token}}), cancel);
}

void ServiceClient::DeleteAccount(const std::string& token, const std::string& password, const CancelToken& cancel) const {
    const Json answer = json::Object(Call("POST", "api/account/delete", token, json::Write({{"password", password}}), cancel));
    if (Flag(answer, "deleted") != true) throw ServiceError::BadResponse();
}

ServiceAiSession ServiceClient::AiSession(const std::string& token, const CancelToken& cancel) const {
    const Json answer = json::Object(Call("GET", "api/ai/session", token, {}, cancel));
    const auto signed_in = Flag(answer, "signedIn");
    const auto limit = Whole(answer, "limit"), remaining = Whole(answer, "remaining");
    if (!signed_in || !limit || !remaining) throw ServiceError::BadResponse();
    return {*signed_in, ServiceAiAllowance(*limit, *remaining, Windows(At(answer, "windows"))), ModelNotice(At(answer, "disclosure"))};
}

void ServiceClient::ForgetConversations(const std::string& token, const CancelToken& cancel) const {
    const Json answer = json::Object(Call("POST", "api/ai/v1/messages", token, json::Write({{"conversation_consent", "withdrawn"}}), cancel));
    if (Text(answer, "conversations") != "deleted") throw ServiceError::BadResponse();
}

std::optional<ServiceMembership> ServiceClient::ReadMembership(std::string_view text) { return Membership(Read(text)); }
std::optional<ServiceAccountInfo> ServiceClient::ReadAccount(std::string_view text) { return service::Account(Read(text)); }
std::optional<std::vector<ServiceAiWindow>> ServiceClient::ReadWindows(std::string_view text) { return Windows(Read(text)); }
std::optional<ServiceAiModelNotice> ServiceClient::ReadModelNotice(std::string_view text) { return ModelNotice(Read(text)); }

} // namespace xsime::service
