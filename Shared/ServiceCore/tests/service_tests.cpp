// Signing in, the account, its membership and 犀术AI. Follows ServiceTests.swift.
#include "../file_lock.hpp"
#include "../service_text.hpp"
#include "service_fakes.hpp"

using namespace xsime::service;
using namespace xsime::service::testing;
namespace texts = xsime::service::service_text;
using Phase = ServiceAccountState::Phase;

namespace {
const TimeZone kUtc = [](WallTime) { return 0; };
const TimeZone kShanghai = [](WallTime) { return 8 * 3600; };

/// The code of the refusal `work` ends with; "network" and "system" for the others.
template <typename Work> std::string CodeOf(Work&& work) {
    try {
        (void)work();
        return "accepted";
    } catch (const ServiceError& error) {
        return error.code;
    } catch (const NetworkError&) {
        return "network";
    } catch (const SystemError&) {
        return "system";
    } catch (const AnswerError& error) {
        return error.what();
    } catch (const CancelledError&) {
        return "cancelled";
    }
}
#define CODE(expression) CodeOf([&] { (void)(expression); return 0; })

/// 2027-06-30T00:00:00Z, after the test clock's start.
constexpr double kMemberUntil = 1'814'313'600;
const Json kMemberJson{{"plan", "member"}, {"until", "2027-06-30T00:00:00.000Z"}, {"entitlements", {"ai"}}};
const ServiceMembership kMember{"member", kMemberUntil, {"ai"}};

std::optional<ServiceMembership> ReadMembership(const Json& json) { return ServiceClient::ReadMembership(json.dump()); }
std::optional<std::vector<ServiceAiWindow>> ReadWindows(const Json& json) { return ServiceClient::ReadWindows(json.dump()); }

/// The example of the Center's contract, asked in Shanghai at 14:02 that day.
const Json kCounted = Json::parse(R"([{"period":"fiveHours","limit":100,"remaining":37,"resetsAt":"2026-12-23T11:02:10.000Z"},
    {"period":"week","limit":1000,"remaining":640,"resetsAt":"2026-12-30T06:02:10.000Z"},
    {"period":"month","limit":3000,"remaining":2640,"resetsAt":"2027-01-22T06:02:10.000Z"}])");
constexpr double kAsked = 1'798'005'730; // 2026-12-23T06:02:10Z

/// One or more processes that share a store, at one site.
struct Setting {
    std::shared_ptr<FakeSite> site = std::make_shared<FakeSite>();
    std::shared_ptr<MemoryStore> store = std::make_shared<MemoryStore>();
    Clock clock;

    std::shared_ptr<ServiceAccount> Account(const std::filesystem::path& lock = {}, double patience = 10) {
        return std::make_shared<ServiceAccount>(store, site, ServiceAccountOptions{lock, patience, [this] { return clock.now(); }});
    }
    ServiceCredentials SignIn(ServiceAccount& account, const std::string& device_name = "Test PC") {
        const auto request = account.BeginSignIn("https://svc.test");
        return account.CompleteSignIn(request, site->Agree(request.url), device_name);
    }
    ServiceAccountModel Model(const std::shared_ptr<ServiceAccount>& account, ServiceAccountModel::Listener listener = {}) {
        return ServiceAccountModel(account, "https://svc.test", "", std::move(listener), [this] { return clock.now(); }, "https://svc.test");
    }
    ServiceBrowser Browser() {
        return [this](const std::string& page) { return site->Agree(page); };
    }
};

template <typename Work> auto InBackground(Work&& work) { return std::async(std::launch::async, std::forward<Work>(work)); }
} // namespace

// The client

/// The rule both implementations keep: docs/protocols/service-address.md.
TEST(service, AddressVectors) {
    const Json vectors = Vectors("service-address");
    CHECK_EQ(vectors.at("official").get<std::string>(), std::string(service_address::kOfficial));
    CHECK(!vectors.at("valid").empty() && !vectors.at("invalid").empty());
    for (const auto& entry : vectors.at("valid")) {
        const auto input = entry.at("input").get<std::string>(), origin = entry.at("origin").get<std::string>();
        CHECK_EQ_MSG(service_address::Normalize(input), origin, input);
        CHECK_EQ_MSG(service_address::Normalize(origin), origin, "kept as it is: " + origin);
        CHECK_EQ_MSG(service_address::IsOfficial(input), entry.at("official").get<bool>(), input);
        CHECK_EQ_MSG(ServiceClient(input, nullptr).origin(), origin, input);
        // What a platform takes that reaches other machines by HTTPS only.
        const std::string plain = entry.value("plain", "");
        CHECK_EQ_MSG(!plain.empty(), origin.rfind("http://", 0) == 0, input);
        using service_address::PlainHttp;
        for (const auto& one : {std::pair{PlainHttp::kThisDevice, plain.empty() || plain == "device"}, std::pair{PlainHttp::kNever, plain.empty()}}) {
            // Not a structured binding: the checks capture, and C++17 cannot capture one.
            const PlainHttp rule = one.first;
            if (one.second) CHECK_EQ_MSG(service_address::Normalize(input, rule), origin, input);
            else CHECK_EQ_MSG(CODE(service_address::Normalize(input, rule)), "address_needs_https", input);
        }
    }
    for (const auto& entry : vectors.at("invalid")) {
        const auto input = entry.get<std::string>();
        for (const auto rule : {service_address::PlainHttp::kOwnNetwork, service_address::PlainHttp::kThisDevice, service_address::PlainHttp::kNever})
            CHECK_EQ_MSG(CODE(service_address::Normalize(input, rule)), "invalid_address", input);
        CHECK_MSG(!service_address::IsOfficial(input), input);
    }
    CHECK_EQ(service_address::Shown("https://xsime.com"), "xsime.com");
    CHECK_EQ(service_address::Shown(" http://192.168.1.20:8080/ "), "192.168.1.20:8080");
    CHECK_EQ(service_address::Shown("not an address"), "not an address");
}

TEST(service, TheServerTextsNameTheServer) {
    for (const bool chinese : {true, false}) {
        CHECK_EQ(service_text::SignedOutNote(chinese, "https://xsime.com/"), service_text::SignedOutNote(chinese));
        const auto own = service_text::SignedOutNote(chinese, "http://192.168.1.20:8080");
        CHECK(own.find("192.168.1.20:8080") != std::string::npos);
        // Nothing of the official service is promised for another server.
        for (const char* word : {"xsime.com", "阿里云", "Alibaba", "犀术AI", "XSIME AI", "会员", "member"}) CHECK_MSG(own.find(word) == std::string::npos, word);
        CHECK(service_text::OwnServerPitch(chinese).find(chinese ? "犀术AI" : "XSIME AI") == std::string::npos);
        CHECK_EQ(service_text::ServerValue("xsime.com", chinese), chinese ? "官方服务" : "Official service");
        CHECK_EQ(service_text::ServerValue("https://ime.example.org:8443", chinese), "ime.example.org:8443");
        CHECK(service_text::ServerInvalid(chinese).find("https://") != std::string::npos);
        CHECK_EQ(service_text::Message(ServiceError::InvalidAddress(), chinese), service_text::ServerInvalid(chinese));
        // Neither promises plain HTTP: where it may go differs by platform.
        CHECK(service_text::ServerInvalid(chinese).find("http://") == std::string::npos);
        CHECK(service_text::ServerNeedsHttps(chinese).find("https://") != std::string::npos);
        CHECK_EQ(service_text::Message(ServiceError::AddressNeedsHttps(), chinese), service_text::ServerNeedsHttps(chinese));
    }
}

TEST(service, AddressRules) {
    CHECK_EQ(ServiceClient::Normalize(" xsime.example/ "), "https://xsime.example");
    CHECK_EQ(ServiceClient::Normalize("http://127.0.0.1:8080"), "http://127.0.0.1:8080");
    for (const char* bad : {"http://xsime.example", "https://user@xsime.example", "https://xsime.example/path", "https://xsime.example?x=1", "ftp://xsime.example", ""})
        CHECK_EQ_MSG(CODE(ServiceClient::Normalize(bad)), "invalid_address", bad);
    const ServiceClient client("https://xsime.example", nullptr);
    CHECK_EQ(client.AiBaseUrl(), "https://xsime.example/api/ai/v1");
    CHECK_EQ(client.AccountPage(), "https://xsime.example/account/");
    CHECK_EQ(client.PrivacyPage(), "https://xsime.example/privacy/");
}

