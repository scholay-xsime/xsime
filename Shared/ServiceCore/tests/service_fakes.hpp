#pragma once
// Stand-ins for the service, the store for secrets and the clock.
#include "../crypto.hpp"
#include "../json_reading.hpp"
#include "../service_account_model.hpp"
#include "../url.hpp"
#include "harness.hpp"
#include <atomic>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <future>
#include <random>

namespace xsime::service::testing {
using Json = nlohmann::json;

/// A folder for one test, which goes with it.
class TemporaryFolder {
  public:
    TemporaryFolder() : path_(std::filesystem::temp_directory_path() / ("xsime-service-core-" + std::to_string(std::random_device{}()) + std::to_string(std::random_device{}()))) {
        std::filesystem::create_directories(path_);
    }
    ~TemporaryFolder() {
        std::error_code ignored;
        std::filesystem::remove_all(path_, ignored);
    }
    TemporaryFolder(const TemporaryFolder&) = delete;
    TemporaryFolder& operator=(const TemporaryFolder&) = delete;
    std::filesystem::path operator/(const char* name) const { return path_ / name; }
    const std::filesystem::path& path() const { return path_; }

  private:
    std::filesystem::path path_;
};

class MemoryStore final : public ServiceSecretStore {
  public:
    std::optional<Bytes> Read(const std::string& key) override {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (is_closed) throw SystemError("Store", -25308);
        const auto found = items_.find(key);
        return found == items_.end() ? std::nullopt : std::optional(found->second);
    }
    void Write(const std::string& key, const Bytes& data) override {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (writing_fails != 0) throw SystemError("Store", writing_fails);
        items_[key] = data;
    }
    void Delete(const std::string& key) override {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (deleting_fails != 0) throw SystemError("Store", deleting_fails);
        items_.erase(key);
    }
    /// Stands for a locked store: nothing can be read, not even that nothing is there.
    std::atomic<bool> is_closed{false};
    /// What the store answers to whatever it is given to keep, when it does not keep it.
    std::atomic<int> writing_fails{0};
    std::atomic<int> deleting_fails{0};

  private:
    std::mutex mutex_;
    std::map<std::string, Bytes> items_;
};

/// Holds back whoever waits until it is opened.
class Gate {
  public:
    void Wait() {
        std::unique_lock<std::mutex> lock(mutex_);
        changed_.wait(lock, [&] { return is_open_; });
    }
    void Open() {
        const std::lock_guard<std::mutex> lock(mutex_);
        is_open_ = true;
        changed_.notify_all();
    }

  private:
    std::mutex mutex_;
    std::condition_variable changed_;
    bool is_open_ = false;
};

struct Clock {
    std::atomic<double> value{1'800'000'000};
    double now() const { return value; }
    void Advance(double seconds) { value = value + seconds; }
};

/// Stands in for a site's `/api/account` and `/api/ai` routes, following the Center's rules
/// for clients: a code works once and only with its verifier, and a refresh replaces both tokens.
/// The refresh token it was made with stays good until the new pair is first used; shown after
/// that, it ends the sign-in.
class FakeSite final : public Transport {
  public:
    /// Settings, read under the lock. Change them with `Set`.
    struct Settings {
        std::vector<std::string> models{"fast", "deep"};
        bool ai_off = false;
        int limit = 300, remaining = 298;
        /// What the answer lists under `windows`, or null for a site that counts by the day alone.
        Json windows;
        /// What the answer says of the model under `disclosure`.
        Json model_notice;
        /// Answers every call with this status, as a service in trouble would.
        int failing = 0;
        bool offline = false;
        /// Makes a refresh slow enough for two callers to overlap.
        double refresh_delay = 0;
        /// Runs while the answer to a refresh is on its way, with how many were asked for by then.
        /// Throwing loses the answer; the site has given it all the same.
        std::function<void(int refresh, const CancelToken&)> while_answering;
        /// What the answers say of the account's choice under `improve`: true until its owner says
        /// no, or nothing for a site that leaves the field out.
        std::optional<bool> improve;
        /// A site whose token answers say nothing of the choice, though `me` does.
        bool tokens_leave_improve_out = false;
        /// The site takes the choice, but its answer does not arrive.
        bool loses_improve_answer = false;
        /// An account made by signing in with a platform: no address, no password.
        bool passwordless = false;
        /// What the answers say of the account's membership. Discarded: a site that knows no
        /// memberships and leaves the field out.
        Json membership = Json(Json::value_t::discarded);
        /// A site whose proxy does not pass `GET /api/account/me` on.
        bool without_me = false;
        /// What `me` answers in place of the account, as a site of another shape would.
        Json me_answer;
        /// Makes `me` slow enough for something else to happen meanwhile.
        double me_delay = 0;
        /// Runs before `me` is answered, to do something while the answer is on its way.
        std::function<void()> before_me;
        /// Runs once `me` has been answered, before the answer arrives.
        std::function<void()> while_me_travels;
        /// A site in disorder: it renews tokens and takes none of them.
        bool takes_no_token = false;
        /// Runs before tokens are traded.
        std::function<void()> before_refresh;
        /// Runs once a sign-in has been revoked, before the answer arrives.
        std::function<void()> while_revoked_travels;
        /// Runs before the site is asked what its AI allows.
        std::function<void()> before_session;
    };
    struct Seen {
        int refresh_calls = 0, me_started = 0, me_calls = 0, forgotten = 0;
        std::vector<std::pair<bool, std::string>> improve_asked;
        std::vector<std::string> revoked, device_names;
        bool deleted = false;
        /// The tokens and bodies 犀术AI was asked with.
        std::vector<std::string> ai_tokens, ai_bodies;
    };
    struct AiAnswer {
        int status;
        std::string body;
    };

