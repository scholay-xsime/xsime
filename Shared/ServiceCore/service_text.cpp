#include "service_text.hpp"
#include <algorithm>
#include <cstdio>

namespace xsime::service::service_text {
namespace {
std::string Pick(bool chinese, const char* zh, const char* en) { return chinese ? zh : en; }

constexpr const char* kMonths[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

std::string TwoDigits(int number) { return (number < 10 ? "0" : "") + std::to_string(number); }

std::string ClockTime(const LocalTime& time, bool chinese) {
    if (chinese) return TwoDigits(time.hour) + ":" + TwoDigits(time.minute);
    return std::to_string(time.hour % 12 == 0 ? 12 : time.hour % 12) + ":" + TwoDigits(time.minute) + (time.hour < 12 ? " AM" : " PM");
}
} // namespace

std::string SignedOutNote(bool chinese) {
    return Pick(chinese, "不登录也能正常打字。登录和注册在 xsime.com 进行，犀术AI 的回答由阿里云生成。",
                "Typing works without an account. You sign in or register on xsime.com. XSIME AI answers come from Alibaba Cloud.");
}

std::string DeleteConsequences(bool chinese) {
    return Pick(chinese, "账号、会员、对话和同步的数据会永久删除，不能恢复，法律要求留存的记录除外。本机的词库和设置不受影响。",
                "Your account, membership, conversations and synced data are deleted for good, except records the law requires us to keep. Dictionaries and settings on this "
                "device stay.");
}

std::string DeleteOnSiteSteps(bool chinese) {
    return Pick(chinese, "这个账号没有密码，要在账号页上注销：打开账号页，用原来的方式重新登录，十分钟内在页面上注销，再回到这里点“我已注销”。",
                "This account has no password, so it is deleted on the account page: open it, sign in again the way you did before, and delete the account there within ten "
                "minutes. Then come back and choose “I have deleted it”.");
}

std::string StillThere(bool chinese) { return Pick(chinese, "这个账号还在，尚未注销。", "The account is still there; it has not been deleted."); }

std::string MembershipValidity(const ServiceMembership& membership, bool chinese, const TimeZone& zone) {
    if (!membership.until) return Pick(chinese, "长期有效", "No end date");
    const LocalTime day = In(zone, *membership.until - 1);
    if (chinese) return "有效期至 " + std::to_string(day.year) + "年" + std::to_string(day.month) + "月" + std::to_string(day.day) + "日";
    return std::string("Until ") + kMonths[day.month - 1] + " " + std::to_string(day.day) + ", " + std::to_string(day.year);
}

std::optional<std::string> MembershipAiBenefit(const std::optional<ServiceMembership>& membership, bool chinese) {
    if (!membership || std::count(membership->entitlements.begin(), membership->entitlements.end(), ServiceMembership::kAi) == 0) return std::nullopt;
    return Pick(chinese, "会员可用的犀术AI 次数更多。", "Members get more XSIME AI requests.");
}

std::string AllowanceTitle(ServiceAiPeriod period, bool chinese) {
    switch (period) {
    case ServiceAiPeriod::FiveHours: return Pick(chinese, "5 小时内", "In 5 hours");
    case ServiceAiPeriod::Day: return Pick(chinese, "今天", "Today");
    case ServiceAiPeriod::Week: return Pick(chinese, "7 天内", "In 7 days");
    case ServiceAiPeriod::Month: break;
    }
    return Pick(chinese, "30 天内", "In 30 days");
}

std::string AllowanceCount(std::int64_t limit, std::int64_t remaining, bool chinese) {
    const std::string all = std::to_string(limit), left = std::to_string(remaining);
    return chinese ? "还剩 " + left + " 次，共 " + all + " 次" : left + " of " + all + " left";
}

std::optional<std::string> AllowanceReset(const ServiceAiWindow& window, WallTime now, bool chinese, const TimeZone& zone) {
    if (!window.resets_at) {
        if (window.period != ServiceAiPeriod::Day) return std::nullopt;
        return Pick(chinese, "每天恢复", "Back every day");
    }
    if (*window.resets_at <= now) return std::nullopt;
    const std::string back = Moment(*window.resets_at, now, chinese, zone);
    return chinese ? back + " 恢复" : "Back " + back;
}

std::optional<std::string> AllowanceNote(const ServiceAiAllowance& allowance, bool chinese) {
    if (std::all_of(allowance.windows.begin(), allowance.windows.end(), [](const auto& window) { return window.period == ServiceAiPeriod::Day; })) return std::nullopt;
    return Pick(chinese, "每段时间从其中第一次使用开始计时，到时恢复。", "Each period starts with the first request in it.");
}

std::string NoAllowance(bool is_member, bool chinese) {
    if (is_member) return Pick(chinese, "这个账号现在没有犀术AI 的次数。", "This account has no XSIME AI requests right now.");
    return Pick(chinese, "犀术AI 现在是会员功能，这个账号没有次数。", "XSIME AI is a member feature right now; this account has no requests.");
}

std::string Moment(WallTime time, WallTime now, bool chinese, const TimeZone& zone) {
    const LocalTime then = In(zone, time);
    const std::string clock = ClockTime(then, chinese);
    const std::int64_t days = then.day_number - In(zone, now).day_number;
    if (days == 0) return chinese ? clock : "at " + clock;
    if (days == 1) return (chinese ? "明天 " : "tomorrow at ") + clock;
    const bool has_year = days > 180;
    if (chinese)
        return (has_year ? std::to_string(then.year) + "年" : "") + std::to_string(then.month) + "月" + std::to_string(then.day) + "日 " + clock;
    return "on " + std::string(kMonths[then.month - 1]).substr(0, 3) + " " + std::to_string(then.day) + (has_year ? ", " + std::to_string(then.year) : "") + " at " + clock;
}

std::string ImproveName(bool chinese) { return Pick(chinese, "帮助改进犀术AI", "Help improve XSIME AI"); }
std::string ImproveNote(bool chinese) {
    return Pick(chinese, "关掉后，对话只为安全审核保留 30 天。", "When off, conversations are kept for 30 days for safety review only.");
}
std::string DeleteConversations(bool chinese) { return Pick(chinese, "删除我的对话", "Delete my conversations"); }
std::pair<std::string, std::string> DeleteConversationsQuestion(bool chinese) {
    return {Pick(chinese, "删除服务器上保存的对话？", "Delete the conversations kept on the server?"), Pick(chinese, "删除后不能恢复。", "This cannot be undone.")};
}
std::pair<std::string, std::string> ConversationsDeleted(bool chinese) {
    return {Pick(chinese, "已删除", "Deleted"), Pick(chinese, "安全审核的副本最迟 30 天后清除。", "Safety-review copies are cleared within 30 days.")};
}

std::string ModelNotice(const ServiceAiModelNotice& notice, bool chinese) {
    if (notice.filing.empty()) return notice.name;
    return notice.name + (chinese ? "，备案号 " : ", filing no. ") + notice.filing;
}
std::string AiGenerated(bool chinese) { return Pick(chinese, "内容由 AI 生成", "AI-generated"); }

std::string Message(const ServiceError& error, bool chinese) {
    if (error.IsDeviceRemoved()) return Pick(chinese, "这台设备已从账号里移除，请重新登录。", "This device was removed from the account. Sign in again.");
    struct Sentence {
        const char *code, *zh, *en;
    };
    static constexpr Sentence kSentences[] = {
        {"invalid_address", "服务地址需要是 HTTPS 地址。", "The service address must be an HTTPS address."},
        {"bad_response", "服务返回了无法识别的内容。", "The service sent an unexpected response."},
        {"sign_in_cancelled", "已取消登录。", "Sign-in was cancelled."},
        {"sign_in_unavailable", "登录页打不开，请再试一次。", "The sign-in page could not be opened. Try again."},
        {"sign_in_mismatch", "登录页返回的内容与这次登录不符，已停止。请重新登录。", "The sign-in page answered for a different request. Sign in again."},
        {"account_client_unknown", "这个服务还不接受本应用登录。", "This service does not accept sign-ins from this app yet."},
        {"account_wrong_password", "密码不正确。", "The password is not correct."},
        {"account_reauth_required", "这个账号没有密码，需要在账号页上重新登录后注销。", "This account has no password. Sign in again on the account page and delete it there."},
        {"account_rate_limited", "请求太频繁，请稍后再试。", "Too many requests. Try again later."},
        {"ai_rate_limited", "请求太频繁，请稍后再试。", "Too many requests. Try again later."},
        {"service_unavailable", "这个服务暂未开放账号功能。", "This service does not offer accounts right now."},
        {"account_token_invalid", "登录已失效，请重新登录。", "You have been signed out. Sign in again."},
        {"account_grant_invalid", "登录已失效，请重新登录。", "You have been signed out. Sign in again."},
        {"signed_out", "登录已失效，请重新登录。", "You have been signed out. Sign in again."},
        {"refresh_busy", "登录正在更新，请稍后再试。", "The sign-in is being renewed. Try again in a moment."},
        {"store_locked", "登录信息暂时读不出来，请稍后再试，或重新登录。", "The sign-in on this device cannot be read right now. Try again later, or sign in again."},
        {"network", "无法连接服务，请检查网络后再试。", "Could not reach the service. Check the network and try again."},
    };
    for (const auto& sentence : kSentences)
        if (error.code == sentence.code) return Pick(chinese, sentence.zh, sentence.en);
    return chinese ? "操作失败（" + error.code + "）。" : "Something went wrong (" + error.code + ").";
}

} // namespace xsime::service::service_text