/// The verifier and challenge of RFC 7636, appendix B.
TEST(service, SignInRequestCarriesThePkceChallenge) {
    const ServiceClient client("https://svc.test", nullptr);
    const auto request = client.SignInRequest("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk", "state-1");
    CHECK_EQ(request.url, "https://svc.test/account/authorize/?client_id=xsime&redirect_uri=xsime://sign-in&code_challenge=E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM"
                          "&code_challenge_method=S256&state=state-1");
    CHECK_EQ(request.address, "https://svc.test");
    const auto fresh = client.SignInRequest(), other = client.SignInRequest();
    CHECK_EQ(fresh.code_verifier.size(), 43u);
    CHECK(fresh.state.size() >= 22);
    CHECK(fresh.code_verifier != other.code_verifier);
    CHECK(fresh.state != other.state);
    CHECK(fresh.code_verifier.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_") == std::string::npos);
    CHECK_MSG(fresh.url.find(fresh.code_verifier) == std::string::npos, "the verifier never leaves the device before the trade");
}

TEST(service, OnlyThisRequestsAnswerIsAccepted) {
    const auto request = ServiceClient("https://svc.test", nullptr).SignInRequest("v", "s1");
    const auto code = [&](const char* text) { return CodeOf([&] { return ServiceClient::CodeFrom(text, request); }); };
    CHECK_EQ(ServiceClient::CodeFrom("xsime://sign-in?code=c1&state=s1", request), "c1");
    CHECK_EQ(ServiceClient::CodeFrom("XSIME://sign-in?state=s1&code=c1", request), "c1");
    CHECK_EQ_MSG(ServiceClient::CodeFrom("xsime://sign-in/?state=s1&code=c1", request), "c1", "as Windows hands it over");
    for (const char* text : {"xsime://sign-in?code=c1&state=other", "xsime://sign-in?code=c1", "xsime://sign-in?state=s1", "xsime://sign-in?code=&state=s1",
                             "xsime://other?code=c1&state=s1", "xsime://sign-in/extra?code=c1&state=s1", "https://sign-in?code=c1&state=s1",
                             "xsime://sign-in:1?code=c1&state=s1", "xsime://a@sign-in?code=c1&state=s1", "", "nothing",
                             // A refusal that is not this request's is not believed either.
                             "xsime://sign-in?error=access_denied&state=other"})
        CHECK_EQ_MSG(code(text), "sign_in_mismatch", text);
    CHECK_EQ(code("xsime://sign-in?error=access_denied&state=s1"), "sign_in_cancelled");
}

TEST(service, AMembershipIsReadOnlyWhenItIsWhole) {
    CHECK(ReadMembership(kMemberJson) == kMember);
    // Without fractions of a second, and in another zone, it is the same moment.
    CHECK(ReadMembership({{"plan", "member"}, {"until", "2027-06-30T00:00:00Z"}})->until == kMemberUntil);
    CHECK(ReadMembership({{"plan", "member"}, {"until", "2027-06-30T08:00:00+08:00"}})->until == kMemberUntil);
    // No end, said either way. What this build does not know is kept; what is not a name is dropped.
    CHECK(ReadMembership({{"plan", "member"}, {"until", nullptr}, {"entitlements", {"ai", "relay", 7}}}) == (ServiceMembership{"member", std::nullopt, {"ai", "relay"}}));
    CHECK(ReadMembership({{"plan", "member"}}) == ServiceMembership{"member"});
    // An ordinary account, and answers that are not a membership.
    CHECK(!ServiceClient::ReadMembership(""));
    for (const Json& nothing : {Json(nullptr), Json("member"), Json{{"until", nullptr}}, Json{{"plan", ""}}, Json{{"plan", 1}}}) CHECK_MSG(!ReadMembership(nothing), nothing.dump());
    // An end that cannot be read must not turn into "no end".
    for (const Json& end : {Json("2027-06-30"), Json("soon"), Json(1'814'313'600), Json(true)}) CHECK_MSG(!ReadMembership({{"plan", "member"}, {"until", end}}), end.dump());
    CHECK(ServiceMembership{"member"}.IsActive(1e12));
    CHECK(kMember.IsActive(kMemberUntil - 1));
    CHECK(!kMember.IsActive(kMemberUntil));
}

TEST(service, TheAccountOfAnAnswer) {
    const auto read = [](const Json& json) { return ServiceClient::ReadAccount(json.dump()); };
    CHECK(read({{"email", "reader@example.test"}, {"membership", kMemberJson}}) == (ServiceAccountInfo{"reader@example.test", {}, kMember}));
    CHECK(read({{"email", nullptr}, {"identities", {{{"platform", "linuxdo"}, {"label", "neo"}}}}, {"membership", nullptr}})
          == (ServiceAccountInfo{"", {{"linuxdo", "neo"}}}));
    // Neither an address nor a platform: not an account, member or not.
    CHECK(!read({{"email", nullptr}, {"membership", kMemberJson}}));
    CHECK(!read(nullptr));
    const auto choice = [&](const Json& improve) { return read({{"email", "reader@example.test"}, {"improve", improve}})->improvement; };
    CHECK(choice(true) == true);
    CHECK(choice(false) == false);
    CHECK_MSG(!read({{"email", "reader@example.test"}})->improvement, "an older site leaves the field out");
    CHECK_MSG(!choice(nullptr) && !choice("yes"), "what cannot be read is no choice");
}

TEST(service, AllowancePeriodsAreReadAsTheServiceListsThem) {
    using Period = ServiceAiPeriod;
    const auto periods = [](const std::optional<std::vector<ServiceAiWindow>>& windows) {
        std::vector<Period> out;
        for (const auto& window : *windows) out.push_back(window.period);
        return out;
    };
    const auto windows = ReadWindows(kCounted);
    REQUIRE(windows && windows->size() == 3);
    CHECK(periods(windows) == (std::vector{Period::FiveHours, Period::Week, Period::Month}));
    CHECK((*windows)[0] == (ServiceAiWindow{Period::FiveHours, 100, 37, kAsked + 5 * 3600}));
    CHECK((*windows)[2].resets_at == kAsked + 30 * 86'400);
    // Nothing counted yet: the period has no end to name.
    CHECK(ReadWindows({{{"period", "month"}, {"limit", 30}, {"remaining", 30}, {"resetsAt", nullptr}}}) == (std::vector<ServiceAiWindow>{{Period::Month, 30, 30}}));
    // A period of a later service, and an entry that is not whole, are left out; the rest
    // still shows, the shortest first whatever the order.
    const Json year{{"period", "year"}, {"limit", 9}, {"remaining", 9}};
    CHECK(periods(ReadWindows(Json::array({kCounted[2], year, "?", {{"period", "week"}, {"limit", "many"}}, kCounted[0]}))) == (std::vector{Period::FiveHours, Period::Month}));
    CHECK(ReadWindows(Json::array({year})) == std::vector<ServiceAiWindow>());
    // An older service lists none: its two numbers are the day's.
    CHECK(!ReadWindows(nullptr));
    CHECK(ServiceAiAllowance(300, 298).windows == (std::vector<ServiceAiWindow>{{Period::Day, 300, 298}}));
    CHECK(ServiceAiAllowance(9, 9, std::vector<ServiceAiWindow>()).windows.empty());
}

TEST(service, AllowanceTexts) {
    const auto windows = *ReadWindows(kCounted);
    const auto reset = [&](const ServiceAiWindow& window, bool chinese, double now = kAsked) { return texts::AllowanceReset(window, now, chinese, kShanghai); };
    CHECK_EQ(reset(windows[0], true), std::optional<std::string>("19:02 恢复"));
    CHECK_EQ(reset(windows[1], true), std::optional<std::string>("12月30日 14:02 恢复"));
    CHECK_EQ(reset(windows[2], true), std::optional<std::string>("1月22日 14:02 恢复"));
    CHECK_EQ(reset(windows[0], false), std::optional<std::string>("Back at 7:02 PM"));
    CHECK_EQ(reset(windows[1], false), std::optional<std::string>("Back on Dec 30 at 2:02 PM"));
    CHECK_EQ(reset(windows[2], false), std::optional<std::string>("Back on Jan 22 at 2:02 PM"));
    CHECK_EQ(reset(windows[1], true, kAsked + 6 * 86'400), std::optional<std::string>("明天 14:02 恢复"));
    // The end of the site's day is midnight there.
    CHECK_EQ(reset({ServiceAiPeriod::Day, 30, 3, 1'798'041'600.0}, true), std::optional<std::string>("明天 00:00 恢复"));
    // A time that has passed is not shown as one to wait for.
    CHECK(!reset(windows[0], true, kAsked + 5 * 3600));
    // No time given: the day of an older service, or a period that has not begun.
    CHECK_EQ(reset({ServiceAiPeriod::Day, 30, 3}, true), std::optional<std::string>("每天恢复"));
    CHECK(!reset({ServiceAiPeriod::Week, 30, 30}, true));
    CHECK(texts::AllowanceNote(ServiceAiAllowance(100, 37, windows), true).has_value());
    CHECK(!texts::AllowanceNote(ServiceAiAllowance(30, 3), true));
    std::set<std::string> titles;
    for (const auto period : kServiceAiPeriods) titles.insert(texts::AllowanceTitle(period, true));
    CHECK_EQ(titles.size(), 4u);
    CHECK_EQ(texts::AllowanceCount(100, 37, true), "还剩 37 次，共 100 次");
    CHECK_EQ(texts::Moment(4'104'057'600, kAsked, true, kShanghai), "2100年1月20日 00:00");
    CHECK_EQ(texts::Moment(4'104'057'600, kAsked, false, kUtc), "on Jan 19, 2100 at 4:00 PM");
}

TEST(service, EachRefusalSaysWhatRanOut) {
    const ServiceAiAllowance allowance(100, 0, ReadWindows(kCounted));
    const auto say = [&](const char* code, int status = 429, std::optional<ServiceAiAllowance> known = std::nullopt, bool chinese = true) {
        return built_in_ai::Message(ServiceError(status, code, "service words"), known, kAsked, chinese, kShanghai);
    };
    CHECK_EQ(say("ai_five_hour_limit", 429, allowance), "犀术AI 5 小时内的次数已用完，19:02 恢复");
    CHECK_EQ(say("ai_weekly_limit", 429, allowance), "犀术AI 7 天内的次数已用完，12月30日 14:02 恢复");
    CHECK_EQ(say("ai_monthly_limit", 429, allowance), "犀术AI 30 天内的次数已用完，1月22日 14:02 恢复");
    CHECK_EQ(say("ai_monthly_limit", 429, allowance, false), "XSIME AI requests for these 30 days are used up. They are back on Jan 22 at 2:02 PM");
    // Without the time, or with the allowance of another period, it still names what ran out.
    CHECK_EQ(say("ai_daily_limit"), "犀术AI 今天的次数已用完，请明天再试");
    CHECK_EQ(say("ai_weekly_limit", 429, ServiceAiAllowance(30, 0)), "犀术AI 7 天内的次数已用完，请稍后再试");
    // Every refusal of the contract has words of its own or its status's, never the code or the
    // service's text.
    for (const auto& [code, status] : std::vector<std::pair<const char*, int>>{
             {"ai_rate_limited", 429}, {"ai_site_budget", 429}, {"ai_busy", 503}, {"ai_request_too_large", 413}, {"ai_invalid_request", 400}, {"ai_request_rejected", 400},
             {"service_unavailable", 403}, {"ai_sign_in_required", 403}, {"ai_upstream_unreachable", 502}, {"ai_upstream_error", 502}, {"ai_upstream_rejected", 502},
             {"account_token_invalid", 401}, {"signed_out", 401}, {"ai_new_reason", 418}})
        for (const bool chinese : {true, false}) {
            const std::string text = say(code, status, std::nullopt, chinese);
            CHECK_MSG(!text.empty() && text.find(code) == std::string::npos && text.find("service words") == std::string::npos, code);
        }
    // Too fast, and the service's own budget, are not the account's requests running out.
    CHECK(say("ai_rate_limited").find("用完") == std::string::npos);
    CHECK(say("ai_site_budget").find("用完") == std::string::npos);
}

TEST(service, TheModelNoticeIsShownAsTheServiceWordsIt) {
    const auto read = [](const Json& json) { return ServiceClient::ReadModelNotice(json.dump()); };
    CHECK(read({{"model", " 某某大模型 "}, {"filing", "某地-某某-2026"}}) == (ServiceAiModelNotice{"某某大模型", "某地-某某-2026"}));
    CHECK(read({{"model", "某某大模型"}, {"filing", nullptr}}) == ServiceAiModelNotice{"某某大模型"});
    for (const Json& nothing : {Json(nullptr), Json("text"), Json{{"filing", "某地-某某-2026"}}, Json{{"model", " "}}, Json{{"model", nullptr}, {"filing", nullptr}}}) CHECK(!read(nothing));
    // A service that names its model without a number is not given the bundled number.
    CHECK(built_in_ai::ModelNotice(ServiceAiModelNotice{"甲"}) == ServiceAiModelNotice{"甲"});
    const auto bundled = built_in_ai::ModelNotice(std::nullopt);
    // The number is the one of the filed model, not of the algorithm behind it.
    CHECK(bundled.filing.find("网信算备") == std::string::npos && !bundled.name.empty() && !bundled.filing.empty());
    CHECK_EQ(texts::ModelNotice(bundled, true), bundled.name + "，备案号 " + bundled.filing);
    CHECK_EQ(texts::ModelNotice({"甲"}, true), "甲");
    // Both words the labelling rules ask for.
    CHECK(texts::AiGenerated(true).find("AI") != std::string::npos && texts::AiGenerated(true).find("生成") != std::string::npos);
}

TEST(service, ARefusalIsReadFromEitherShape) {
    for (const char* body : {R"({"error":{"code":"ai_weekly_limit","message":"m"}})", R"({"type":"error","error":{"type":"rate_limit_error","code":"ai_weekly_limit","message":"m"}})"})
        CHECK(ServiceError::FromBody(429, body) == ServiceError(429, "ai_weekly_limit", "m"));
    CHECK(ServiceError::FromBody(502, "<html>") == ServiceError(502, "http_502"));
}

/// The user agrees once, where they sign in, so one sentence has to do here. These are the
/// facts it may not lose: who answers, how long the copy for the review stays, and where the
/// notice with the rest of it stands.
TEST(service, TheAccountTextsKeepToTheFacts) {
    const auto has = [](const std::string& text, const char* part) { return text.find(part) != std::string::npos; };
    for (const bool chinese : {true, false}) {
        const char* days = chinese ? "30 天" : "30 days";
        CHECK(has(texts::SignedOutNote(chinese), "xsime.com"));
        CHECK(has(texts::SignedOutNote(chinese), chinese ? "阿里云" : "Alibaba Cloud"));
        CHECK(has(texts::ImproveNote(chinese), days));
        CHECK(has(texts::ConversationsDeleted(chinese).second, days));
        // Not everything goes with the account, and not only the account goes.
        for (const char* part : chinese ? std::vector{"会员", "对话", "同步", "法律要求留存的记录除外"} : std::vector{"membership", "conversations", "synced", "except records the law requires"})
            CHECK_MSG(has(texts::DeleteConsequences(chinese), part), part);
    }
}

TEST(service, MembershipTexts) {
    // It ends as June 30 begins in UTC, so June 29 is the last day it covers there. In
    // Shanghai that moment is 08:00 on June 30.
    CHECK_EQ(texts::MembershipValidity(kMember, true, kUtc), "有效期至 2027年6月29日");
    CHECK_EQ(texts::MembershipValidity(kMember, true, kShanghai), "有效期至 2027年6月30日");
    CHECK_EQ(texts::MembershipValidity(kMember, false, kShanghai), "Until June 30, 2027");
    CHECK_EQ(texts::MembershipValidity({"member"}, true), "长期有效");
    CHECK_EQ(texts::MembershipValidity({"member"}, false), "No end date");
    CHECK(texts::MembershipAiBenefit(kMember, true) && texts::MembershipAiBenefit(kMember, false));
    CHECK(!texts::MembershipAiBenefit(ServiceMembership{"member", {}, {"relay"}}, true));
    CHECK(!texts::MembershipAiBenefit(std::nullopt, true));
    // Nothing here invites anyone to buy or upgrade: a membership is only ever granted.
    for (const bool chinese : {true, false})
        for (const char* word : {"购买", "开通", "升级", "续费", "订阅", "buy", "purchase", "upgrade", "subscribe", "renew"})
            CHECK_MSG((texts::MembershipValidity(kMember, chinese) + *texts::MembershipAiBenefit(kMember, chinese)).find(word) == std::string::npos, word);
}

/// A code without a sentence of its own is shown in brackets. None of these may be.
TEST(service, MessagesCoverTheServiceCodes) {
    for (const char* code : {"network", "invalid_address", "address_needs_https", "bad_response", "sign_in_unavailable", "sign_in_mismatch", "account_client_unknown", "account_grant_invalid", "refresh_busy",
                             "account_rate_limited", "ai_rate_limited", "account_wrong_password", "account_reauth_required", "service_unavailable", "account_token_invalid", "signed_out"})
        for (const bool chinese : {true, false}) CHECK_MSG(texts::Message(ServiceError(400, code), chinese).find((chinese ? "（" : "(") + std::string(code)) == std::string::npos, code);
    CHECK_EQ(texts::Message(ServiceError(500, "new_code"), true), "操作失败（new_code）。");
    CHECK_EQ(texts::Message(ServiceError(500, "new_code"), false), "Something went wrong (new_code).");
    for (const int status : {401, 403, 429, 502, 503}) CHECK(built_in_ai::StatusMessage(status, true).has_value());
    CHECK(!built_in_ai::StatusMessage(400, true));
}

// 犀术AI

namespace {
std::string Events(const std::vector<std::string>& events) {
    std::string out;
    for (const auto& event : events) out += "data: " + event + "\n\n";
    return out;
}
FakeSite::AiAnswer Refusal(int status, const std::string& code) {
    return {status, R"({"type":"error","error":{"type":"rate_limit_error","code":")" + code + R"(","message":"no"}})"};
}
const std::string kText = R"({"type":"content_block_delta","index":0,"delta":{"type":"text_delta","text":"从前"}})";
const std::string kThought = R"({"type":"content_block_delta","index":0,"delta":{"type":"thinking_delta","thinking":"想"}})";
const std::string kEnd = R"({"type":"message_delta","delta":{"stop_reason":"end_turn"}})";
const std::string kStop = R"({"type":"message_stop"})";
const FakeSite::AiAnswer kGood{200, Events({R"({"type":"message_start"})", kThought, kText, kText, kEnd, kStop})};
const AiQuestion kQuestion{"润色", "你好"};
} // namespace

TEST(service, AskingTheAiReplacesATokenOnce) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account();
    setting.SignIn(*account);
    site.PlanAi({Refusal(401, "account_token_invalid"), kGood});
    std::vector<std::pair<std::string, std::string>> shown;
    CHECK_EQ(account->AskAi(kQuestion, [&](const auto& text, const auto& thinking) { shown.emplace_back(text, thinking); }), "从前从前");
    CHECK(shown == (std::vector<std::pair<std::string, std::string>>{{"", "想"}, {"从前", "想"}, {"从前从前", "想"}}));
    CHECK_EQ(site.seen().ai_tokens, (std::vector<std::string>{"rssd_at_1", "rssd_at_2"}));
    CHECK_EQ(site.seen().refresh_calls, 1);
    CHECK(Json::parse(site.seen().ai_bodies[0]) == Json::parse(R"({"model":"xsime-ai","stream":true,"system":"润色","messages":[{"role":"user","content":"你好"}],
        "thinking":{"type":"enabled","budget_tokens":1024}})"));

    // Out of requests: said once, with the reason, and the sign-in stays.
    site.PlanAi({Refusal(429, "ai_monthly_limit"), kGood});
    CHECK_EQ(CODE(account->AskAi(kQuestion, {})), "ai_monthly_limit");
    CHECK_EQ(site.seen().ai_tokens, (std::vector<std::string>{"rssd_at_2"}));
    site.Set([](auto& s) { s.windows = Json::parse(R"([{"period":"month","limit":300,"remaining":0,"resetsAt":"2100-01-22T12:00:00.000Z"}])"); });
    const std::string words = account->Explain(ServiceError(429, "ai_monthly_limit"), true);
    CHECK_MSG(words.rfind("犀术AI 30 天内的次数已用完，2100年1月2", 0) == 0, words);
    CHECK(account->Credentials().has_value());

    // The service has ended the sign-in: nothing more is asked, and the session is cleared.
    site.DeleteOnSite();
    site.PlanAi({Refusal(401, "account_token_invalid"), kGood});
    CHECK_EQ(CODE(account->AskAi(kQuestion, {})), "account_grant_invalid");
    CHECK(!account->Credentials());
    site.PlanAi({kGood});
    CHECK_EQ(CODE(account->AskAi(kQuestion, {})), "signed_out");
    CHECK(site.seen().ai_tokens.empty());
}

/// The safety review can stop an answer that has begun. Whoever asked learns that it was the
/// review, so the part on the screen can go.
TEST(service, AnAnswerTheReviewStopsSaysSo) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    const std::string stopped = R"({"type":"error","error":{"type":"permission_error","code":"ai_content_refused","message":"no"}})";
    const std::string failed = R"({"type":"error","error":{"type":"api_error","message":"回答中断了"}})";
    for (const auto& events : {std::vector{kThought, kText, stopped}, {kThought, stopped}, {stopped}}) {
        setting.site->PlanAi({{200, Events(events)}, kGood});
        CHECK_EQ(CODE(account->AskAi(kQuestion, {})), "ai_content_refused");
        CHECK_EQ_MSG(setting.site->seen().ai_tokens.size(), 1u, "refused text is not sent again");
    }
    // Without a code nothing is known but that the answer is not whole.
    for (const auto& events : {std::vector{kText, failed}, {kText}, {kText, kStop}, {kText, kEnd}, {kEnd, kStop}, {kText, R"({"type":"message_delta","delta":{"stop_reason":"max_tokens"}})", kStop},
                               {kText, "not json"}, {std::string("[]")}}) {
        setting.site->PlanAi({{200, Events(events)}});
        CHECK_EQ_MSG(CODE(account->AskAi(kQuestion, {})), "incomplete", events.back());
    }
    setting.site->PlanAi({{502, "<html>"}});
    CHECK_EQ(CODE(account->AskAi(kQuestion, {})), "http_502");
}

TEST(service, RefusedTextIsWordedAndNotSentAgain) {
    // One sentence, whether the answer had begun or not, and whatever the status.
    for (const int status : {200, 400, 403, 422, 451}) {
        const ServiceError refusal(status, "ai_content_refused", "service words");
        CHECK_EQ(built_in_ai::Message(refusal, std::nullopt, 0, true), "这段内容没有通过审核，请换个说法再试。");
        CHECK_EQ(built_in_ai::Message(refusal, std::nullopt, 0, false), "This text did not pass review. Please rephrase it and try again.");
        CHECK(!refusal.MayBeSpelling());
    }
    // A request the service cannot read is written another way, and that way remembered.
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    setting.site->PlanAi({Refusal(400, "ai_request_rejected"), kGood, kGood});
    CHECK_EQ(CODE(account->AskAi(kQuestion, {})), "accepted");
    CHECK_EQ(CODE(account->AskAi(kQuestion, {})), "accepted");
    const auto bodies = setting.site->seen().ai_bodies;
    REQUIRE(bodies.size() == 3);
    CHECK(Json::parse(bodies[0]).contains("thinking") && !Json::parse(bodies[1]).contains("thinking") && !Json::parse(bodies[2]).contains("thinking"));
    setting.site->PlanAi({Refusal(422, "ai_request_rejected"), kGood});
    CHECK_EQ(CODE(account->AskAi(kQuestion, {})), "ai_request_rejected");
    setting.site->PlanAi({Refusal(400, "ai_content_refused"), kGood});
    CHECK_EQ(CODE(account->AskAi({"润色", "你好", AiThinking::High}, {})), "ai_content_refused");
    CHECK_EQ(setting.site->seen().ai_tokens.size(), 1u);
}

TEST(service, AnAnswerCanBeCalledOff) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    setting.site->PlanAi({kGood});
    CancelSource source;
    int heard = 0;
    CHECK_EQ(CODE(account->AskAi(kQuestion,
                                 [&](const auto&, const auto&) {
                                     ++heard;
                                     source.Cancel();
                                 },
                                 source.token())),
             "cancelled");
    CHECK_EQ(heard, 1);
}

TEST(service, AnswersAreReadWhateverTheWayTheyArrive) {
    const auto read = [](const std::string& stream, std::size_t piece) {
        AiAnswerDecoder decoder;
        for (std::size_t start = 0; start < stream.size(); start += piece) decoder.Append(std::string_view(stream).substr(start, piece));
        const std::string text = decoder.Complete();
        return std::pair(text, decoder.thinking());
    };
    for (const std::size_t piece : {1, 2, 3, 1000}) {
        CHECK(read(kGood.body, piece) == std::pair(std::string("从前从前"), std::string("想")));
        // Lines that end as on Windows, comments, and an end without an empty line.
        CHECK(read(": hello\r\nevent: x\r\ndata: " + kText + "\r\n\r\ndata: " + kEnd + "\r\n\r\ndata: " + kStop, piece).first == "从前");
        const auto thought = [](const char* text) { return R"({"type":"content_block_delta","delta":{"type":"text_delta","text":")" + std::string(text) + "\"}}"; };
        CHECK(read(Events({thought("\\n　<think>想"), thought("一想</think>\\n\\n好"), thought("的"), kEnd, kStop}), piece) == std::pair(std::string("好的"), std::string("想一想")));
    }
    AiAnswerDecoder broken;
    CHECK_EQ(CODE(broken.Append("data: \xff\n")), "incomplete");
    AiAnswerDecoder endless;
    CHECK_EQ(CODE(endless.Append(std::string(1024 * 1024 + 1, 'a'))), "too_large");
    CHECK_EQ(CODE(AiRequestBody({"", std::string(64 * 1024 + 1, 'a')}, "{}")), "too_large");
}

TEST(service, AChatQuestionBecomesMessages) {
    const std::string chat = R"({"model":"other","temperature":0.5,"n":3,"stop":"x","thinking":{"type":"disabled"},"messages":[{"role":"system","content":"a"},{"role":"system","content":"b"},
        {"role":"user","content":[{"type":"text","text":"看"},{"type":"image_url","image_url":{"url":"data:image/png;base64,AAAA"}},{"type":"image_url","image_url":{"url":"https://a.test/b.png"}},
        {"type":"file"}]},{"role":"assistant","content":"好"},{"role":"tool","content":"no"}]})";
    const Json messages = Json::parse(R"([{"role":"user","content":[{"type":"text","text":"看"},
        {"type":"image","source":{"type":"base64","media_type":"image/png","data":"AAAA"}},{"type":"image","source":{"type":"url","url":"https://a.test/b.png"}}]},{"role":"assistant","content":"好"}])");
    CHECK(Json::parse(AiMessagesBody(chat))
          == (Json{{"model", "other"}, {"temperature", 0.5}, {"stop_sequences", {"x"}}, {"thinking", {{"type", "disabled"}}}, {"system", "a\n\nb"}, {"messages", messages}}));
    AiQuestion question;
    question.chat = chat;
    const Json body = Json::parse(AiRequestBody(question, AiThinkingSpellings(AiThinking::High)[0]));
    CHECK_MSG(body.at("model") == "xsime-ai" && body.at("stream") == true && body.at("messages") == messages, "the service chooses the model");
    CHECK_MSG(body.at("thinking").at("type") == "disabled", "what the caller says of thinking stands");
}

// The account

TEST(account, SignInStoresTheSession) {
    Setting setting;
    const auto account = setting.Account();
    CHECK(!account->Credentials());
    const auto saved = setting.SignIn(*account);
    CHECK(saved == (ServiceCredentials{"https://svc.test", "reader@example.test", "rssd_at_1", setting.clock.now() + 3600, "rssd_rt_1", {}, {}, {}}));
    CHECK(account->Credentials() == saved);
    CHECK_EQ(setting.site->seen().device_names, std::vector<std::string>{"Test PC"});
    CHECK_EQ(setting.site->seen().refresh_calls, 0);
}

TEST(account, ACodeWorksOnceAndOnlyForItsRequest) {
    Setting setting;
    const auto account = setting.Account();
    const auto request = account->BeginSignIn("https://svc.test");
    const std::string callback = setting.site->Agree(request.url);
    // Another sign-in's answer, or one with a changed state, is refused before any call.
    const auto other = account->BeginSignIn("https://svc.test");
    CHECK_EQ(CODE(account->CompleteSignIn(other, callback, "")), "sign_in_mismatch");
    // The right answer with the wrong verifier spends the code and stores nothing.
    auto forged = request;
    forged.code_verifier = std::string(43, 'x');
    CHECK_EQ(CODE(account->CompleteSignIn(forged, callback, "")), "account_grant_invalid");
    CHECK_EQ(CODE(account->CompleteSignIn(request, callback, "")), "account_grant_invalid");
    CHECK(!account->Credentials());
    // Refusing on the page reaches the caller as a cancellation.
    CHECK_EQ(CODE(account->CompleteSignIn(request, "xsime://sign-in?error=access_denied&state=" + request.state, "")), "sign_in_cancelled");
    CHECK(setting.site->seen().device_names.empty());
}

TEST(account, RefreshOnExpiryAndOnRejection) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    CHECK(account->AiStatus().allowance == ServiceAiAllowance(300, 298));
    CHECK_EQ(setting.site->seen().refresh_calls, 0);
    // About to expire: refreshed before the call.
    setting.clock.Advance(3590);
    CHECK(account->AiStatus().offer.has_value());
    CHECK_EQ(setting.site->seen().refresh_calls, 1);
    CHECK_EQ(account->Credentials()->refresh_token, "rssd_rt_2");
    CHECK_EQ(account->Credentials()->access_expires_at, setting.clock.now() + 3600);
    // Still fresh by the clock, but the service no longer takes the access token: one
    // refresh and one more try. Here the refresh token went stale with it, so the
    // sign-in is over and the stored session is cleared.
    setting.site->ExpireAccessToken();
    CHECK_EQ(CODE(account->AiStatus()), "account_grant_invalid");
    CHECK(!account->Credentials());
    CHECK_EQ(CODE(account->AccessToken()), "signed_out");
}

TEST(account, AReplayedRefreshTokenEndsTheSession) {
    Setting setting;
    const auto account = setting.Account();
    const auto first = setting.SignIn(*account);
    setting.clock.Advance(3590);
    (void)account->AiStatus();
    CHECK_EQ(setting.site->seen().refresh_calls, 1);
    // The new pair is in use. An old copy of the session is put back, as a restored backup would do.
    setting.store->Write(ServiceAccount::kCredentialsKey, first.Encode());
    try {
        (void)account->AccessToken();
        CHECK_MSG(false, "a spent refresh token was accepted");
    } catch (const ServiceError& error) {
        CHECK(error.IsUnauthorized() && error.code == "account_grant_invalid");
    }
    CHECK(!account->Credentials());
}

TEST(account, TroubleAtTheServiceKeepsTheSession) {
    Setting setting;
    const auto account = setting.Account();
    const auto saved = setting.SignIn(*account);
    setting.clock.Advance(3590);
    for (const int status : {429, 502, 503}) {
        setting.site->Set([&](auto& s) { s.failing = status; });
        CHECK_EQ(CODE(account->AccessToken()), status == 429 ? "account_rate_limited" : "upstream_unavailable");
        CHECK_MSG(account->Credentials() == saved, "trouble must not sign the user out");
    }
    setting.site->Set([](auto& s) { s.failing = 0, s.offline = true; });
    CHECK_EQ(CODE(account->AccessToken()), "network");
    CHECK(account->Credentials() == saved);
    setting.site->Set([](auto& s) { s.offline = false; });
    CHECK_EQ(account->AccessToken().first, "rssd_at_2");
}

TEST(account, AdoptsTokensRefreshedByAnotherProcess) {
    Setting setting;
    const auto app = setting.Account(), keyboard = setting.Account();
    setting.SignIn(*app);
    (void)keyboard->Credentials();
    setting.clock.Advance(3590);
    (void)app->AiStatus();
    (void)keyboard->AiStatus();
    CHECK_EQ_MSG(setting.site->seen().refresh_calls, 1, "the second process must not refresh again");
    // Signed out in one process: the other does not bring the session back.
    app->SignOut();
    CHECK_EQ(CODE(keyboard->AccessToken()), "signed_out");
}

TEST(account, CallersInOneProcessShareARefresh) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    setting.clock.Advance(3590);
    setting.site->Set([](auto& s) { s.refresh_delay = 0.2; });
    auto first = InBackground([&] { return account->AccessToken().first; });
    auto second = InBackground([&] { return account->AccessToken().first; });
    CHECK_EQ(first.get(), "rssd_at_2");
    CHECK_EQ(second.get(), "rssd_at_2");
    CHECK_EQ(setting.site->seen().refresh_calls, 1);
}

/// Two processes whose tokens expire together must not both present the refresh token:
/// the service would end the session. The lock file makes the second wait and adopt.
TEST(account, RefreshLockSerializesProcesses) {
    Setting setting;
    const TemporaryFolder folder;
    const auto app = setting.Account(folder / "lock"), keyboard = setting.Account(folder / "lock");
    setting.SignIn(*app);
    setting.clock.Advance(3590);
    setting.site->Set([](auto& s) { s.refresh_delay = 0.3; });
    auto first = InBackground([&] { return app->AccessToken().first; });
    auto second = InBackground([&] { return keyboard->AccessToken().first; });
    CHECK_EQ(first.get(), "rssd_at_2");
    CHECK_EQ(second.get(), "rssd_at_2");
    CHECK_EQ(setting.site->seen().refresh_calls, 1);
    CHECK_EQ(app->Credentials()->refresh_token, "rssd_rt_2");
}

/// The other process takes longer over its answer than this one waits. Going ahead without the
/// lock would show the service the same refresh token twice, and the sign-in would be over.
TEST(account, WaitingTooLongForAnotherProcessKeepsTheSession) {
    Setting setting;
    const TemporaryFolder folder;
    Gate asked, answer;
    const auto app = setting.Account(folder / "lock"), keyboard = setting.Account(folder / "lock", 0.3);
    const auto saved = setting.SignIn(*app);
    setting.clock.Advance(3590);
    setting.site->Set([&](auto& s) {
        s.while_answering = [&](int refresh, const CancelToken&) {
            if (refresh != 1) return;
            asked.Open();
            answer.Wait();
        };
    });
    auto first = InBackground([&] { return app->AccessToken().first; });
    asked.Wait();
    CHECK_EQ(CODE(keyboard->AccessToken()), "refresh_busy");
    CHECK_EQ(CODE(keyboard->AiStatus()), "refresh_busy");
    CHECK_EQ_MSG(setting.site->seen().refresh_calls, 1, "one refresh token must not be shown twice");
    CHECK(keyboard->Credentials() == saved);
    CHECK(!ServiceError::RefreshBusy().IsUnauthorized() && !ServiceError::RefreshBusy().EndsSession());
    answer.Open();
    CHECK_EQ(first.get(), "rssd_at_2");
    // Its turn comes, and the new pair is there.
    CHECK_EQ(keyboard->AccessToken().first, "rssd_at_2");
    CHECK_EQ(setting.site->seen().refresh_calls, 1);
}

/// The other process has stored its answer but not let go of the lock yet.
TEST(account, TokensStoredDuringTheWaitAreTaken) {
    Setting setting;
    const TemporaryFolder folder;
    const auto keyboard = setting.Account(folder / "lock", 0.5);
    auto saved = setting.SignIn(*keyboard);
    setting.clock.Advance(3590);
    FileLock held(folder / "lock");
    REQUIRE(held.TryLock());
    auto token = InBackground([&] { return keyboard->AccessToken().first; });
    Sleep(0.2);
    saved.access_token = "rssd_at_other";
    saved.refresh_token = "rssd_rt_other";
    saved.access_expires_at = setting.clock.now() + 3600;
    setting.store->Write(ServiceAccount::kCredentialsKey, saved.Encode());
    CHECK_EQ(token.get(), "rssd_at_other");
    CHECK_EQ(setting.site->seen().refresh_calls, 0);
}

/// What the service says of the account is written only in turn. Written at any other time it
/// could put tokens back that the other process has just replaced.
TEST(account, TheAccountIsWrittenOnlyInTurn) {
    Setting setting;
    const TemporaryFolder folder;
    const auto account = setting.Account(folder / "lock", 0.2);
    const auto saved = setting.SignIn(*account);
    setting.site->Set([](auto& s) { s.membership = kMemberJson; });
    {
        FileLock held(folder / "lock");
        REQUIRE(held.TryLock());
        CHECK(account->RefreshAccount() == saved);
        CHECK(account->Credentials() == saved);
    }
    const auto known = account->RefreshAccount();
    CHECK(known.membership == kMember);
    CHECK(account->Credentials() == known);

    // A lock file that cannot be opened is no turn either. Tokens are still traded, because
    // there would be no signed-in use at all otherwise.
    Setting other;
    const auto unguarded = other.Account(folder.path() / "lock" / "nowhere");
    other.site->Set([](auto& s) { s.membership = nullptr; });
    other.SignIn(*unguarded);
    other.site->Set([](auto& s) { s.membership = kMemberJson; });
    CHECK(!unguarded->RefreshAccount().membership);
    other.clock.Advance(3590);
    CHECK_EQ(unguarded->AccessToken().first, "rssd_at_2");
    CHECK_EQ(other.site->seen().refresh_calls, 1);
}

/// The service gave new tokens and the answer never came. The old refresh token is good until
/// the new pair is used, so asking again goes on with the sign-in.
TEST(account, ALostAnswerIsAskedForAgain) {
    Setting setting;
    const auto account = setting.Account();
    const auto saved = setting.SignIn(*account);
    setting.clock.Advance(3590);
    setting.site->Set([](auto& s) {
        s.while_answering = [](int refresh, const CancelToken&) {
            if (refresh == 1) throw NetworkError("lost");
        };
    });
    CHECK_EQ(CODE(account->AccessToken()), "network");
    CHECK(account->Credentials() == saved);
    CHECK(account->AiStatus().offer.has_value());
    CHECK_EQ(setting.site->seen().refresh_calls, 2);
    CHECK_EQ(account->Credentials()->refresh_token, "rssd_rt_3");
}

/// Signed out in the app while the keyboard's new tokens are on their way: they are not stored.
TEST(account, TokensThatComeAfterSigningOutAreDropped) {
    Setting setting;
    Gate asked, answer;
    const auto app = setting.Account(), keyboard = setting.Account();
    setting.SignIn(*app);
    setting.clock.Advance(3590);
    setting.site->Set([&](auto& s) {
        s.while_answering = [&](int, const CancelToken&) {
            asked.Open();
            answer.Wait();
        };
    });
    auto refresh = InBackground([&] { return CODE(keyboard->AccessToken()); });
    asked.Wait();
    app->SignOut();
    answer.Open();
    CHECK_EQ(refresh.get(), "signed_out");
    CHECK(!keyboard->Credentials());
}

/// The program ends while the answer is on its way: the request is dropped at once, the lock is
/// let go of and the sign-in stays for the next start.
TEST(account, ClosingKeepsTheSession) {
    Setting setting;
    const TemporaryFolder folder;
    Gate asked;
    auto account = setting.Account(folder / "lock");
    const auto saved = setting.SignIn(*account);
    setting.clock.Advance(3590);
    setting.site->Set([&](auto& s) {
        s.while_answering = [&](int refresh, const CancelToken& cancel) {
            if (refresh != 1) return;
            asked.Open();
            if (!cancel.Sleep(60)) throw CancelledError();
        };
    });
    auto refresh = InBackground([&] { return CODE(account->AccessToken()); });
    asked.Wait();
    account->Close();
    CHECK_EQ(refresh.get(), "refresh_busy");
    CHECK(account->Credentials() == saved);
    CHECK(FileLock(folder / "lock").TryLock());
    // Nothing is asked once there is no time to store the answer.
    CHECK_EQ(CODE(account->AccessToken()), "refresh_busy");
    CHECK_EQ(setting.site->seen().refresh_calls, 1);
    account = setting.Account(folder / "lock");
    CHECK_EQ(account->AccessToken().first, "rssd_at_3");
}

/// Whoever is in a call when the account is closed is out of it afterwards: a program may take
/// everything down then.
TEST(account, ClosingWaitsForWhoeverIsInside) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    setting.site->PlanAi({{200, "event: content_block_delta\ndata: {\"type\":\"content_block_delta\",\"delta\":{\"type\":\"text_delta\",\"text\":\"好\"}}\n\n"}});
    Gate answering;
    std::atomic<bool> is_inside{false};
    auto asking = InBackground([&] {
        return CODE(account->AskAi({"译", "good"}, [&](const std::string&, const std::string&) {
            is_inside = true;
            answering.Open();
            Sleep(0.3);
            is_inside = false;
        }));
    });
    answering.Wait();
    account->Close();
    CHECK(!is_inside);
    CHECK(asking.get() != "accepted");
}

/// A keyring that is locked, or a question for its password that the user closed.
TEST(account, AStoreThatDoesNotOpenIsNotASignOut) {
    Setting setting;
    const auto account = setting.Account();
    const auto saved = setting.SignIn(*account);
    setting.store->is_closed = true;
    CHECK_EQ(CODE(account->Stored()), "system");
    CHECK_EQ(CODE(account->AccessToken()), "system");
    CHECK_EQ(CODE(account->AiStatus()), "system");
    CHECK_EQ(CODE(account->RefreshAccount()), "system");
    CHECK_EQ(CODE(account->CheckSession()), "system");
    CHECK_EQ(CODE(account->SignOut()), "system");
    CHECK_MSG(setting.site->seen().revoked.empty(), "still signed in here, so at the service as well");
    setting.store->is_closed = false;
    CHECK(account->Credentials() == saved);
    CHECK_EQ(CODE(account->AccessToken()), "accepted");
    // It can be read, but does not let go of the sign-in.
    setting.store->deleting_fails = 1;
    CHECK_EQ(CODE(account->SignOut()), "system");
    CHECK(account->Credentials().has_value());
    setting.store->deleting_fails = 0;
    CHECK_EQ(CODE(account->SignOut()), "accepted");
    CHECK(!account->Credentials());
}

/// Removed from the account on another device. The keyboard is the first to be told, and the app
/// says why on the account page until there is a new sign-in.
TEST(account, ARemovedDeviceIsToldWhy) {
    Setting setting;
    const auto app = setting.Account(), keyboard = setting.Account();
    setting.SignIn(*app);
    setting.site->RemoveDevice();
    try {
        (void)keyboard->AiStatus();
        CHECK_MSG(false, "a removed device was served");
    } catch (const ServiceError& error) {
        CHECK(error == ServiceError(401, "account_grant_invalid", "account_grant_invalid", "device_removed"));
        CHECK_EQ(built_in_ai::Message(error, std::nullopt, 0, true), "这台设备已从账号里移除，请在 App 里重新登录");
    }
    auto model = setting.Model(app);
    model.Load();
    CHECK(model.state().phase == Phase::SignedOut && model.state().loaded);
    REQUIRE(model.state().error);
    CHECK_EQ(texts::Message(*model.state().error, true), "这台设备已从账号里移除，请重新登录。");
    model.SignIn(setting.Browser());
    CHECK(model.state().phase == Phase::SignedIn && !model.state().error);
    CHECK(!app->Ending());
    // Any other end gives no reason. Signing out leaves nothing to explain.
    setting.site->ExpireAccessToken();
    model.Refresh();
    CHECK(model.state().phase == Phase::SignedOut);
    REQUIRE(model.state().error);
    CHECK(model.state().error->code == "account_grant_invalid" && !model.state().error->IsDeviceRemoved());
    CHECK_EQ(app->Ending()->code, "account_grant_invalid");
    model.SignOut();
    CHECK(!app->Ending());
}

TEST(account, AiStatusFollowsTheService) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    CHECK_EQ(account->AiStatus().offer, std::optional<std::string>("https://svc.test/api/ai/v1"));
    // A site that no longer lists its models still offers its AI; switched off, it does not,
    // and the session stays.
    setting.site->Set([](auto& s) { s.models.clear(); });
    CHECK(account->AiStatus().offer.has_value());
    setting.site->Set([](auto& s) { s.ai_off = true; });
    CHECK(!account->AiStatus().offer);
    CHECK(account->Credentials().has_value());
}