    const std::string password = "stand-in-password";

    void Set(const std::function<void(Settings&)>& change) {
        const std::lock_guard<std::mutex> lock(mutex_);
        change(settings_);
    }
    Seen seen() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return seen_;
    }
    std::string access() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return "rssd_at_" + std::to_string(generation_);
    }
    std::string refresh() const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return "rssd_rt_" + std::to_string(generation_);
    }

    /// What the sign-in page does once the user agrees: issues a code for this request.
    std::string Agree(const std::string& page) {
        const auto url = Url::Parse(page);
        REQUIRE(url && url->path == "/account/authorize/");
        std::map<std::string, std::string> query;
        for (const auto& [name, value] : url->QueryItems()) query[name] = value;
        REQUIRE(query["client_id"] == "xsime" && query["code_challenge_method"] == "S256");
        const std::string code = "rssd_code_" + Base64Encode(TheCrypto().Random(16));
        const std::lock_guard<std::mutex> lock(mutex_);
        codes_[code] = query["code_challenge"];
        return query["redirect_uri"] + "?code=" + code + "&state=" + query["state"];
    }
    /// What the site's own page does when the visitor deletes the account there.
    void DeleteOnSite() {
        const std::lock_guard<std::mutex> lock(mutex_);
        seen_.deleted = true;
        is_live_ = false;
    }
    /// Another of the account's devices takes this one off the list, which ends its sign-in.
    void RemoveDevice() {
        const std::lock_guard<std::mutex> lock(mutex_);
        is_live_ = false;
        end_reason_ = "device_removed";
    }
    /// Ends the access token without the client knowing, as a refresh elsewhere would.
    void ExpireAccessToken() {
        const std::lock_guard<std::mutex> lock(mutex_);
        ++generation_;
    }
    /// What 犀术AI answers next, one after another. Forgets what it was asked before.
    void PlanAi(std::vector<AiAnswer> answers) {
        const std::lock_guard<std::mutex> lock(mutex_);
        ai_answers_.assign(answers.begin(), answers.end());
        seen_.ai_tokens.clear();
        seen_.ai_bodies.clear();
    }

    void Stream(const HttpRequest& request, const std::function<bool(int)>& status, const std::function<bool(std::string_view)>& data, const CancelToken& cancel) override {
        // Whatever the address: the same site answers for the official service and for a server of the user's own.
        const auto host = request.url.find("://");
        const std::string path = request.url.substr(std::min(request.url.find('/', host == std::string::npos ? 0 : host + 3), request.url.size()));
        const Json body = json::Object(request.body);
        const bool is_refresh = json::Text(body, "grantType") == "refresh_token", is_me = path == "/api/account/me";
        const auto settings = [&] {
            const std::lock_guard<std::mutex> lock(mutex_);
            if (is_me) ++seen_.me_started;
            return settings_;
        }();
        if (settings.offline) throw NetworkError("offline");
        if (is_refresh && settings.refresh_delay > 0 && !cancel.Sleep(settings.refresh_delay)) throw CancelledError();
        if (is_me && settings.me_delay > 0 && !cancel.Sleep(settings.me_delay)) throw CancelledError();
        if (is_me && settings.before_me) settings.before_me();
        if (is_refresh && settings.before_refresh) settings.before_refresh();
        if (path == "/api/ai/session" && settings.before_session) settings.before_session();
        const auto answer = Handle(request, path, body);
        if (is_me && settings.while_me_travels) settings.while_me_travels();
        if (path == "/api/account/token/revoke" && settings.while_revoked_travels) settings.while_revoked_travels();
        if (path == "/api/account/improve" && settings.loses_improve_answer) throw NetworkError("lost");
        if (is_refresh && settings.while_answering) settings.while_answering(seen().refresh_calls, cancel);
        cancel.ThrowIfCancelled();
        if (!status(answer.status)) return;
        // In pieces, as a network does.
        for (std::size_t start = 0; start < answer.body.size(); start += 7)
            if (!data(std::string_view(answer.body).substr(start, 7))) return;
    }

  private:
    static AiAnswer Reply(int status, const Json& json) { return {status, json.dump()}; }
    static AiAnswer Refuse(int status, const std::string& code, const std::string& reason = {}) {
        Json error{{"code", code}, {"message", code}};
        if (!reason.empty()) error["reason"] = reason;
        return Reply(status, {{"error", error}});
    }
    /// The first call with the newest pair uses up the refresh token it was given for.
    bool IsSignedIn(const std::string& bearer) {
        if (settings_.takes_no_token || !is_live_ || bearer != "rssd_at_" + std::to_string(generation_)) return false;
        traded_.clear();
        return true;
    }
    /// The account as every answer describes it.
    Json Account() const {
        Json json = settings_.passwordless ? Json{{"email", nullptr}, {"identities", Json::array({{{"platform", "linuxdo"}, {"label", "neo"}}})}}
                                           : Json{{"email", "reader@example.test"}, {"identities", Json::array()}};
        if (!settings_.membership.is_discarded()) json["membership"] = settings_.membership;
        if (settings_.improve) json["improve"] = *settings_.improve;
        return json;
    }
    AiAnswer Issue() {
        spent_.insert("rssd_rt_" + std::to_string(generation_));
        ++generation_;
        is_live_ = true;
        Json account = Account();
        if (settings_.tokens_leave_improve_out) account.erase("improve");
        return Reply(201, {{"tokenType", "Bearer"},
                           {"accessToken", "rssd_at_" + std::to_string(generation_)},
                           {"expiresIn", 3600},
                           {"refreshToken", "rssd_rt_" + std::to_string(generation_)},
                           {"account", account}});
    }

    AiAnswer Handle(const HttpRequest& request, const std::string& path, const Json& body) {
        const std::lock_guard<std::mutex> lock(mutex_);
        if (settings_.failing != 0) return Refuse(settings_.failing, settings_.failing == 429 ? "account_rate_limited" : "upstream_unavailable");
        std::string bearer;
        for (const auto& [name, value] : request.headers) {
            if (name == "Authorization") bearer = value.substr(std::string("Bearer ").size());
            CHECK(name != "Cookie" && name != "Origin");
        }
        const std::string route = request.method + " " + path, newest = "rssd_rt_" + std::to_string(generation_);
        const auto text = [&](const char* name) { return json::Text(body, name).value_or(""); };
        if (route == "POST /api/account/token") {
            if (text("grantType") == "authorization_code") {
                if (text("clientId") != "xsime" || text("redirectUri") != "xsime://sign-in") return Refuse(400, "account_client_unknown");
                // The first attempt spends the code, right or wrong.
                const auto code = codes_.find(text("code"));
                if (code == codes_.end()) return Refuse(400, "account_grant_invalid");
                const std::string challenge = code->second;
                codes_.erase(code);
                if (Base64Encode(TheCrypto().Sha256(text("codeVerifier"))) != challenge) return Refuse(400, "account_grant_invalid");
                if (body.contains("deviceName")) seen_.device_names.push_back(text("deviceName"));
                traded_.clear();
                end_reason_.clear();
                const auto reply = Issue();
                // A replay ends the sign-in it belongs to, and no other.
                spent_.clear();
                return reply;
            }
            if (text("grantType") != "refresh_token" || text("clientId") != "xsime") return Refuse(400, "account_invalid_request");
            const std::string token = text("refreshToken");
            ++seen_.refresh_calls;
            if (!is_live_ || (token != newest && token != traded_)) {
                if (spent_.count(token) != 0) is_live_ = false; // a replay ends the sign-in
                return Refuse(400, "account_grant_invalid", end_reason_);
            }
            if (token == newest) traded_ = token;
            return Issue();
        }
        if (route == "POST /api/account/token/revoke") {
            seen_.revoked.push_back(text("refreshToken"));
            if (text("refreshToken") == newest) is_live_ = false;
            return Reply(200, {{"signedIn", false}});
        }
        if (route == "GET /api/account/me") {
            ++seen_.me_calls;
            if (settings_.without_me) return Refuse(404, "not_found");
            if (!IsSignedIn(bearer)) return Refuse(401, "account_token_invalid");
            return Reply(200, settings_.me_answer.is_null() ? Json{{"account", Account()}, {"client", {{"id", "xsime"}}}} : settings_.me_answer);
        }
        if (route == "POST /api/account/improve") {
            if (!settings_.improve) return Refuse(404, "not_found");
            if (!IsSignedIn(bearer)) return Refuse(401, "account_token_invalid");
            const auto agree = json::Flag(body, "agree");
            if (body.size() != 2 || !agree || text("notice").empty()) return Refuse(400, "account_invalid_request");
            seen_.improve_asked.emplace_back(*agree, text("notice"));
            settings_.improve = agree;
            if (!*agree) ++seen_.forgotten; // what was kept for it goes with it
            return Reply(201, {{"improve", *agree}});
        }
        if (route == "POST /api/account/delete") {
            if (!IsSignedIn(bearer)) return Refuse(401, "account_token_invalid");
            // An account without a password is deleted only from the site's page.
            if (settings_.passwordless) return Refuse(403, "account_reauth_required");
            if (text("password") != password) return Refuse(403, "account_wrong_password");
            // The account and every sign-in with it go.
            seen_.deleted = true;
            is_live_ = false;
            return Reply(201, {{"deleted", true}, {"signedIn", false}, {"account", nullptr}});
        }
        if (route == "GET /api/ai/session") {
            if (settings_.ai_off) return Refuse(403, "service_unavailable");
            if (!IsSignedIn(bearer)) return Refuse(401, "account_token_invalid");
            Json json{{"signedIn", true}, {"day", "2026-12-15"}, {"limit", settings_.limit}, {"remaining", settings_.remaining}, {"ownKey", false}};
            if (!settings_.windows.is_null()) json["windows"] = settings_.windows;
            if (!settings_.model_notice.is_null()) json["disclosure"] = settings_.model_notice;
            if (!settings_.models.empty()) {
                json["models"] = settings_.models;
                json["defaultModel"] = settings_.models[0];
            }
            return Reply(200, json);
        }
        if (route == "POST /api/ai/v1/messages" && body.contains("messages")) {
            seen_.ai_tokens.push_back(bearer);
            seen_.ai_bodies.push_back(request.body);
            if (ai_answers_.empty()) return {500, ""};
            const auto answer = ai_answers_.front();
            ai_answers_.pop_front();
            return answer;
        }
        if (route == "POST /api/ai/v1/messages") {
            if (settings_.ai_off) return Refuse(403, "service_unavailable");
            if (!IsSignedIn(bearer)) return Refuse(401, "account_token_invalid");
            if (body.size() != 1 || text("conversation_consent") != "withdrawn") return Refuse(400, "ai_invalid_request");
            ++seen_.forgotten;
            return Reply(200, {{"conversations", "deleted"}});
        }
        return Refuse(404, "not_found");
    }

    mutable std::mutex mutex_;
    Settings settings_;
    Seen seen_;
    std::string end_reason_;
    std::map<std::string, std::string> codes_; // code → challenge
    int generation_ = 0;
    bool is_live_ = false;
    std::set<std::string> spent_;
    /// The refresh token the newest pair was given for, until that pair is first used.
    std::string traded_;
    std::deque<AiAnswer> ai_answers_;
};

} // namespace xsime::service::testing
