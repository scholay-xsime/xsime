#pragma once
// 犀术AI, the service's built-in AI: how it is asked, and how its streamed answer is read.
#include "http.hpp"
#include "service_client.hpp"
#include <functional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace xsime::service {

/// How much the model should think before it answers.
enum class AiThinking { Off, Minimal, Low, Medium, High, Auto };
inline constexpr int kAiThinkingLevels = 6;

struct AiQuestion {
    /// What to do with the text.
    std::string instruction;
    std::string source;
    AiThinking thinking = AiThinking::Minimal;
    /// A whole question in the chat format, as JSON, for a caller that has more than one text:
    /// `messages` with several turns or pictures. `instruction` and `source` are not used then.
    std::string chat = {};
    /// The text was sent by itself while the user types, as 意识流输入 does. The service then keeps
    /// neither it nor the answer, unless the safety review refuses it. Nothing else says this.
    bool while_typing = false;

    static constexpr std::size_t kMaximumSource = 64 * 1024;
};

/// Hears the answer so far and what the model has thought so far, on the thread that asked.
/// The thinking comes first, while the answer is still empty. It is shown, never sent.
using AiProgress = std::function<void(const std::string& answer, const std::string& thinking)>;

/// An answer that is not whole, or a text that is too long to ask about.
struct AnswerError : std::runtime_error {
    enum class Kind { Incomplete, TooLarge };
    explicit AnswerError(Kind kind) : std::runtime_error(kind == Kind::Incomplete ? "incomplete" : "too_large"), kind(kind) {}
    Kind kind;
};

/// The ways to ask for a level of thinking, as JSON objects to add to a request, in the order to
/// try them in. The last one is always to say nothing.
std::vector<std::string> AiThinkingSpellings(AiThinking thinking);

/// The body of a request in the messages format. It says `while_typing` as it stands: whether the
/// service knows the word is for `ServiceAccount::AskAi` to see. Throws `AnswerError` for a text too long.
std::string AiRequestBody(const AiQuestion& question, std::string_view spelling);
/// Turns a chat-format body into the messages format. System messages become `system`,
/// picture parts become image blocks; fields that format has no place for are left out.
std::string AiMessagesBody(std::string_view chat);

/// Reads a messages-format event stream: text and thinking deltas, then `message_delta` with
/// the stop reason and `message_stop`. An `error` event, a stop for any reason but the end of
/// the answer, or a stream that ends before `message_stop` is an incomplete answer. An `error`
/// event with a code is thrown as the `ServiceError` it names.
class AiAnswerDecoder {
  public:
    /// The answer, with any leading `<think>` block removed.
    const std::string& text() const { return text_; }
    const std::string& thinking() const { return thinking_; }
    bool IsFinished() const { return is_finished_; }
    void Append(std::string_view data);
    /// The whole answer, once the stream has ended.
    std::string Complete();

  private:
    void Line(std::string_view line);
    void Event();
    void SplitThinking();

    std::string pending_, event_, content_, text_, thinking_;
    bool has_event_ = false, is_finished_ = false, has_good_end_ = false;
};

/// Asks once with this token. `ServiceAccount::AskAi` is what an app calls.
std::string GenerateAnswer(Transport& transport, const std::string& base_url, const std::string& token, const std::string& body, const AiProgress& progress,
                           const CancelToken& cancel);

namespace built_in_ai {

/// The model name every request carries. The service answers it with the model it has
/// chosen for its site, so no request and no stored setting names the real one.
inline constexpr char kModel[] = "xsime-ai";
/// The version of the words beside the switch to help improve it, `service_text::ImproveNote`.
/// The service records it with the choice, so a change of the words takes a new one.
inline constexpr char kImproveNotice[] = "2026-12-23";

/// The notice to show while the service has not given one. Name and number are the public
/// register's, checked on 2026-12-23 (see `BuiltInAI.bundledModelNotice` in RimesCore).
/// The service's own words are never completed with the bundled ones: a number that belongs
/// to another model would be worse than none.
ServiceAiModelNotice ModelNotice(const std::optional<ServiceAiModelNotice>& from_service);

/// What to tell the user when the service turned a request down. The refusal names the period
/// that is used up but not when it starts again; `allowance`, asked for after the refusal, adds
/// that.
std::string Message(const ServiceError& refusal, const std::optional<ServiceAiAllowance>& allowance, WallTime now, bool chinese,
                    const TimeZone& zone = SystemZone);
/// What to tell the user when only the status is known. Nothing when that says nothing.
std::optional<std::string> StatusMessage(int status, bool chinese);
/// What to say when the service could not be reached.
std::string UnreachableMessage(bool chinese);

} // namespace built_in_ai
} // namespace xsime::service