TEST(account, AiStatusCarriesThePeriodsAndTheModelNotice) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    setting.site->Set([](auto& s) {
        s.limit = 100, s.remaining = 0;
        s.windows = Json::parse(R"([{"period":"fiveHours","limit":100,"remaining":0,"resetsAt":"2026-12-23T11:02:10.000Z"},
            {"period":"month","limit":3000,"remaining":2640,"resetsAt":"2027-01-22T06:02:10.000Z"}])");
        s.model_notice = {{"model", "某某大模型"}, {"filing", "某地-某某-2026"}};
    });
    auto status = account->AiStatus();
    CHECK_MSG(status.offer, "used up for now is not the same as not offered");
    CHECK_EQ(status.allowance->windows.size(), 2u);
    CHECK_EQ(status.allowance->remaining, 0);
    CHECK(status.model == (ServiceAiModelNotice{"某某大模型", "某地-某某-2026"}));
    CHECK(status.allowance->WindowFor(ServiceError(429, "ai_five_hour_limit"))->period == ServiceAiPeriod::FiveHours);
    CHECK(status.allowance->WindowFor(ServiceError(429, "ai_rate_limited")) == nullptr);
    // Allowed nothing at all: there is no AI for this account, and the numbers stay so the
    // account page can say why.
    setting.site->Set([](auto& s) {
        s.limit = 0;
        s.windows = Json::parse(R"([{"period":"month","limit":0,"remaining":0,"resetsAt":null}])");
    });
    status = account->AiStatus();
    CHECK(!status.offer);
    CHECK_EQ(status.allowance->limit, 0);
}

