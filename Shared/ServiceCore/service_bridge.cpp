#include "service_bridge.hpp"
#include "device_link_text.hpp"
#include "json_reading.hpp"
#include "service_text.hpp"
#include <map>

namespace xsime::service {
using Json = nlohmann::json;

namespace {
using AccountPhase = ServiceAccountState::Phase;

/// For a call that names something this device does not have.
struct ArgumentError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

template <typename T> Json OrNull(const std::optional<T>& value) { return value ? Json(*value) : Json(); }

std::string Argument(const Json& arguments, const char* name) {
    const auto found = arguments.find(name);
    if (found == arguments.end() || !found->is_string()) throw ArgumentError(std::string("a text is missing: ") + name);
    return found->get<std::string>();
}
std::string Argument(const Json& arguments, const char* name, const std::string& otherwise) { return arguments.contains(name) ? Argument(arguments, name) : otherwise; }
bool Flag(const Json& arguments, const char* name) {
    const auto found = arguments.find(name);
    if (found == arguments.end() || !found->is_boolean()) throw ArgumentError(std::string("true or false is missing: ") + name);
    return found->get<bool>();
}
DeviceId Device(const Json& arguments, const char* name) {
    const auto id = DeviceId::FromText(Argument(arguments, name));
    if (!id) throw ArgumentError("not a device");
    return *id;
}
AiThinking Thinking(const std::string& name) {
    static const std::map<std::string, AiThinking> kNames{{"off", AiThinking::Off},       {"minimal", AiThinking::Minimal}, {"low", AiThinking::Low},
                                                          {"medium", AiThinking::Medium}, {"high", AiThinking::High},       {"auto", AiThinking::Auto}};
    const auto found = kNames.find(name);
    if (found == kNames.end()) throw ArgumentError("no such thinking");
    return found->second;
}

template <std::size_t Count> const char* Word(int value, const char* const (&words)[Count]) { return words[static_cast<std::size_t>(value)]; }

Json AccountJson(ServiceAccountModel& page, bool chinese) {
    constexpr const char* kPhases[] = {"signedOut", "signingIn", "signedIn"};
    const auto state = page.state();
    const auto membership = page.Membership();
    Json json{{"loaded", state.loaded},
              {"phase", Word(static_cast<int>(state.phase), kPhases)},
              {"busy", state.busy},
              {"deleted", state.account_deleted},
              {"error", state.error ? Json{{"code", state.error->code}, {"message", service_text::Message(*state.error, chinese)}} : Json()},
              {"accountPage", page.AccountPage()},
              {"privacyPage", page.PrivacyPage()},
              {"improvement", OrNull(state.Improvement())},
              {"name", state.credentials ? Json(state.credentials->DisplayName()) : Json()},
              {"hasPassword", state.credentials && state.credentials->HasPassword()},
              {"membership", membership ? Json(service_text::MembershipValidity(*membership, chinese)) : Json()},
              {"aiBenefit", OrNull(service_text::MembershipAiBenefit(membership, chinese))},
              {"ai", Json()}};
    if (!state.ai_checked) return json;
    const double now = Now();
    Json rows = Json::array();
    if (state.ai_allowance) {
        for (const auto& window : state.ai_allowance->windows)
            rows.push_back({{"title", service_text::AllowanceTitle(window.period, chinese)},
                            {"count", service_text::AllowanceCount(window.limit, window.remaining, chinese)},
                            {"reset", OrNull(service_text::AllowanceReset(window, now, chinese))},
                            {"limit", window.limit},
                            {"remaining", window.remaining}});
    }
    json["ai"] = Json{{"isOffered", state.ai.has_value()},
                      {"allowance", rows},
                      {"note", state.ai_allowance ? OrNull(service_text::AllowanceNote(*state.ai_allowance, chinese)) : Json()},
                      {"none", service_text::NoAllowance(membership.has_value(), chinese)},
                      {"model", service_text::ModelNotice(built_in_ai::ModelNotice(state.ai_model), chinese)}};
    return json;
}

Json DeviceJson(const LinkedDevice& device, bool chinese) {
    constexpr const char* kStatuses[] = {"paired", "waiting", "away", "unpaired"};
    return {{"id", device.id.text()},
            {"name", device.name},
            {"platform", Name(device.platform)},
            {"platformName", device_link_text::PlatformName(device.platform)},
            {"isComputer", IsComputer(device.platform)},
            {"status", Word(static_cast<int>(device.status), kStatuses)},
            {"statusText", device_link_text::Status(device, chinese)},
            {"pairedAt", OrNull(device.paired_at)},
            {"lastSeen", OrNull(device.last_seen)},
            {"removal", device_link_text::Removal(device.name, chinese)}};
}

Json TransferJson(const DeviceTransfer& transfer, bool chinese) {
    constexpr const char* kStates[] = {"waiting", "sent", "delivered", "tooLong", "blocked", "unsupported", "uncertain", "refused", "expired", "failed"};
    return {{"id", transfer.id},
            {"device", transfer.device.text()},
            {"deviceName", transfer.device_name},
            {"createdAt", transfer.created_at},
            {"state", Word(static_cast<int>(transfer.state), kStates)},
            {"stateText", device_link_text::Transfer(transfer, chinese)}};
}

Json PairingJson(const DevicePairingState& pairing, bool chinese) {
    constexpr const char* kStates[] = {"idle", "showing", "asking", "confirming", "waiting", "paired", "failed"};
    return {{"state", Word(static_cast<int>(pairing.kind), kStates)},
            {"code", pairing.code},
            {"until", pairing.until},
            {"name", pairing.name},
            {"question", pairing.platform ? Json(device_link_text::PairingQuestion(pairing.name, *pairing.platform, chinese)) : Json()},
            {"failure", pairing.failure ? Json(device_link_text::Pairing(*pairing.failure, chinese)) : Json()}};
}

Json SyncJson(const DeviceLinkState& state, bool chinese) {
    constexpr const char* kStates[] = {"off", "working", "upToDate", "waitingForKey", "failed"};
    constexpr const char* kProblems[] = {"rolledBack", "needsUpdate", "unreadable", "couldNotApply", "membership", "storage", "service"};
    using Kind = SettingsSyncProblem::Kind;
    const auto& problem = state.sync.problem;
    return {{"state", Word(static_cast<int>(state.sync.kind), kStates)},
            {"at", state.sync.at},
            {"text", device_link_text::Sync(state.sync, !state.Recipients().empty(), chinese)},
            {"problemKind", problem ? Json(Word(static_cast<int>(problem->kind), kProblems)) : Json()},
            {"needsReset", problem && (problem->kind == Kind::RolledBack || problem->kind == Kind::Unreadable)}};
}

Json DevicesJson(const DeviceLinkState& state, bool chinese) {
    constexpr const char* kProblems[] = {"clock", "clockBehind", "storage", "newerData", "service"};
    const auto list = [&](const std::vector<LinkedDevice>& devices) {
        Json all = Json::array();
        for (const auto& device : devices) all.push_back(DeviceJson(device, chinese));
        return all;
    };
    Json recipients = Json::array(), transfers = Json::array();
    Json computers = Json::array();
    for (const auto& device : state.Recipients()) recipients.push_back(device.id.text());
    for (const auto& device : state.Computers()) computers.push_back(device.id.text());
    for (const auto& transfer : state.transfers) transfers.push_back(TransferJson(transfer, chinese));
    return {{"loaded", state.is_loaded},
            {"signedIn", state.is_signed_in},
            {"canSend", state.can_send},
            {"canSync", state.can_sync},
            {"name", state.name},
            {"devices", list(state.devices)},
            {"unpaired", list(state.unpaired)},
            {"recipients", recipients},
            {"computers", computers},
            {"pairing", PairingJson(state.pairing, chinese)},
            {"transfers", transfers},
            {"sync", SyncJson(state, chinese)},
            {"problem", state.problem ? Json(device_link_text::Problem(*state.problem, chinese)) : Json()},
            {"problemKind", state.problem ? Json(Word(static_cast<int>(state.problem->kind), kProblems)) : Json()},
            {"revision", state.revision}};
}

/// Everything the pages say that does not depend on the state.
Json WordsJson(bool chinese) {
    const auto pair = [](const std::pair<std::string, std::string>& words) { return Json{{"title", words.first}, {"text", words.second}}; };
    Json groups = Json::array();
    for (const auto& group : synced_settings::Groups()) groups.push_back({{"title", group.Title(chinese)}, {"text", group.Detail(chinese)}, {"names", group.names}});
    return {{"signedOutNote", service_text::SignedOutNote(chinese)},
            {"deleteConsequences", service_text::DeleteConsequences(chinese)},
            {"deleteOnSiteSteps", service_text::DeleteOnSiteSteps(chinese)},
            {"stillThere", service_text::StillThere(chinese)},
            {"improveName", service_text::ImproveName(chinese)},
            {"improveNote", service_text::ImproveNote(chinese)},
            {"deleteConversations", service_text::DeleteConversations(chinese)},
            {"deleteConversationsQuestion", pair(service_text::DeleteConversationsQuestion(chinese))},
            {"conversationsDeleted", pair(service_text::ConversationsDeleted(chinese))},
            {"aiGenerated", service_text::AiGenerated(chinese)},
            {"membersOnly", device_link_text::MembersOnly(chinese)},
            {"signInFirst", device_link_text::SignInFirst(chinese)},
            {"pairingSteps", device_link_text::PairingSteps(chinese)},
            {"pairingConsequences", device_link_text::PairingConsequences(chinese)},
            {"protection", device_link_text::Protection(chinese)},
            {"clipboardSwitch", device_link_text::ClipboardSwitch(chinese)},
            {"syncNote", device_link_text::SyncNote(chinese)},
            {"syncExplanation", device_link_text::SyncExplanation(chinese)},
            {"syncGroups", groups},
            {"resetConsequences", device_link_text::ResetConsequences(chinese)},
            {"clearConsequences", device_link_text::ClearConsequences(chinese)}};
}

std::string Failure(const char* kind, const std::string& code, const std::string& message) {
    return json::Write({{"error", {{"kind", kind}, {"code", code}, {"message", message}}}});
}
} // namespace

ServiceBridge::ServiceBridge(UserServiceParts parts, std::function<bool(const std::string&)> open_page, std::function<void()> changed)
    : sign_in_page_(std::move(open_page)), service_(std::move(parts)) {
    service_.Observe(std::move(changed));
}

void ServiceBridge::Close() {
    sign_in_page_.Close();
    service_.Close();
}

std::string ServiceBridge::Call(const std::string& name, const std::string& text, const AiProgress& progress, const CancelToken& cancel) {
    bool chinese = true;
    try {
        const Json a = text.empty() ? Json::object() : Json::parse(text, nullptr, false);
        if (!a.is_object()) throw ArgumentError("arguments are a JSON object");
        if (a.contains("chinese")) chinese = Flag(a, "chinese");
        auto& page = service_.page();
        auto& devices = service_.devices();

        using Run = std::function<Json()>;
        const auto done = [](auto&& work) {
            return [work] {
                work();
                return Json(true);
            };
        };
        const std::map<std::string, Run> calls{
            {"state", [&] { return Json{{"account", AccountJson(page, chinese)}, {"devices", DevicesJson(devices.State(), chinese)}}; }},
            {"words", [&] { return WordsJson(chinese); }},
            // The account
            {"showAccount", done([&] { service_.ShowAccount(); })},
            {"load", done([&] { page.Load(cancel); })},
            {"refreshAccount", done([&] { page.Refresh(cancel); })},
            {"signIn",
             [&] {
                 page.SignIn([&](const std::string& url) { return sign_in_page_.Open(url, cancel); });
                 return Json(page.state().phase == AccountPhase::SignedIn);
             }},
            {"answer", [&] { return Json(sign_in_page_.Answer(Argument(a, "address"))); }},
            {"cancelSignIn", done([&] { sign_in_page_.Cancel(); })},
            {"signOut", done([&] { page.SignOut(); })},
            {"clearError", done([&] { page.ClearError(); })},
            {"deleteAccount", [&] { return Json(page.DeleteAccount(Argument(a, "password"))); }},
            {"confirmDeletedOnSite", [&] { return Json(page.ConfirmDeletedOnSite()); }},
            {"setImprovement", [&] { return Json(page.SetImprovement(Flag(a, "on"))); }},
            {"forgetConversations", [&] { return Json(page.ForgetConversations()); }},
            {"ask",
             [&] {
                 AiQuestion question;
                 question.instruction = Argument(a, "instruction", "");
                 question.source = Argument(a, "source", "");
                 question.chat = Argument(a, "chat", "");
                 question.thinking = Thinking(Argument(a, "thinking", "minimal"));
                 return Json(service_.account().AskAi(question, progress ? progress : [](const std::string&, const std::string&) {}, cancel));
             }},
            // The devices
            {"wasUsed", [&] { return Json(service_.WasUsed()); }},
            {"start", done([&] { service_.Start(); })},
            {"stop", done([&] { service_.Stop(); })},
            {"showDevices", done([&] { service_.ShowDevices(); })},
            {"look", done([&] { devices.Look(); })},
            {"refresh", done([&] { devices.Refresh(); })},
            {"rename", done([&] { devices.Rename(Argument(a, "name")); })},
            {"remove", done([&] { devices.Remove(Device(a, "device")); })},
            {"showCode", done([&] { devices.ShowCode(); })},
            {"allowPairing", done([&] { devices.AllowPairing(); })},
            {"declinePairing", done([&] { devices.DeclinePairing(); })},
            {"scan", done([&] { devices.Scan(Argument(a, "text")); })},
            {"closePairing", done([&] { devices.ClosePairing(); })},
            {"send", [&] { return TransferJson(devices.Send(Argument(a, "text"), Device(a, "device"), Argument(a, "title", "")), chinese); }},
            {"inboxHasRoom", done([&] { devices.InboxHasRoom(); })},
            {"requestClipboard",
             [&] {
                 std::size_t limit = device_clipboard::kMaximumItems;
                 if (const auto wanted = a.find("limit"); wanted != a.end()) {
                     if (!wanted->is_number_integer() || wanted->get<std::int64_t>() < 1) throw ArgumentError("a count is missing: limit");
                     limit = static_cast<std::size_t>(std::min<std::int64_t>(wanted->get<std::int64_t>(), device_clipboard::kMaximumItems));
                 }
                 Json items = Json::array();
                 for (const auto& item : devices.RequestClipboard(Device(a, "device"), limit))
                     items.push_back({{"text", item.text}, {"copiedAt", item.copied_at == 0 ? Json() : Json(item.copied_at)}});
                 return Json{{"items", items}, {"empty", items.empty() ? Json(device_link_text::ClipboardEmpty(chinese)) : Json()}};
             }},
            // Settings sync
            {"setSync", done([&] { devices.SetSync(Flag(a, "on")); })},
            {"resetSync", done([&] { devices.ResetSync(); })},
            {"clearSync", done([&] { devices.ClearSync(); })},
            {"settingsChanged", done([&] { devices.SettingsChanged(); })},
            {"syncNow", done([&] { devices.SyncNow(); })},
        };
        const auto call = calls.find(name);
        if (call == calls.end()) throw ArgumentError("no such call: " + name);
        return json::Write({{"result", call->second()}});
    } catch (const CancelledError&) {
        return Failure("cancelled", "cancelled", "");
    } catch (const ServiceError& error) {
        std::string words = service_text::Message(error, chinese);
        try {
            if (name == "ask") words = service_.account().Explain(error, chinese, cancel);
        } catch (const std::exception&) {
        }
        return Failure("service", error.code, words);
    } catch (const NetworkError&) {
        return Failure("network", "network", built_in_ai::UnreachableMessage(chinese));
    } catch (const AnswerError& error) {
        return Failure("answer", error.what(), service_text::Message(ServiceError(0, error.what()), chinese));
    } catch (const DeviceClipboardError& error) {
        return Failure("clipboard", error.Name(), device_link_text::Clipboard(error, chinese));
    } catch (const DeviceSendError& error) {
        return Failure("send", "send", device_link_text::Sending(error.kind, chinese));
    } catch (const CloudError& error) {
        return Failure("cloud", error.code, device_link_text::Service(error, chinese, false));
    } catch (const StorageError&) {
        return Failure("storage", "storage", device_link_text::Problem({DeviceLinkProblem::Kind::Storage}, chinese));
    } catch (const SystemError& error) {
        const auto trouble = service_.account().Trouble(error);
        return Failure("system", trouble.code, service_text::Message(trouble, chinese));
    } catch (const ArgumentError& error) {
        return Failure("argument", "argument", error.what());
    } catch (const std::exception& error) {
        return Failure("system", error.what(), service_text::Message(ServiceError(0, error.what()), chinese));
    }
}

std::string ServiceBridge::TextJson(const ReceivedDeviceText& text) {
    return json::Write({{"id", text.id},
                        {"text", text.text},
                        {"title", text.title},
                        {"device", text.device.text()},
                        {"deviceName", text.device_name},
                        {"platform", Name(text.platform)},
                        {"sentAt", text.sent_at}});
}

std::string ServiceBridge::SettingsJson(const SettingValues& values) {
    Json json = Json::object();
    for (const auto& [name, value] : values) {
        if (value.kind() == SettingValue::Kind::Flag) json[name] = value.flag();
        else if (value.kind() == SettingValue::Kind::Text) json[name] = value.text();
        else json[name] = nullptr;
    }
    return json::Write(json);
}

SettingValues ServiceBridge::SettingsFromJson(const std::string& text) {
    const Json json = Json::parse(text, nullptr, false);
    if (!json.is_object()) throw std::invalid_argument("settings");
    SettingValues values;
    for (const auto& [name, value] : json.items()) {
        if (!synced_settings::IsKnown(name)) continue;
        if (value.is_boolean()) values[name] = SettingValue::Flag(value.get<bool>());
        else if (value.is_string()) values[name] = SettingValue::Text(value.get<std::string>());
        else if (value.is_null()) values[name] = SettingValue::Standard();
        else throw std::invalid_argument("settings");
    }
    return values;
}

} // namespace xsime::service
