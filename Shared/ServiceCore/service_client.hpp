#pragma once
// The account and AI routes a site serves under /api/. The contract is the Center's
// rssd/SITE-SERVICES.md, section "Clients".
#include "clock.hpp"
#include "http.hpp"
#include "service_address.hpp"
#include "service_error.hpp"
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace xsime::service {

/// One sign-in this device has started: what it sent with the browser and must show again
/// when it trades the answer for tokens. It lives in memory only.
struct ServiceSignInRequest {
    std::string address, state, code_verifier;
    /// The site's sign-in page for this request. Open it in the system browser.
    std::string url;
};

/// An outside platform's user that an account is linked to, such as a linux.do forum user.
struct ServiceIdentity {
    std::string platform;
    /// The user's name on that platform, as the service reports it.
    std::string label;
    std::string PlatformName() const;
    friend bool operator==(const ServiceIdentity& a, const ServiceIdentity& b) { return a.platform == b.platform && a.label == b.label; }
};

/// What the service's owner has given an account beyond an ordinary one. Nobody buys a
/// membership and the app cannot start one: the owner grants it, with an end or without.
struct ServiceMembership {
    /// The entitlement for more requests at the service's AI.
    static constexpr const char* kAi = "ai";

    std::string plan;
    /// When it ends. Nothing: it has no end.
    std::optional<WallTime> until = {};
    /// What it gives. Names this build does not know are kept and not shown.
    std::vector<std::string> entitlements = {};

    /// The service stops naming a membership once it has ended. This is for an answer stored
    /// on the device before that.
    bool IsActive(WallTime now) const { return !until || *until > now; }
    friend bool operator==(const ServiceMembership& a, const ServiceMembership& b) {
        return a.plan == b.plan && a.until == b.until && a.entitlements == b.entitlements;
    }
    friend bool operator!=(const ServiceMembership& a, const ServiceMembership& b) { return !(a == b); }
};

/// An account as the service describes it in an answer.
struct ServiceAccountInfo {
    /// Empty for an account made by signing in with a platform: it has no address and no
    /// password until its owner adds them on the site's page.
    std::string email;
    std::vector<ServiceIdentity> identities = {};
    std::optional<ServiceMembership> membership = {};
    /// Whether the service may use the account's conversations to improve the answers. It may
    /// until the account's owner says no. Nothing from an older service, which has no such choice.
    std::optional<bool> improvement = {};
    friend bool operator==(const ServiceAccountInfo& a, const ServiceAccountInfo& b) {
        return a.email == b.email && a.identities == b.identities && a.membership == b.membership && a.improvement == b.improvement;
    }
};

struct ServiceTokens {
    std::string access_token;
    std::int64_t expires_in = 0;
    std::string refresh_token;
    ServiceAccountInfo account;
};

/// A span of time the service counts requests over, the shortest first.
enum class ServiceAiPeriod { FiveHours, Day, Week, Month };
inline constexpr ServiceAiPeriod kServiceAiPeriods[] = {ServiceAiPeriod::FiveHours, ServiceAiPeriod::Day, ServiceAiPeriod::Week, ServiceAiPeriod::Month};
/// The period a refusal says is used up. Nothing for a refusal of any other kind.
std::optional<ServiceAiPeriod> UsedUp(const ServiceError& refusal);

/// How many requests one period allows, and how many of them are left.
struct ServiceAiWindow {
    ServiceAiPeriod period;
    std::int64_t limit = 0, remaining = 0;
    /// When what was counted is forgotten and the whole number is back. Nothing while nothing has
    /// been counted, and from a service that does not say.
    std::optional<WallTime> resets_at = {};
    friend bool operator==(const ServiceAiWindow& a, const ServiceAiWindow& b) {
        return a.period == b.period && a.limit == b.limit && a.remaining == b.remaining && a.resets_at == b.resets_at;
    }
};

/// Requests the account may make. An account can be counted over several periods at once, and
/// a request has to fit in each of them.
struct ServiceAiAllowance {
    /// The numbers of the period with the least left, so `remaining` is how many requests can
    /// be made now.
    std::int64_t limit = 0, remaining = 0;
    /// Every period this build knows, the shortest first. Empty when it knows none of them.
    std::vector<ServiceAiWindow> windows;

    /// Without `windows` the two numbers are the day's: that is how an older service counts.
    ServiceAiAllowance(std::int64_t limit, std::int64_t remaining, std::optional<std::vector<ServiceAiWindow>> windows = std::nullopt);
    /// What is known of the period a refusal says is used up.
    const ServiceAiWindow* WindowFor(const ServiceError& refusal) const;
    friend bool operator==(const ServiceAiAllowance& a, const ServiceAiAllowance& b) {
        return a.limit == b.limit && a.remaining == b.remaining && a.windows == b.windows;
    }
};

/// The filed model behind the service's AI, as the service's owner words it for the public
/// notice the rules ask for. It is text to show: nothing is chosen or requested by it.
struct ServiceAiModelNotice {
    std::string name;
    /// The filing number. Empty when the service names the model alone.
    std::string filing = {};
    friend bool operator==(const ServiceAiModelNotice& a, const ServiceAiModelNotice& b) { return a.name == b.name && a.filing == b.filing; }
};

/// What the site's AI offers the signed-in account now.
struct ServiceAiSession {
    bool signed_in = false;
    ServiceAiAllowance allowance;
    /// The model notice, when the site gives one.
    std::optional<ServiceAiModelNotice> model;
};

/// Stateless client for one site. The site forwards the calls to its RSSD Center; this client
/// never talks to the Center itself and holds nothing but its user's tokens.
class ServiceClient {
  public:
    /// The official service. Accounts and 犀术AI are this site's.
    static constexpr const char* kOfficialAddress = service_address::kOfficial;
    /// How the site knows this application. The site's owner lists the client and its
    /// redirect address; a sign-in for any other pair is refused before the user is asked.
    static constexpr const char* kClientId = "xsime";
    static constexpr const char* kRedirectUri = "xsime://sign-in";
    static constexpr const char* kCallbackScheme = "xsime";

    /// `address` must be one `service_address::Normalize` takes: HTTPS, or plain HTTP on the
    /// user's own device or network.
    ServiceClient(std::string_view address, std::shared_ptr<Transport> transport);

    const std::string& origin() const { return origin_; }
    const std::shared_ptr<Transport>& transport() const { return transport_; }
    /// The base address of the site's AI.
    std::string AiBaseUrl() const { return origin_ + "/api/ai/v1"; }
    /// Where the user manages the account itself (password) in a browser.
    std::string AccountPage() const { return origin_ + "/account/"; }
    /// Where the service says what it keeps, for how long, and how to have it deleted.
    std::string PrivacyPage() const { return origin_ + "/privacy/"; }
    static std::string Normalize(std::string_view address);

    /// Starts a sign-in with a fresh verifier and state.
    ServiceSignInRequest SignInRequest() const;
    ServiceSignInRequest SignInRequest(std::string verifier, std::string state) const;
    /// Reads the address the sign-in page sent the browser back to. Anything that is not this
    /// request's own answer is refused, so a link from elsewhere cannot finish a sign-in.
    static std::string CodeFrom(std::string_view callback, const ServiceSignInRequest& request);

    /// Trades the code the page answered with for this device's tokens. A code works once.
    ServiceTokens Exchange(const std::string& code, const ServiceSignInRequest& request, const std::string& device_name, const CancelToken& cancel = {}) const;
    /// Replaces both tokens. The old access token stops working at once. The old refresh token is
    /// good until the new pair is first used, so a lost answer is asked for again with it; shown
    /// after that, it ends the sign-in. So the answer is stored before it is used, and two
    /// processes never ask at the same time: of two answers only the later one is good.
    ServiceTokens Refresh(const std::string& refresh_token, const CancelToken& cancel = {}) const;
    /// The account the access token names, as the service knows it now. A membership the owner
    /// granted or ended since this device last traded tokens shows here first.
    ServiceAccountInfo Account(const std::string& token, const CancelToken& cancel = {}) const;
    /// Says whether the site may use the account's conversations to improve the answers. `notice` is
    /// the version of the words the user was shown. Saying no also deletes what was kept for this;
    /// what every request leaves for the safety review is not touched.
    void SetImprovement(bool agree, const std::string& notice, const std::string& token, const CancelToken& cancel = {}) const;
    /// Ends this device's sign-in at the service.
    void Revoke(const std::string& refresh_token, const CancelToken& cancel = {}) const;
    /// Deletes the signed-in account at once and for good, after the user typed its password
    /// again. The account belongs to the site's account pool, so every site and app sharing it
    /// loses it and every sign-in with it ends, this device's tokens included.
    void DeleteAccount(const std::string& token, const std::string& password, const CancelToken& cancel = {}) const;

    /// The requests the signed-in account has left, and the model notice. A site whose AI is
    /// switched off answers 403.
    ServiceAiSession AiSession(const std::string& token, const CancelToken& cancel = {}) const;
    /// Has the site delete the conversations it kept of this account to improve the answers. It
    /// is the AI route with this one word in place of a question. The account's choice stays as it
    /// is, and so does what the site keeps for the safety review.
    void ForgetConversations(const std::string& token, const CancelToken& cancel = {}) const;

    /// A request with the headers every call has, `Accept` first. `body` is JSON, or empty for none.
    HttpRequest Request(const char* method, std::string_view path, const std::string& token, const std::string& body) const;
    /// One call, with whatever the service answers.
    HttpResponse Ask(const char* method, std::string_view path, const std::string& token, const std::string& body, const CancelToken& cancel) const {
        return transport_->Send(Request(method, path, token, body), cancel);
    }
    /// The same. Returns the body of a good answer; throws `ServiceError` for a refusal.
    std::string Call(const char* method, std::string_view path, const std::string& token, const std::string& body, const CancelToken& cancel) const;

    // Reading answers, given as JSON text. Here for the tests.
    static std::optional<ServiceMembership> ReadMembership(std::string_view json);
    static std::optional<ServiceAccountInfo> ReadAccount(std::string_view json);
    static std::optional<std::vector<ServiceAiWindow>> ReadWindows(std::string_view json);
    static std::optional<ServiceAiModelNotice> ReadModelNotice(std::string_view json);

  private:
    std::string origin_;
    std::shared_ptr<Transport> transport_;
};

} // namespace xsime::service