/// Taking the agreement back deletes what the service kept, whatever is left of the requests.
TEST(account, KeptConversationsAreDeletedOnRequest) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    setting.site->Set([](auto& s) { s.limit = 0, s.remaining = 0; });
    setting.site->ExpireAccessToken();
    CHECK_EQ(CODE(account->ForgetConversations()), "account_grant_invalid");
    CHECK_EQ(setting.site->seen().forgotten, 0);
    setting.SignIn(*account);
    account->ForgetConversations();
    CHECK_EQ(setting.site->seen().forgotten, 1);
    auto model = setting.Model(account);
    model.Load();
    CHECK(model.ForgetConversations());
    CHECK(!model.state().error);
    CHECK_EQ(setting.site->seen().forgotten, 2);
    // Not done is not said to be done, and the sign-in stands.
    setting.site->Set([](auto& s) { s.offline = true; });
    CHECK(!model.ForgetConversations());
    CHECK(model.state().error->code == "network" && model.state().phase == Phase::SignedIn);
    CHECK_EQ(setting.site->seen().forgotten, 2);
}

/// The choice is the account's: made on one device, it holds on all of them.
TEST(account, TheChoiceToImproveFollowsTheAccount) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account();
    site.Set([](auto& s) { s.improve = true; });
    const auto saved = setting.SignIn(*account);
    CHECK_MSG(saved.improvement == true, "on until its owner says no");
    // The service is told which words the user was shown, and deletes what it kept for this.
    account->SetImprovement(false);
    CHECK(site.seen().improve_asked == (std::vector<std::pair<bool, std::string>>{{false, built_in_ai::kImproveNotice}}));
    CHECK_EQ(site.seen().forgotten, 1);
    CHECK(account->Credentials()->improvement == false);
    CHECK_EQ(account->Credentials()->refresh_token, saved.refresh_token);
    // Turned on again on another device: the next look shows it.
    site.Set([](auto& s) { s.improve = true; });
    CHECK(account->RefreshAccount().improvement == true);
    CHECK_EQ(site.seen().refresh_calls, 0);
    // A token answer that says nothing of it changes nothing. A site that no longer offers the
    // choice says so by leaving it out where it describes the account.
    site.Set([](auto& s) { s.tokens_leave_improve_out = true; });
    setting.clock.Advance(3590);
    (void)account->AccessToken();
    CHECK_EQ(site.seen().refresh_calls, 1);
    CHECK(account->Credentials()->improvement == true);
    site.Set([](auto& s) { s.improve.reset(); });
    CHECK(!account->RefreshAccount().improvement);
    CHECK_EQ(CODE(account->SetImprovement(false)), "not_found");
    // Another account starts with its own choice.
    site.Set([](auto& s) { s.improve = false, s.tokens_leave_improve_out = false; });
    CHECK(setting.SignIn(*account).improvement == false);
}

