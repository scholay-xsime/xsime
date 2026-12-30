#include "service_ai.hpp"
#include "json_reading.hpp"
#include "service_text.hpp"
#include "text.hpp"
#include <algorithm>

namespace xsime::service {
using json::At;
using json::Json;
using json::Text;

namespace {
constexpr std::size_t kMaximumAnswer = 256 * 1024;
constexpr std::size_t kMaximumEvent = 1024 * 1024;
constexpr std::size_t kMaximumThinking = 16 * 1024;

[[noreturn]] void Incomplete() { throw AnswerError(AnswerError::Kind::Incomplete); }
[[noreturn]] void TooLarge() { throw AnswerError(AnswerError::Kind::TooLarge); }

Json Content(const Json& value) {
    if (!value.is_array()) return Text(value).value_or("");
    Json parts = Json::array();
    for (const auto& part : value) {
        const auto type = Text(part, "type");
        if (type == "text") parts.push_back({{"type", "text"}, {"text", Text(part, "text").value_or("")}});
        if (type != "image_url") continue;
        const auto url = Text(At(part, "image_url"), "url");
        if (!url) continue;
        // data:<type>;base64,<data>
        const auto comma = url->find(',');
        const std::string_view head = std::string_view(*url).substr(0, comma == std::string::npos ? 0 : comma);
        constexpr std::string_view kEncoding = ";base64";
        if (head.substr(0, 5) == "data:" && head.size() >= 5 + kEncoding.size() && head.substr(head.size() - kEncoding.size()) == kEncoding) {
            const std::string media(head.substr(5, head.size() - 5 - kEncoding.size()));
            parts.push_back({{"type", "image"}, {"source", {{"type", "base64"}, {"media_type", media}, {"data", url->substr(comma + 1)}}}});
        } else {
            parts.push_back({{"type", "image"}, {"source", {{"type", "url"}, {"url", *url}}}});
        }
    }
    return parts;
}

Json MessagesBody(const Json& chat) {
    Json body{{"messages", Json::array()}};
    std::string system;
    if (const Json& messages = At(chat, "messages"); messages.is_array())
        for (const auto& message : messages) {
            const auto role = Text(message, "role").value_or("");
            if (role == "system") {
                const auto text = Text(message, "content").value_or("");
                if (!text.empty()) system += (system.empty() ? "" : "\n\n") + text;
            } else if (role == "user" || role == "assistant") {
                body["messages"].push_back({{"role", role}, {"content", Content(At(message, "content"))}});
            }
        }
    if (!system.empty()) body["system"] = system;
    for (const char* field : {"model", "stream", "max_tokens", "temperature", "top_p"})
        if (const Json& value = At(chat, field); !value.is_null()) body[field] = value;
    if (const Json& stop = At(chat, "stop"); stop.is_string())
        body["stop_sequences"] = Json::array({stop}); // `{stop}` alone is a list for GCC and Clang, and not for MSVC
    else if (stop.is_array())
        body["stop_sequences"] = stop;
    if (const Json& thinking = At(chat, "thinking"); Text(thinking, "type")) body["thinking"] = thinking;
    return body;
}
} // namespace

std::vector<std::string> AiThinkingSpellings(AiThinking thinking) {
    const auto budget = [](int tokens) {
        return std::vector<std::string>{"{\"thinking\":{\"type\":\"enabled\",\"budget_tokens\":" + std::to_string(tokens) + "}}", "{}"};
    };
    switch (thinking) {
    case AiThinking::Off: return {R"({"thinking":{"type":"disabled"}})", "{}"};
    case AiThinking::Minimal:
    case AiThinking::Low: return budget(1024);
    case AiThinking::Medium: return budget(4096);
    case AiThinking::High: return budget(16384);
    case AiThinking::Auto: break;
    }
    return {"{}"};
}

std::string AiRequestBody(const AiQuestion& question, std::string_view spelling) {
    Json chat;
    if (question.chat.empty()) {
        if (question.source.size() > AiQuestion::kMaximumSource) TooLarge();
        chat["messages"] = Json::array({Json{{"role", "system"}, {"content", question.instruction}}, Json{{"role", "user"}, {"content", question.source}}});
    } else {
        chat = json::Object(question.chat);
    }
    chat["model"] = built_in_ai::kModel;
    chat["stream"] = true;
    const Json extra = json::Object(spelling);
    for (const auto& [name, value] : extra.items())
        if (!chat.contains(name)) chat[name] = value;
    Json body = MessagesBody(chat);
    if (question.while_typing) body["request_source"] = "typing";
    return json::Write(body);
}

std::string AiMessagesBody(std::string_view chat) { return json::Write(MessagesBody(json::Object(chat))); }

void AiAnswerDecoder::Append(std::string_view data) {
    if (pending_.size() + data.size() > kMaximumEvent || text_.size() > kMaximumAnswer) TooLarge();
    pending_.append(data);
    std::size_t start = 0;
    for (std::size_t end = 0; (end = pending_.find('\n', start)) != std::string::npos; start = end + 1) {
        std::string_view line = std::string_view(pending_).substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        Line(line);
    }
    pending_.erase(0, start);
}

void AiAnswerDecoder::Line(std::string_view line) {
    if (!IsUtf8(line)) Incomplete();
    if (line.empty()) return Event();
    constexpr std::string_view kData = "data:";
    if (line.substr(0, kData.size()) != kData) return;
    if (has_event_) event_ += '\n';
    event_ += Trimmed(line.substr(kData.size()));
    has_event_ = true;
    if (event_.size() > kMaximumEvent) TooLarge();
}

void AiAnswerDecoder::Event() {
    if (!has_event_) return;
    const Json event = json::Object(event_);
    event_.clear();
    has_event_ = false;
    const auto type = Text(event, "type");
    if (is_finished_ || !type) Incomplete();
    const Json& delta = At(event, "delta");
    if (type == "content_block_delta") {
        const auto kind = Text(delta, "type");
        if (kind == "text_delta") {
            content_ += Text(delta, "text").value_or("");
            SplitThinking();
        } else if (kind == "thinking_delta" && thinking_.size() < kMaximumThinking) {
            thinking_ += Text(delta, "thinking").value_or("");
        }
    } else if (type == "message_delta") {
        if (const auto reason = Text(delta, "stop_reason")) {
            if (reason != "end_turn" && reason != "stop_sequence") Incomplete();
            has_good_end_ = true;
        }
    } else if (type == "message_stop") {
        if (!has_good_end_) Incomplete();
        is_finished_ = true;
    } else if (type == "error") {
        // The status was good by then, so only a code can say why.
        const Json& error = At(event, "error");
        const auto code = Text(error, "code");
        if (!code || code->empty()) Incomplete();
        throw ServiceError(200, *code, Text(error, "message").value_or(""));
    } // message_start, content_block_start and _stop, ping
    if (content_.size() > kMaximumAnswer) TooLarge();
}

/// Some models stream their thinking inline as `<think>…</think>` before the answer.
void AiAnswerDecoder::SplitThinking() {
    constexpr std::string_view kOpen = "<think>", kClose = "</think>";
    const std::string_view lead = WithoutLeadingSpace(content_);
    if (lead.substr(0, kOpen.size()) != kOpen) {
        text_ = content_;
        return;
    }
    const std::string_view inner = lead.substr(kOpen.size());
    const auto close = inner.find(kClose);
    const std::string_view thought = inner.substr(0, close);
    thinking_ = thought.size() > kMaximumThinking ? PrefixBytes(thought, kMaximumThinking) : std::string(thought);
    text_ = close == std::string_view::npos ? std::string() : std::string(WithoutLeadingSpace(inner.substr(close + kClose.size())));
}

std::string AiAnswerDecoder::Complete() {
    if (!pending_.empty()) Append("\n\n");
    Event();
    if (!is_finished_ || text_.empty()) Incomplete();
    return text_;
}

std::string GenerateAnswer(Transport& transport, const std::string& base_url, const std::string& token, const std::string& body, const AiProgress& progress,
                           const CancelToken& cancel) {
    HttpRequest request;
    request.method = "POST";
    request.url = base_url + "/messages";
    request.headers = {{"Content-Type", "application/json"}, {"Accept", "text/event-stream"}, {"Authorization", "Bearer " + token}, {"Cache-Control", "no-cache"}};
    request.body = body;
    request.idle_timeout = 45;
    request.total_timeout = 90;
    int status = 0;
    // A refusal is read no further than one can reasonably be.
    std::string refusal;
    constexpr std::size_t kLongestRefusal = 16 * 1024;
    AiAnswerDecoder decoder;
    std::string shown_text, shown_thinking;
    const auto is_good = [&] { return status >= 200 && status < 300; };
    try {
        StreamInto(
            transport, request,
            [&](int value) {
                status = value;
                return true;
            },
            [&](std::string_view data) {
                cancel.ThrowIfCancelled();
                if (!is_good()) {
                    refusal.append(data.substr(0, kLongestRefusal - refusal.size()));
                    return refusal.size() < kLongestRefusal;
                }
                for (; !data.empty() && !decoder.IsFinished(); data.remove_prefix(std::min<std::size_t>(data.size(), 4096))) {
                    decoder.Append(data.substr(0, 4096));
                    if (decoder.text() == shown_text && decoder.thinking() == shown_thinking) continue;
                    shown_text = decoder.text();
                    shown_thinking = decoder.thinking();
                    if (progress) progress(shown_text, shown_thinking);
                }
                return !decoder.IsFinished();
            },
            cancel);
    } catch (const NetworkError&) {
        // Cut off: the status of a refusal alone still says something.
        if (status == 0 || is_good()) throw;
    }
    if (!is_good()) throw ServiceError::FromBody(status, refusal);
    return decoder.Complete();
}

namespace built_in_ai {

ServiceAiModelNotice ModelNotice(const std::optional<ServiceAiModelNotice>& from_service) {
    return from_service.value_or(ServiceAiModelNotice{"通义千问大模型", "ZheJiang-TongYiQianWen-20230901"});
}

std::optional<std::string> StatusMessage(int status, bool chinese) {
    const auto pick = [&](const char* zh, const char* en) { return std::string(chinese ? zh : en); };
    switch (status) {
    case 401: return pick("登录已失效，请在 App 里重新登录", "Signed out. Sign in again in the app");
    case 403: return pick("犀术AI 暂未开放，可改用自己的 AI 服务", "XSIME AI is not available. Use your own AI service");
    case 429:
        return pick("犀术AI 的次数已用完，或请求太频繁；可稍后再试或改用自己的 AI 服务",
                    "XSIME AI requests are used up, or too many were made at once. Try later or use your own AI service");
    case 502:
    case 503: return pick("犀术AI 暂时不可用，请稍后再试", "XSIME AI is unavailable right now. Try again shortly");
    default: return std::nullopt;
    }
}

std::string UnreachableMessage(bool chinese) {
    return chinese ? "无法连接犀术AI 的服务，请稍后再试" : "Could not reach the XSIME AI service. Try again shortly";
}

std::string Message(const ServiceError& refusal, const std::optional<ServiceAiAllowance>& allowance, WallTime now, bool chinese, const TimeZone& zone) {
    const auto pick = [&](const char* zh, const char* en) { return std::string(chinese ? zh : en); };
    if (refusal.IsDeviceRemoved())
        return pick("这台设备已从账号里移除，请在 App 里重新登录", "This device was removed from the account. Sign in again in the app");
    if (const auto period = UsedUp(refusal)) {
        std::string used;
        switch (*period) {
        case ServiceAiPeriod::FiveHours: used = pick("犀术AI 5 小时内的次数已用完", "XSIME AI requests for these 5 hours are used up"); break;
        case ServiceAiPeriod::Day: used = pick("犀术AI 今天的次数已用完", "XSIME AI requests for today are used up"); break;
        case ServiceAiPeriod::Week: used = pick("犀术AI 7 天内的次数已用完", "XSIME AI requests for these 7 days are used up"); break;
        case ServiceAiPeriod::Month: used = pick("犀术AI 30 天内的次数已用完", "XSIME AI requests for these 30 days are used up"); break;
        }
        const auto* window = allowance ? allowance->WindowFor(refusal) : nullptr;
        if (window != nullptr && window->resets_at && *window->resets_at > now) {
            const std::string moment = service_text::Moment(*window->resets_at, now, chinese, zone);
            return used + (chinese ? "，" + moment + " 恢复" : ". They are back " + moment);
        }
        return used + (*period == ServiceAiPeriod::Day ? pick("，请明天再试", ". Try again tomorrow") : pick("，请稍后再试", ". Try again later"));
    }
    if (refusal.IsContentRefused()) return pick("这段内容没有通过审核，请换个说法再试。", "This text did not pass review. Please rephrase it and try again.");
    const std::string& code = refusal.code;
    if (code == "ai_rate_limited") return pick("请求太频繁，请等一分钟再试", "Too many requests. Wait a minute and try again");
    if (code == "ai_request_too_large") return pick("内容太长，请减少后再试", "The text is too long. Shorten it and try again");
    if (code == "ai_invalid_request" || code == "ai_request_rejected")
        return pick("犀术AI 没有接受这次的内容，请修改后再试", "XSIME AI did not accept this text. Change it and try again");
    if (code == "ai_busy") return pick("现在使用的人较多，请稍后再试", "XSIME AI is busy. Try again shortly");
    // The service's own budget, not this account's: waiting for a new period does not help.
    if (code == "ai_site_budget") return pick("犀术AI 暂时不可用，请稍后再试", "XSIME AI is unavailable right now. Try again shortly");
    if (code == "ai_sign_in_required" || code == "ai_session_required") return pick("请先在 App 里登录犀术账号", "Sign in to your XSIME account in the app first");
    return StatusMessage(refusal.status, chinese).value_or(pick("犀术AI 没有完成这次请求，请稍后再试", "XSIME AI could not finish this request. Try again shortly"));
}

} // namespace built_in_ai
} // namespace xsime::service