/// The page asks how the account is while the user turns the switch: what the service said a
/// moment before does not turn it back.
TEST(account, AnOlderAnswerDoesNotUndoTheChoice) {
    Setting setting;
    const auto account = setting.Account();
    setting.site->Set([](auto& s) { s.improve = true; });
    setting.SignIn(*account);
    setting.site->Set([&](auto& s) {
        s.membership = kMemberJson;
        s.while_me_travels = [&] { account->SetImprovement(false); };
    });
    const auto known = account->RefreshAccount();
    CHECK_EQ(setting.site->seen().improve_asked.size(), 1u);
    CHECK(known.improvement == false);
    CHECK_MSG(known.membership == kMember, "the rest of the answer counts");
    CHECK(account->Credentials() == known);
}

TEST(account, SignOutRevokesAndClearsEvenOffline) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    account->SignOut();
    CHECK_EQ(setting.site->seen().revoked, std::vector<std::string>{"rssd_rt_1"});
    CHECK(!account->Credentials());
    setting.SignIn(*account);
    setting.site->Set([](auto& s) { s.offline = true; });
    account->SignOut();
    CHECK(!account->Credentials());
}

TEST(account, TheMembershipFollowsTheService) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account();
    CHECK_EQ(CODE(account->RefreshAccount()), "signed_out");
    site.Set([](auto& s) { s.membership = kMemberJson; });
    const auto saved = setting.SignIn(*account);
    CHECK(saved.membership == kMember);
    // Asking again changes nothing and trades no tokens.
    CHECK(account->RefreshAccount() == saved);
    CHECK_EQ(site.seen().me_calls, 1);
    // The owner takes the end away, then ends the membership. Each shows at the next look,
    // and the tokens stay as they were.
    site.Set([](auto& s) { s.membership = {{"plan", "member"}, {"until", nullptr}, {"entitlements", {"ai"}}}; });
    CHECK(account->RefreshAccount().membership == (ServiceMembership{"member", {}, {"ai"}}));
    site.Set([](auto& s) { s.membership = nullptr; });
    auto known = account->RefreshAccount();
    CHECK(!known.membership);
    CHECK(known.access_token == saved.access_token && known.refresh_token == saved.refresh_token && known.access_expires_at == saved.access_expires_at);
    CHECK(account->Credentials() == known);
    CHECK_EQ(site.seen().refresh_calls, 0);
    // A refresh's answer carries it too.
    site.Set([](auto& s) { s.membership = kMemberJson; });
    setting.clock.Advance(3590);
    known = account->RefreshAccount();
    CHECK_EQ(site.seen().refresh_calls, 1);
    CHECK(known.membership == kMember && known.access_token == site.access());
    CHECK(account->Credentials() == known);
}

TEST(account, AnAddressAddedOnTheSiteShowsAtTheNextLook) {
    Setting setting;
    const auto account = setting.Account();
    setting.site->Set([](auto& s) { s.passwordless = true; });
    const auto saved = setting.SignIn(*account);
    CHECK(!saved.HasPassword());
    // On the site's page the account's owner adds an address and a password.
    setting.site->Set([](auto& s) { s.passwordless = false; });
    const auto known = account->RefreshAccount();
    CHECK(known.email == "reader@example.test" && known.HasPassword() && known.refresh_token == saved.refresh_token);
}

TEST(account, ASiteWithoutTheRouteKeepsWhatTheTokensSaid) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account();
    site.Set([](auto& s) { s.membership = kMemberJson; });
    const auto saved = setting.SignIn(*account);
    // The site's proxy does not pass the route on; the answer has another shape; the
    // service is in trouble. None is an error, and what is known stays.
    site.Set([](auto& s) { s.membership = nullptr, s.without_me = true; });
    CHECK(account->RefreshAccount() == saved);
    site.Set([](auto& s) { s.without_me = false, s.me_answer = {{"account", {{"email", nullptr}}}}; });
    CHECK(account->RefreshAccount() == saved);
    site.Set([](auto& s) { s.me_answer = nullptr, s.failing = 503; });
    CHECK(account->RefreshAccount() == saved);
    site.Set([](auto& s) { s.failing = 0; });
    CHECK_EQ_MSG(site.seen().me_calls, 2, "a failing service does not get as far as the route");
    // No network is reported, and nothing changes.
    site.Set([](auto& s) { s.offline = true; });
    CHECK_EQ(CODE(account->RefreshAccount()), "network");
    site.Set([](auto& s) { s.offline = false; });
    CHECK(account->Credentials() == saved);
    // A sign-in the service has ended is an error, and the session goes.
    site.ExpireAccessToken();
    CHECK_EQ(CODE(account->RefreshAccount()), "account_grant_invalid");
    CHECK(!account->Credentials());
}

/// The keyboard trades tokens while the app is asking about the account. What the app
/// then stores must carry the keyboard's tokens, not the ones it started with.
TEST(account, AnAccountRefreshKeepsTokensTradedMeanwhile) {
    Setting setting;
    const TemporaryFolder folder;
    const auto app = setting.Account(folder / "lock"), keyboard = setting.Account(folder / "lock");
    const auto first = setting.SignIn(*app);
    Gate asked, answer;
    std::atomic<int> times{0};
    setting.site->Set([&](auto& s) {
        s.before_me = [&] {
            if (times++ != 0) return;
            asked.Open();
            answer.Wait();
        };
    });
    auto look = InBackground([&] { return app->RefreshAccount(); });
    asked.Wait();
    keyboard->CheckSession();
    // Granted after the keyboard's refresh, so only `me` can tell the app.
    setting.site->Set([](auto& s) { s.membership = kMemberJson; });
    answer.Open();
    const auto known = look.get();
    CHECK(known.membership == kMember);
    CHECK(known.refresh_token != first.refresh_token);
    CHECK(known.refresh_token == setting.site->refresh() && known.access_token == setting.site->access());
    CHECK(keyboard->Credentials() == known);
    CHECK_EQ(setting.site->seen().refresh_calls, 1);
}

TEST(account, DeletingTheAccountNeedsThePasswordAndEndsTheSession) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account();
    CHECK_EQ(CODE(account->DeleteAccount(site.password)), "signed_out");
    setting.SignIn(*account);
    // A wrong password, or no network, leaves the account and this sign-in as they were.
    CHECK_EQ(CODE(account->DeleteAccount("wrong")), "account_wrong_password");
    site.Set([](auto& s) { s.offline = true; });
    CHECK_EQ(CODE(account->DeleteAccount(site.password)), "network");
    site.Set([](auto& s) { s.offline = false; });
    CHECK(account->Credentials() && !site.seen().deleted);
    // An access token about to expire is refreshed first.
    setting.clock.Advance(3590);
    account->DeleteAccount(site.password);
    CHECK(site.seen().deleted);
    CHECK_EQ(site.seen().refresh_calls, 1);
    CHECK(!account->Credentials());
    CHECK_MSG(site.seen().revoked.empty(), "nothing left to revoke");
}

/// Whatever was stored reads the same afterwards, and an entry without the later fields still reads.
TEST(account, StoredSessionsRead) {
    const auto old = ServiceCredentials::Decode(R"({"address":"https://svc.test","email":"reader@example.test","accessToken":"a","accessExpiresAt":0,"refreshToken":"r"})");
    REQUIRE(old);
    CHECK(old->identities.empty() && !old->membership && !old->improvement && old->HasPassword());
    CHECK_EQ(old->DisplayName(), "reader@example.test");
    auto granted = *old;
    granted.membership = kMember;
    granted.improvement = false;
    granted.identities = {{"linuxdo", "neo"}, {"apple", ""}};
    granted.access_expires_at = 1'800'000'000.123;
    CHECK(ServiceCredentials::Decode(granted.Encode()) == granted);
    granted.membership->until.reset();
    CHECK(ServiceCredentials::Decode(granted.Encode()) == granted);
    granted.email.clear();
    CHECK_EQ(granted.DisplayName(), "LINUX DO · neo");
    granted.identities.erase(granted.identities.begin());
    CHECK_EQ(granted.DisplayName(), "Apple");
    for (const char* bad : {"", "{}", "[1]", R"({"address":1})"}) CHECK(!ServiceCredentials::Decode(bad));
}

// The account page

/// The setting 服务器地址: whoever is signed in leaves the old service first, and nothing changes
/// for an address that cannot be used.
TEST(model, ChangingTheServerSignsOutFirst) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account();
    setting.SignIn(*account);
    int leaves = 0;
    std::vector<std::optional<std::string>> saved;
    const ServiceAccountModel::Listener listener{{}, [&] { ++leaves; }, [&](const std::optional<std::string>& address) { saved.push_back(address); }};
    auto model = setting.Model(account, listener);
    model.Load();
    CHECK(model.IsOfficial() && model.state().address == "https://svc.test");

    for (const char* bad : {"http://svc.example", "https://svc.example/path", "ftp://svc.example"}) {
        CHECK_MSG(!model.UseServer(bad), bad);
        CHECK_EQ_MSG(model.state().error->code, "invalid_address", bad);
    }
    CHECK(model.state().phase == Phase::SignedIn && model.state().address == "https://svc.test" && saved.empty() && leaves == 0);

    // The same service, however it is written, changes nothing.
    CHECK(model.UseServer(" HTTPS://SVC.TEST/ "));
    CHECK(!model.state().error && model.state().phase == Phase::SignedIn && saved.empty());

    // A line end counts as space, alone or around an address.
    CHECK(model.UseServer("\r\n https://svc.test \r\n"));
    CHECK(!model.state().error && model.state().phase == Phase::SignedIn && saved.empty());
    {
        // A platform that reaches other machines by HTTPS only says so, and nothing changes.
        ServiceAccountModel strict(account, "https://svc.test", "", {}, [&] { return setting.clock.now(); }, "https://svc.test", service_address::PlainHttp::kNever);
        strict.Load();
        for (const char* needs_https : {"http://192.168.1.20:8080/", "http://nas.local", "http://127.0.0.1:8080"}) {
            CHECK_MSG(!strict.UseServer(needs_https), needs_https);
            CHECK_EQ_MSG(strict.state().error->code, "address_needs_https", needs_https);
        }
        CHECK(strict.state().phase == Phase::SignedIn && strict.state().address == "https://svc.test");
    }

    CHECK(model.UseServer("http://192.168.1.20:8080/"));
    CHECK(model.state().phase == Phase::SignedOut && model.state().loaded && !model.state().busy);
    CHECK_EQ(model.state().address, "http://192.168.1.20:8080");
    CHECK(!model.IsOfficial());
    REQUIRE(saved.size() == 1);
    CHECK(saved[0] == std::optional<std::string>("http://192.168.1.20:8080"));
    CHECK_EQ(leaves, 1);
    CHECK_EQ(site.seen().revoked.size(), std::size_t{1}); // told at the service it was signed in at
    CHECK(!account->Stored());

    // On a server of the user's own nobody is called a member, whatever it answers.
    site.Set([](auto& s) { s.membership = kMemberJson, s.improve = true; });
    model.SignIn([&](const std::string& page) {
        CHECK(page.rfind("http://192.168.1.20:8080/account/authorize/?", 0) == 0);
        return site.Agree(page);
    });
    CHECK(model.state().phase == Phase::SignedIn);
    CHECK_EQ(model.state().credentials->address, "http://192.168.1.20:8080");
    CHECK(model.state().credentials->membership.has_value());
    CHECK(!model.Membership() && !model.IsOfficial());
    CHECK_EQ(model.AccountPage(), "http://192.168.1.20:8080/account/");
    // Nor is there 犀术AI, or a choice about it, though this server would answer both.
    model.Refresh();
    CHECK(!model.state().error && model.state().ai_checked);
    CHECK(!model.state().ai && !model.state().ai_allowance && !model.state().ai_model);
    CHECK(model.state().credentials->improvement.has_value() && !model.state().Improvement());

    // An empty field is the official service again.
    CHECK(model.UseServer("  "));
    CHECK(model.state().phase == Phase::SignedOut && model.IsOfficial());
    CHECK_EQ(model.state().address, "https://svc.test");
    REQUIRE(saved.size() == 2);
    CHECK(!saved[1]);
    CHECK_EQ(leaves, 2);
    CHECK_EQ(site.seen().revoked.size(), std::size_t{2});
    CHECK(!account->Stored());
}

/// A sign-in the page has not shown yet is ended as well; one that cannot be seen (a store that
/// does not open) keeps the address as it is, and so does an address that cannot be kept.
TEST(model, ChangingTheServerLeavesNoSignInBehind) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    int leaves = 0;
    bool keeps = false;
    std::vector<std::optional<std::string>> saved;
    const ServiceAccountModel::Listener listener{{}, [&] { ++leaves; }, [&](const std::optional<std::string>& address) {
                                                     if (!keeps) throw SystemError("File", 28);
                                                     saved.push_back(address);
                                                 }};
    auto model = setting.Model(account, listener);

    setting.store->is_closed = true;
    CHECK(!model.UseServer("https://own.example"));
    CHECK(model.state().error && model.state().error->IsStoreLocked());
    CHECK(model.state().address == "https://svc.test" && saved.empty() && leaves == 0);
    setting.store->is_closed = false;

    // Not loaded: the model still says signed out, and the sign-in is there. The address cannot
    // be kept: the user has left the old service all the same, and is not sent to the new one.
    CHECK(model.state().phase == Phase::SignedOut);
    CHECK(!model.UseServer("https://own.example"));
    CHECK(model.state().error.has_value() && model.state().address == "https://svc.test");
    CHECK(model.state().phase == Phase::SignedOut && model.state().loaded && !model.state().busy);
    CHECK_EQ(leaves, 1);
    CHECK_EQ(setting.site->seen().revoked.size(), std::size_t{1});
    CHECK(!account->Stored());

    keeps = true;
    CHECK(model.UseServer("https://own.example"));
    CHECK(!model.state().error && model.state().address == "https://own.example");
    REQUIRE(saved.size() == 1);
    CHECK(saved[0] == std::optional<std::string>("https://own.example"));
    CHECK_EQ(leaves, 1);
}

TEST(model, SignsInThroughTheBrowser) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account();
    int leaves = 0;
    const ServiceAccountModel::Listener listener{{}, [&] { ++leaves; }};
    auto model = setting.Model(account, listener);
    CHECK(!model.state().loaded);
    model.Load();
    CHECK(model.state().phase == Phase::SignedOut && model.state().ai_checked && model.state().loaded);
    CHECK_EQ(model.AccountPage(), "https://svc.test/account/");
    CHECK_EQ(model.PrivacyPage(), "https://svc.test/privacy/");
    // Closing the page is not an error, and nothing is stored.
    model.SignIn([&](const std::string& page) -> std::string {
        CHECK_EQ(Url::Parse(page)->path, "/account/authorize/");
        CHECK(model.state().phase == Phase::SigningIn && model.state().busy);
        throw ServiceError::SignInCancelled();
    });
    CHECK(model.state().phase == Phase::SignedOut && !model.state().error && !model.state().busy);
    // An answer for another request is reported and nothing is stored.
    model.SignIn([](const std::string&) { return std::string("xsime://sign-in?code=c&state=forged"); });
    CHECK(model.state().phase == Phase::SignedOut && model.state().error == ServiceError::SignInMismatch());
    model.SignIn(setting.Browser());
    CHECK(model.state().phase == Phase::SignedIn && !model.state().error);
    CHECK_EQ(model.state().credentials->email, "reader@example.test");
    CHECK_EQ(model.state().ai, std::optional<std::string>("https://svc.test/api/ai/v1"));
    CHECK_EQ(model.state().ai_allowance->remaining, 298);
    CHECK(!model.state().ai_model);
    site.Set([](auto& s) { s.model_notice = {{"model", "某某大模型"}, {"filing", "某地-某某-2026"}}; });
    model.Refresh();
    CHECK_EQ(model.state().ai_model->filing, "某地-某某-2026");
    // A second model (the app opened again) finds the session.
    auto again = setting.Model(account, listener);
    again.Load();
    CHECK(again.state().phase == Phase::SignedIn && again.state().credentials->email == "reader@example.test");
    // While the service cannot be reached, what was known stays and the user stays signed in.
    site.Set([](auto& s) { s.offline = true; });
    model.Refresh();
    CHECK(model.state().phase == Phase::SignedIn && model.state().error->code == "network" && model.state().ai);
    site.Set([](auto& s) { s.offline = false; });
    // The sign-in ended at the service: the screen goes back to signed out. That is not the
    // user giving the account up, which only signing out here is.
    site.ExpireAccessToken();
    model.Refresh();
    CHECK(model.state().phase == Phase::SignedOut && !model.state().ai && !model.state().ai_model);
    CHECK_EQ(leaves, 0);
    again.SignOut();
    CHECK(again.state().phase == Phase::SignedOut);
    CHECK_EQ(leaves, 1);
}

/// The system hands the page's answer to the app in its own time, or the user gives up.
TEST(model, TheSignInPageWaitsForItsAnswer) {
    Setting setting;
    const auto account = setting.Account();
    auto model = setting.Model(account);
    std::string opened;
    std::atomic<int> pages{0};
    SignInPage page([&](const std::string& address) {
        opened = address;
        ++pages;
        return true;
    });
    const ServiceBrowser browser = [&](const std::string& address) { return page.Open(address); };
    CHECK_MSG(!page.Answer("xsime://sign-in?code=c&state=s"), "nobody is waiting");
    auto given_up = InBackground([&] { model.SignIn(browser); });
    EVENTUALLY(pages == 1);
    page.Cancel();
    given_up.get();
    CHECK(model.state().phase == Phase::SignedOut && !model.state().error);
    auto signed_in = InBackground([&] { model.SignIn(browser); });
    EVENTUALLY(pages == 2);
    CHECK(page.Answer(setting.site->Agree(opened)));
    CHECK_MSG(!page.Answer("xsime://sign-in?code=c&state=s"), "one answer is enough");
    signed_in.get();
    CHECK(model.state().phase == Phase::SignedIn);
    // Opened a second time, the first page is given up.
    auto first = InBackground([&] { return CODE(page.Open("https://a.test")); });
    EVENTUALLY(pages == 3);
    auto second = InBackground([&] { return page.Open("https://b.test?state=b"); });
    CHECK_EQ(first.get(), "sign_in_cancelled");
    EVENTUALLY(pages == 4);
    CHECK(page.Answer("xsime://sign-in?code=c&state=b"));
    CHECK_EQ(second.get(), "xsime://sign-in?code=c&state=b");
    CancelSource source;
    auto ending = InBackground([&] { return CODE(page.Open("https://c.test", source.token())); });
    EVENTUALLY(pages == 5);
    source.Cancel();
    CHECK_EQ(ending.get(), "cancelled");
    SignInPage broken([](const std::string&) { return false; });
    CHECK_EQ(CODE(broken.Open("https://a.test")), "sign_in_unavailable");
}

/// Any web page and any program can open `xsime://sign-in`. That must not end the user's sign-in.
TEST(model, AForeignAddressDoesNotEndTheSignIn) {
    Setting setting;
    const auto account = setting.Account();
    auto model = setting.Model(account);
    std::string opened;
    std::atomic<int> pages{0};
    SignInPage page([&](const std::string& address) {
        opened = address;
        ++pages;
        return true;
    });
    const auto begin = [&](int number) {
        auto running = InBackground([&] { model.SignIn([&](const std::string& address) { return page.Open(address); }); });
        EVENTUALLY(pages == number);
        return running;
    };
    const auto state_of = [](const std::string& address) {
        const auto items = Url::Parse(address)->QueryItems();
        for (const auto& [name, value] : items)
            if (name == "state") return value;
        return std::string();
    };
    auto running = begin(1);
    const std::string mine = state_of(opened);
    REQUIRE(!mine.empty());
    for (const auto& foreign : {std::string("xsime://sign-in?x"), std::string("xsime://sign-in"), std::string("xsime://sign-in?code=stolen&state=another"),
                                std::string("xsime://sign-in?code=stolen"), std::string("xsime://sign-in?error=access_denied"), std::string("xsime://sign-in?error=access_denied&state=another"),
                                std::string("xsime://sign-in?state=%zz&code=c"), "xsime://sign-in?state=" + mine, "xsime://sign-in?code=&state=" + mine,
                                "xsime://other?code=c&state=" + mine, "https://sign-in?code=c&state=" + mine, std::string("nonsense"), std::string()})
        CHECK_MSG(!page.Answer(foreign), foreign);
    CHECK(model.state().phase == Phase::SigningIn && model.state().busy && !model.state().error);
    CHECK_MSG(page.Answer(setting.site->Agree(opened)), "the real answer still finds the sign-in");
    running.get();
    CHECK(model.state().phase == Phase::SignedIn && !model.state().error);

    // The user declines on the site's page: that is its own answer, and ends the wait.
    model.SignOut();
    running = begin(2);
    CHECK_MSG(!page.Answer("xsime://sign-in?error=access_denied&state=" + mine), "the answer to the sign-in before");
    // As Windows hands it over.
    CHECK(page.Answer("xsime://sign-in/?error=access_denied&state=" + state_of(opened)));
    running.get();
    CHECK(model.state().phase == Phase::SignedOut && !model.state().error && !model.state().busy);
}

/// A program that ends, also when the page is only about to be opened.
TEST(model, AClosedSignInPageOpensNoMore) {
    std::atomic<int> pages{0};
    SignInPage page([&](const std::string&) {
        ++pages;
        return true;
    });
    auto waiting = InBackground([&] { return CODE(page.Open("https://a.test")); });
    EVENTUALLY(pages == 1);
    page.Close();
    CHECK_EQ(waiting.get(), "cancelled");
    CHECK_EQ(CODE(page.Open("https://b.test")), "cancelled");
    CHECK_EQ(pages.load(), 1);
}

TEST(model, SaysThatTheSignInCannotBeRead) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    auto model = setting.Model(account);
    setting.store->is_closed = true;
    model.Load();
    CHECK(!model.state().loaded && model.state().error == ServiceError::StoreLocked());
    setting.store->is_closed = false;
    model.Load();
    CHECK(model.state().loaded && model.state().phase == Phase::SignedIn && !model.state().error);
    // The user is told that this did not work, and is still signed in.
    setting.store->is_closed = true;
    model.SignOut();
    CHECK(model.state().phase == Phase::SignedIn && model.state().error && !model.state().busy);
    setting.store->is_closed = false;
    model.SignOut();
    CHECK(model.state().phase == Phase::SignedOut && !model.state().error);
}

TEST(model, HasTheSwitchToImprove) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account();
    setting.SignIn(*account);
    auto model = setting.Model(account);
    model.Load();
    CHECK_MSG(!model.state().Improvement(), "an older service: there is no switch");
    site.Set([](auto& s) { s.improve = true; });
    model.Refresh();
    CHECK(model.state().Improvement() == true);
    // Deleting what was kept is not the same as saying no.
    CHECK(model.ForgetConversations());
    CHECK_EQ(site.seen().forgotten, 1);
    CHECK(model.state().Improvement() == true && site.seen().improve_asked.empty());
    // The choice is about what was kept as well, so it can be made while there is no AI to ask.
    site.Set([](auto& s) { s.ai_off = true; });
    model.Refresh();
    CHECK(!model.state().ai && model.state().Improvement() == true);
    CHECK(model.SetImprovement(false));
    CHECK(!model.state().error && model.state().Improvement() == false);
    CHECK_EQ(site.seen().forgotten, 2);
    // Not reached: nothing changes, the reason is there, and the sign-in stands.
    site.Set([](auto& s) { s.offline = true; });
    CHECK(!model.SetImprovement(true));
    CHECK(model.state().error->code == "network" && model.state().Improvement() == false && model.state().phase == Phase::SignedIn);
    CHECK_EQ(site.seen().improve_asked.size(), 1u);
}

/// The service took the choice and its answer was lost: what is shown is what it holds to.
TEST(model, ALostAnswerDoesNotHideWhatTheServiceTook) {
    Setting setting;
    const auto account = setting.Account();
    setting.site->Set([](auto& s) { s.improve = true; });
    setting.SignIn(*account);
    auto model = setting.Model(account);
    model.Load();
    setting.site->Set([](auto& s) { s.loses_improve_answer = true; });
    CHECK(!model.SetImprovement(false));
    CHECK(model.state().error.has_value());
    CHECK(model.state().Improvement() == false);
}

TEST(model, DeletesTheAccount) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    int leaves = 0;
    auto model = setting.Model(account, {{}, [&] { ++leaves; }});
    model.Load();
    CHECK(model.state().phase == Phase::SignedIn && model.state().ai);
    CHECK(!model.DeleteAccount(""));
    CHECK(!model.DeleteAccount("wrong"));
    CHECK(model.state().phase == Phase::SignedIn && model.state().error->code == "account_wrong_password");
    model.ClearError();
    CHECK(!model.state().error);
    CHECK_EQ(leaves, 0);
    CHECK(model.DeleteAccount(setting.site->password));
    CHECK_EQ(leaves, 1);
    const auto state = model.state();
    CHECK(state.phase == Phase::SignedOut && state.account_deleted && !state.credentials && !state.ai && state.ai_checked && !state.error && !state.busy);
    // Signing in again (a new account) clears the notice.
    model.SignIn(setting.Browser());
    CHECK(model.state().phase == Phase::SignedIn && !model.state().account_deleted);
}

/// An account made with a platform has no address and no password. It signs in like any
/// other, is named by its platform, and is deleted on the site's page.
TEST(model, AnAccountWithoutAPasswordIsDeletedOnTheSite) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account();
    site.Set([](auto& s) { s.passwordless = true; });
    const auto saved = setting.SignIn(*account);
    CHECK(saved.email.empty() && !saved.HasPassword());
    CHECK_EQ(saved.DisplayName(), "LINUX DO · neo");
    int leaves = 0;
    auto model = setting.Model(account, {{}, [&] { ++leaves; }});
    model.Load();
    // The service refuses a client's deletion of such an account; the session stays.
    CHECK(!model.DeleteAccount("anything"));
    CHECK(model.state().error->code == "account_reauth_required" && model.state().phase == Phase::SignedIn);
    model.ClearError();
    // Saying it is deleted while it is not changes nothing but the tokens.
    CHECK(!model.ConfirmDeletedOnSite());
    CHECK(model.state().phase == Phase::SignedIn && !model.state().error && !model.state().account_deleted);
    CHECK_EQ(model.state().credentials->access_token, site.access());
    // Trouble reaching the service is not a deletion.
    site.Set([](auto& s) { s.offline = true; });
    CHECK(!model.ConfirmDeletedOnSite());
    CHECK(model.state().phase == Phase::SignedIn && model.state().error->code == "network");
    site.Set([](auto& s) { s.offline = false; });
    CHECK_EQ(leaves, 0);
    site.DeleteOnSite();
    CHECK(model.ConfirmDeletedOnSite());
    CHECK_EQ(leaves, 1);
    const auto state = model.state();
    CHECK(state.phase == Phase::SignedOut && state.account_deleted && !state.credentials && !state.ai && !state.error);
    CHECK(!account->Credentials());
}

TEST(model, ShowsAMembershipWhileItLasts) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    auto model = setting.Model(account);
    model.Load();
    CHECK(!model.state().error && !model.Membership());
    // Granted while the screen is open: the next look shows it.
    setting.site->Set([](auto& s) { s.membership = kMemberJson; });
    model.Refresh();
    CHECK(!model.state().error && model.Membership() == kMember && model.state().ai_allowance);
    // The app opened again finds it in the stored session, before any answer.
    setting.site->Set([](auto& s) { s.offline = true; });
    auto again = setting.Model(account);
    again.Load();
    CHECK(again.Membership() == kMember);
    setting.site->Set([](auto& s) { s.offline = false; });
    // Past its end it is an ordinary account, whether or not the service was asked since.
    setting.clock.value = kMemberUntil;
    CHECK(!model.Membership() && model.state().credentials->membership == kMember);
}

/// "No 犀术AI" is an answer of the service. Before there is one, the page knows nothing of it.
TEST(model, NothingIsSaidOfTheAiBeforeTheServiceAnswers) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account();
    ServiceAccountModel* shown = nullptr;
    int unasked = 0;
    bool goes_offline = false;
    const ServiceAccountModel::Listener listener{[&] {
                                                     if (!shown) return;
                                                     const auto state = shown->state();
                                                     if (state.phase != Phase::SignedIn) return;
                                                     if (state.ai_checked) {
                                                         CHECK_MSG(state.ai && state.ai_allowance, "there is an AI for this account");
                                                         return;
                                                     }
                                                     CHECK(!state.ai && !state.ai_allowance && !state.ai_model);
                                                     ++unasked;
                                                     if (goes_offline) site.Set([](auto& s) { s.offline = true; });
                                                 },
                                                 {}};
    auto model = setting.Model(account, listener);
    shown = &model;
    model.Load();
    CHECK(model.state().phase == Phase::SignedOut && model.state().ai_checked);
    model.SignIn(setting.Browser());
    CHECK(unasked > 0 && model.state().ai_checked && model.state().ai);

    // Signed in again over the first sign-in: what was known was of that one.
    unasked = 0;
    model.SignIn(setting.Browser());
    CHECK(unasked > 0 && model.state().ai_checked && model.state().ai);

    // The network goes just after the sign-in: it stays unknown, and the next look asks at once.
    model.SignOut();
    CHECK(model.state().phase == Phase::SignedOut && model.state().ai_checked);
    goes_offline = true;
    model.SignIn(setting.Browser());
    CHECK(model.state().phase == Phase::SignedIn && !model.state().ai_checked && model.state().error->code == "network");
    goes_offline = false;
    site.Set([](auto& s) { s.offline = false; });
    model.RefreshIfOlderThan(600);
    CHECK(model.state().ai_checked && model.state().ai && !model.state().error);

    // The same when this program finds a sign-in that another one of the app has made.
    model.SignOut();
    setting.SignIn(*account);
    unasked = 0;
    goes_offline = true;
    model.Load();
    CHECK(unasked > 0 && model.state().phase == Phase::SignedIn && !model.state().ai_checked);
    // Known once, it stays while the page is opened again without a network.
    goes_offline = false;
    site.Set([](auto& s) { s.offline = false; });
    model.Load();
    site.Set([](auto& s) { s.offline = true; });
    model.Load();
    CHECK(model.state().ai_checked && model.state().ai && model.state().error->code == "network");
}

/// Another process of the app signs out, and in with another account.
TEST(model, AnotherAccountStartsWithAnOfferOfItsOwn) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account(), elsewhere = setting.Account();
    const auto change_account = [&] {
        elsewhere->SignOut();
        site.Set([](auto& s) { s.passwordless = !s.passwordless, s.remaining = s.passwordless ? 5 : 298; });
        setting.SignIn(*elsewhere);
    };
    ServiceAccountModel* shown = nullptr;
    const ServiceAccountModel::Listener listener{[&] {
                                                     if (!shown) return;
                                                     const auto state = shown->state();
                                                     if (state.phase != Phase::SignedIn || !state.ai_checked) return;
                                                     CHECK_EQ_MSG(state.ai_allowance->remaining, state.credentials->email.empty() ? 5 : 298, "the allowance of the account that is named");
                                                 },
                                                 {}};
    setting.SignIn(*account);
    auto model = setting.Model(account, listener);
    shown = &model;
    model.Load();
    CHECK(model.state().ai_checked && !model.state().credentials->email.empty());

    // New tokens of the same account change nothing, also without a network.
    setting.clock.Advance(3590);
    (void)elsewhere->AccessToken();
    site.Set([](auto& s) { s.offline = true; });
    model.Load();
    CHECK(model.state().ai_checked && model.state().ai_allowance->remaining == 298);
    CHECK_EQ(model.state().credentials->access_token, site.access());
    site.Set([](auto& s) { s.offline = false; });

    // The service is not reached: nothing is known of the new account.
    change_account();
    site.Set([](auto& s) { s.offline = true; });
    model.Load();
    CHECK(model.state().credentials->email.empty() && !model.state().ai_checked && !model.state().ai && !model.state().ai_allowance);
    site.Set([](auto& s) { s.offline = false; });
    model.RefreshIfOlderThan(600);
    CHECK(model.state().ai_checked && model.state().ai_allowance->remaining == 5);

    // An answer for the account before is still on its way when the page is opened.
    Gate asked, answer;
    site.Set([&](auto& s) {
        s.before_me = [&] {
            asked.Open();
            answer.Wait();
        };
    });
    auto refresh = InBackground([&] { model.Refresh(); });
    asked.Wait();
    site.Set([](auto& s) { s.before_me = nullptr; });
    change_account();
    model.Load();
    CHECK(model.state().ai_checked && model.state().ai_allowance->remaining == 298);
    answer.Open();
    refresh.get();
    CHECK(model.state().ai_checked && model.state().ai_allowance->remaining == 298 && !model.state().credentials->email.empty() && !model.state().error);
}

/// The same while the service is being asked. Its answer is about the account before.
TEST(model, AnAnswerForTheAccountBeforeDoesNotNameTheNewOne) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account(), elsewhere = setting.Account();
    setting.SignIn(*account);
    auto model = setting.Model(account);
    model.Load();
    site.Set([&](auto& s) {
        s.while_me_travels = [&] {
            site.Set([](auto& now) { now.while_me_travels = nullptr, now.passwordless = true, now.remaining = 5; });
            elsewhere->SignOut();
            setting.SignIn(*elsewhere);
        };
    });
    model.Refresh();
    REQUIRE(account->Credentials() && model.state().credentials);
    CHECK_EQ(account->Credentials()->DisplayName(), "LINUX DO · neo");
    CHECK_EQ(model.state().credentials->DisplayName(), "LINUX DO · neo");
    CHECK(model.state().ai_checked && model.state().ai_allowance->remaining == 5 && !model.state().error);
}

/// One of the two questions falls between the sign-out and the next sign-in. Nobody is to read
/// "signed out" on the page of an account that is signed in.
TEST(model, ASignInThatChangesWhileItIsLookedAtIsLookedAtAgain) {
    for (const bool is_another : {true, false}) {
        Setting setting;
        auto& site = *setting.site;
        const auto account = setting.Account(), elsewhere = setting.Account();
        setting.SignIn(*account);
        auto model = setting.Model(account);
        model.Load();
        Gate gone;
        site.Set([&](auto& s) {
            s.before_session = [&] {
                site.Set([](auto& now) { now.before_session = nullptr; });
                gone.Wait();
            };
            s.while_me_travels = [&] {
                site.Set([](auto& now) { now.while_me_travels = nullptr; });
                elsewhere->SignOut();
                gone.Open();
                std::this_thread::sleep_for(std::chrono::milliseconds(50)); // the other question fails
                site.Set([&](auto& now) { now.passwordless = is_another, now.remaining = 5; });
                setting.SignIn(*elsewhere);
            };
        });
        model.Refresh();
        const auto state = model.state();
        CHECK_MSG(!state.error, state.error ? state.error->code : "");
        CHECK(state.phase == Phase::SignedIn && state.credentials == account->Credentials());
        CHECK_EQ(state.credentials->email.empty(), is_another);
        CHECK(state.ai_checked && state.ai_allowance->remaining == 5);
    }
}

/// The same while the tokens of the account before are being traded.
TEST(model, ATradeForTheAccountBeforeLeavesTheNewOneAlone) {
    Setting setting;
    auto& site = *setting.site;
    const auto account = setting.Account(), elsewhere = setting.Account();
    setting.SignIn(*account);
    auto model = setting.Model(account);
    model.Load();
    Gate gone, trading, is_new;
    site.Set([&](auto& s) {
        s.before_session = [&] {
            site.Set([](auto& now) { now.before_session = nullptr; });
            gone.Wait();
        };
        s.before_refresh = [&] {
            trading.Open();
            is_new.Wait();
        };
        // The sign-in is still on this device, and the site takes its tokens no more.
        s.while_revoked_travels = [&] {
            gone.Open();
            trading.Wait();
        };
        s.while_me_travels = [&] {
            site.Set([](auto& now) { now.while_me_travels = nullptr; });
            elsewhere->SignOut();
            site.Set([](auto& now) { now.passwordless = true, now.remaining = 5; });
            setting.SignIn(*elsewhere);
            is_new.Open();
        };
    });
    model.Refresh();
    const auto state = model.state();
    CHECK_MSG(!state.error, state.error ? state.error->code : "");
    REQUIRE(state.phase == Phase::SignedIn && state.credentials);
    CHECK_EQ(state.credentials->DisplayName(), "LINUX DO · neo");
    CHECK(state.credentials == account->Credentials() && state.ai_checked && state.ai_allowance->remaining == 5);
}

/// A service that takes no token at all is asked twice, and then it is said.
TEST(model, AServiceThatTakesNoTokenIsNotAskedForEver) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    auto model = setting.Model(account);
    model.Load();
    setting.site->Set([](auto& s) { s.takes_no_token = true; });
    const int calls = setting.site->seen().me_calls;
    model.Refresh();
    CHECK(model.state().phase == Phase::SignedIn && model.state().error && model.state().error->IsUnauthorized());
    CHECK(setting.site->seen().me_calls - calls <= 4);
}

/// A site that knows nothing of memberships and does not serve `me` is as it was before.
TEST(model, AtASiteWithoutMemberships) {
    Setting setting;
    const auto account = setting.Account();
    setting.site->Set([](auto& s) { s.without_me = true; });
    setting.SignIn(*account);
    auto model = setting.Model(account);
    model.Load();
    CHECK(model.state().phase == Phase::SignedIn && !model.state().error && !model.Membership());
    CHECK(model.state().ai_allowance == ServiceAiAllowance(300, 298));
    CHECK_EQ(setting.site->seen().me_calls, 1);
}

/// The app can start while the store is locked: the session is still there, only out of reach,
/// so nothing may be taken away.
TEST(model, ALockedStoreIsNotSignedOut) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    auto model = setting.Model(account);
    setting.store->is_closed = true;
    model.Load();
    CHECK(!model.state().loaded);
    CHECK_MSG(!model.state().ai_checked, "nothing was learned, so nothing is taken away");
    setting.store->is_closed = false;
    model.Load();
    CHECK(model.state().loaded && model.state().phase == Phase::SignedIn);
    const int asked = setting.site->seen().me_calls;
    setting.store->is_closed = true;
    model.Refresh();
    CHECK(model.state().phase == Phase::SignedIn && model.state().ai);
    setting.store->is_closed = false;
    // Coming back into view asks again only after a while.
    model.RefreshIfOlderThan(600);
    CHECK_EQ(setting.site->seen().me_calls, asked);
    setting.clock.Advance(601);
    model.RefreshIfOlderThan(600);
    CHECK_EQ(setting.site->seen().me_calls, asked + 1);
    CHECK(!model.state().error);
}

/// Asking the service again does not hold up the user, and an answer that comes after a
/// sign-out does not bring the account back.
TEST(model, AnAnswerAfterSigningOutIsDropped) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    auto model = setting.Model(account);
    model.Load();
    Gate asked, answer;
    setting.site->Set([&](auto& s) {
        s.before_me = [&] {
            asked.Open();
            answer.Wait();
        };
    });
    auto refresh = InBackground([&] { model.Refresh(); });
    asked.Wait();
    CHECK(!model.state().busy);
    model.SignOut();
    CHECK(model.state().phase == Phase::SignedOut);
    setting.site->Set([](auto& s) { s.before_me = nullptr; });
    answer.Open();
    refresh.get();
    CHECK(model.state().phase == Phase::SignedOut && !model.state().credentials && !model.state().ai);
    CHECK_MSG(!model.state().error, "signing out is not a failure to report");
}

/// A sign-out that could not be done now must not look done: the keyboard would go on using
/// a sign-in that no page shows any more.
TEST(model, ASignOutInTheMiddleOfSomethingElseIsNotShownAsDone) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    std::atomic<int> left{0};
    auto model = setting.Model(account, {{}, [&] { ++left; }});
    model.Load();
    Gate asked, answer;
    setting.site->Set([&](auto& s) {
        s.while_answering = [&](int, const CancelToken&) {
            asked.Open();
            answer.Wait();
        };
    });
    auto other = InBackground([&] { return model.ConfirmDeletedOnSite(); });
    asked.Wait();
    CHECK(model.state().busy);
    model.SignOut();
    CHECK(model.state().phase == Phase::SignedIn);
    CHECK_EQ(left.load(), 0);
    setting.site->Set([](auto& s) { s.while_answering = nullptr; });
    answer.Open();
    CHECK(!other.get());
    model.SignOut();
    CHECK(model.state().phase == Phase::SignedOut);
    CHECK_EQ(left.load(), 1);
    CHECK(!account->Credentials());
}

/// The page that asked was closed before the answer came. That says nothing about the service.
TEST(model, ARefreshThatIsCalledOffIsNoFailure) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    auto model = setting.Model(account);
    model.Load();
    setting.site->Set([](auto& s) { s.me_delay = 60; });
    CancelSource page;
    auto refresh = InBackground([&] { model.Refresh(page.token()); });
    Sleep(0.05);
    page.Cancel();
    refresh.get();
    CHECK(!model.state().error && model.state().phase == Phase::SignedIn && model.state().ai);
    // It can be asked again at once, and one that does fail says so.
    setting.site->Set([](auto& s) { s.me_delay = 0, s.membership = kMemberJson; });
    model.Refresh();
    CHECK(model.Membership().has_value());
    setting.site->Set([](auto& s) { s.offline = true; });
    model.Refresh();
    CHECK_EQ(model.state().error->code, "network");
    // The failure goes with the next answer.
    setting.site->Set([](auto& s) { s.offline = false; });
    model.Refresh();
    CHECK(!model.state().error);
}

/// An old question that is still waiting for its answer does not keep a new sign-in from
/// being asked about, and its answer changes nothing when it comes.
TEST(model, ANewSignInIsAskedAboutBeforeAnOldAnswerComes) {
    Setting setting;
    const auto account = setting.Account();
    setting.SignIn(*account);
    auto model = setting.Model(account);
    model.Load();
    Gate asked, answer;
    setting.site->Set([&](auto& s) {
        s.before_me = [&] {
            asked.Open();
            answer.Wait();
        };
    });
    auto old = InBackground([&] { model.Refresh(); });
    asked.Wait();
    model.SignOut();
    setting.site->Set([](auto& s) { s.before_me = nullptr; });
    model.SignIn(setting.Browser());
    CHECK(model.state().phase == Phase::SignedIn && model.state().ai);
    answer.Open();
    old.get();
    CHECK(model.state().phase == Phase::SignedIn && model.state().ai && !model.state().error);
}

/// Only a missing network sends the user to look for one. The system's own words, which are
/// often in another language, are not shown.
TEST(model, TroubleOnTheDeviceIsNotCalledTheNetwork) {
    Setting setting;
    auto model = setting.Model(setting.Account());
    model.Load();
    setting.store->writing_fails = -34018;
    model.SignIn(setting.Browser());
    CHECK(model.state().phase == Phase::SignedOut);
    CHECK_EQ(texts::Message(*model.state().error, true), "操作失败（Store -34018）。");
    setting.store->writing_fails = 0;
    setting.site->Set([](auto& s) { s.offline = true; });
    model.SignIn(setting.Browser());
    CHECK_EQ(texts::Message(*model.state().error, true), "无法连接服务，请检查网络后再试。");
    CHECK_EQ(texts::Message(*model.state().error, false), "Could not reach the service. Check the network and try again.");
    setting.site->Set([](auto& s) { s.offline = false; });
    model.SignIn(setting.Browser());
    CHECK(model.state().phase == Phase::SignedIn && !model.state().error);
}
