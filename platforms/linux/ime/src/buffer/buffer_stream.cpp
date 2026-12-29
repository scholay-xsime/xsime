#include "session/protected_input.hpp"
#include "buffer_service.hpp"
#include "built_in_ai.hpp"
#include <algorithm>
namespace fcitx {
namespace {
constexpr char kPlugin[] = "builtin.stream-input", kRow[] = "stream-", kLine[] = "stream-line";
rimes::stream::Time StreamNow() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
rimes::buffer::DerivedPhase Shown(rimes::stream::Phase phase) {
    using From = rimes::stream::Phase; using To = rimes::buffer::DerivedPhase;
    return phase == From::Running ? To::Running : phase == From::Ready ? To::Ready :
        phase == From::Failed || phase == From::Unavailable ? To::Failed : To::Idle;
}
// The reading at the front of the window: the chosen one, or the first while they still come in.
std::size_t Position(const rimes::stream::Snapshot& view) {
    for (std::size_t row = 0; row < view.rows.size(); ++row)
        if (!view.rows[row].empty() && view.rows[row].front().selected) return row;
    return 0;
}
std::string Joined(const std::vector<rimes::stream::Chip>& row) {
    std::string text;
    for (const auto& chip : row) text += chip.text;
    return text;
}
}
// The line and its readings. The blocks the person staged before stay in the
// model, untouched and out of sight, until another plug-in is selected.
struct BufferService::Stream {
    AskStream ask;
    rimes::stream::Session session;
    std::string revision; // the settings the session works with
    std::optional<rimes::runtime::RequestConfiguration> configuration;
    std::optional<rimes::plugins::Lease> lease;
    std::map<std::uint64_t, std::shared_ptr<std::atomic<bool>>> jobs;
    std::unique_ptr<EventSourceTime> timer;
};
void BufferService::BindStream(AskStream ask) {
    stream_ = std::make_shared<Stream>();
    stream_->ask = std::move(ask);
    derived_adapters_[kPlugin] = {"ai.generate", {}, true};
}
bool BufferService::Streaming() const { return stream_ && plugins_ && plugins_->SelectedBuffer() == kPlugin; }
bool BufferService::StreamTakesSpace(InputContext* ic, const KeyEvent& event, bool composing) const {
    const auto& key = event.rawKey();
    return !event.isRelease() && !composing && key.sym() == FcitxKey_space &&
        !key.states().testAny(KeyStates{KeyState::Ctrl, KeyState::Alt, KeyState::Super}) && Streaming() && model_.captures(TokenFor(ic));
}
bool BufferService::StreamGranted() const {
    try { return stream_->lease && validate_ && validate_(*stream_->lease); }
    catch (const std::exception&) { return false; }
}
void BufferService::ForgetStream() {
    if (!stream_) return;
    if (!stream_->session.Raw().empty() || !stream_->jobs.empty()) ApplyStream(stream_->session.Invalidate());
    if (stream_->timer) stream_->timer->setEnabled(false);
    if (!Streaming()) { stream_->revision.clear(); stream_->lease.reset(); stream_->configuration.reset(); }
}
void BufferService::SynchronizeStream() {
    if (!stream_) return;
    if (!Streaming() || model_.secure() || model_.password_field()) { ForgetStream(); return; }
    // The registry may take the plug-in away between two keys.
    if (stream_->lease && !StreamGranted()) { stream_->lease.reset(); stream_->revision.clear(); }
    if (!stream_->revision.empty() && stream_->revision == configuration_revision_) return;
    rimes::stream::Settings settings;
    try {
        const auto lease = plugins_->Authorize(kPlugin, "ai.generate");
        if (!lease || !validate_ || !validate_(*lease) || !freeze_) throw std::runtime_error("not granted");
        auto configuration = freeze_(kPlugin);
        if (configuration.revision != configuration_revision_) return; // settings are being replaced right now
        settings.candidates = configuration.plugin.at("candidateCount").get<std::size_t>();
        settings.pace = rimes::stream::ParsePace(configuration.plugin.at("latency").get<std::string>());
        settings.engine_name = rimes::runtime::ConnectorName(configuration.connector);
        if (configuration.connector == "openai-compatible" && configuration.provider.value("model", "").empty())
            settings.ai_unavailable = "请先在设置中配置 AI API";
        if (configuration.connector == "openai-compatible" && rimes::runtime::IsBuiltInAI(configuration.provider))
            settings.ai_unavailable = rimes::runtime::kNotWhileTyping;
        stream_->lease = lease;
        stream_->configuration = std::move(configuration);
    } catch (const std::exception&) {
        stream_->lease.reset(); stream_->configuration.reset();
        settings.ai_unavailable = "AI 连接器不可用，请检查设置";
    }
    settings.delivery_key = "Enter";
    stream_->revision = configuration_revision_;
    ApplyStream(stream_->session.Configure(std::move(settings), StreamNow()));
}
bool BufferService::ApplyStream(rimes::stream::Step step) {
    using Kind = rimes::stream::Action::Kind;
    const auto handled = step.handled;
    for (std::size_t turn = 0; turn < step.actions.size(); ++turn) {
        const auto action = step.actions[turn];
        if (action.kind == Kind::Cancel) {
            const auto job = stream_->jobs.find(action.request);
            if (job != stream_->jobs.end()) { job->second->store(true); stream_->jobs.erase(job); }
            continue;
        }
        if (action.kind == Kind::StartLocal || !stream_->configuration || !StreamGranted()) {
            auto next = action.kind == Kind::StartLocal ? stream_->session.LocalFailed(action.request, StreamNow())
                : stream_->session.AIFailed(action.request, rimes::stream::Error::Unavailable, "AI 连接器不可用，请检查设置", StreamNow());
            step.actions.insert(step.actions.end(), next.actions.begin(), next.actions.end());
            continue;
        }
        auto cancelled = std::make_shared<std::atomic<bool>>(false);
        stream_->jobs[action.request] = cancelled;
        stream_->ask(action.prompt, action.maximum, *stream_->configuration, cancelled,
            [this, alive = alive_, post = post_, request = action.request, cancelled](rimes::runtime::StreamAnswer answer) {
                if (!alive->load()) return;
                post([this, alive, request, cancelled, answer = std::move(answer)]() mutable {
                    if (!alive->load() || cancelled->load() || !stream_->jobs.count(request)) return;
                    ReceiveStream(request, std::move(answer));
                });
            });
    }
    ArmStreamTimer();
    return handled;
}
void BufferService::ReceiveStream(std::uint64_t request, rimes::runtime::StreamAnswer answer) {
    auto& session = stream_->session;
    if (!Streaming() || !StreamGranted()) { ForgetStream(); Publish(); return; }
    if (answer.finished) {
        stream_->jobs.erase(request);
        ApplyStream(answer.success ? session.AIFinished(request, answer.readings, StreamNow())
                                   : session.AIFailed(request, rimes::stream::Error::Failed, std::move(answer.message), StreamNow()));
    } else {
        if (!answer.message.empty()) ApplyStream(session.AIActivity(request, answer.message));
        for (const auto& reading : answer.readings) ApplyStream(session.AIReading(request, reading, StreamNow()));
    }
    Publish();
}
void BufferService::ArmStreamTimer() {
    const auto due = stream_->session.NextDeadline();
    if (!due || !instance_) { if (stream_->timer) stream_->timer->setEnabled(false); return; }
    const auto wait = static_cast<std::uint64_t>(std::max<rimes::stream::Time>(*due - StreamNow(), 0)) * 1000;
    if (!stream_->timer)
        stream_->timer = instance_->eventLoop().addTimeEvent(CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + wait, 1000,
            [this](EventSourceTime* source, uint64_t) { source->setEnabled(false); StreamTick(); return true; });
    else { stream_->timer->setTime(now(CLOCK_MONOTONIC) + wait); stream_->timer->setOneShot(); }
}
void BufferService::StreamTick() {
    if (!Streaming()) return;
    ApplyStream(stream_->session.Tick(StreamNow()));
    Publish();
}
void BufferService::StreamText(std::string_view text) {
    SynchronizeStream();
    auto& session = stream_->session;
    // A typed character waits for a pause; a word Rime committed is asked at once.
    if (text == ",") ApplyStream(session.Comma(StreamNow()));
    else if (text == " ") ApplyStream(session.Space(StreamNow()));
    else if (text.size() == 1 && text[0] > 0x20 && text[0] < 0x7f) ApplyStream(session.Type(text[0], StreamNow()));
    else ApplyStream(session.Insert(text, StreamNow()));
}
// Return is not here: the common gesture decides between one piece and all.
bool BufferService::HandleStreamKey(KeyEvent& event, bool composing) {
    if (event.isRelease() || composing) return false;
    auto& session = stream_->session;
    const auto& key = event.rawKey();
    const auto symbol = static_cast<std::int32_t>(key.sym());
    const auto modifiers = (key.states().test(KeyState::Shift) ? rimes::stream::kShift : 0) |
        (key.states().test(KeyState::Ctrl) ? rimes::stream::kControl : 0) | (key.states().test(KeyState::Alt) ? rimes::stream::kAlt : 0) |
        (key.states().test(KeyState::Super) ? rimes::stream::kSuper : 0);
    SynchronizeStream();
    if (IsBackspaceKey(key) || IsBackspaceKey(event.key())) ApplyStream(session.Backspace(StreamNow()));
    else if (key.check(FcitxKey_A, KeyState::Ctrl) || key.check(FcitxKey_a, KeyState::Ctrl)) ApplyStream(session.SelectAll());
    else if (const auto direction = session.OwnsNavigation() ? rimes::stream::NavigationDirection(symbol, modifiers) : 0)
        ApplyStream(session.Move(direction));
    else {
        rimes::stream::KeyContext context;
        context.key = symbol; context.modifiers = modifiers;
        context.buffer_enabled = context.plugin_selected = context.trusted_focus = true;
        if (rimes::stream::RouteKey(context) != rimes::stream::KeyRoute::Separator) return false;
        ApplyStream(session.Space(StreamNow()));
    }
    Publish();
    event.filterAndAccept();
    return true;
}
// Nothing is ready to be sent: ask now instead of waiting for the pause.
void BufferService::StreamReturn() {
    if (!stream_->lease) { stream_->revision.clear(); SynchronizeStream(); }
    if (stream_->session.Deliverable().empty()) ApplyStream(stream_->session.Return(StreamNow()));
}
bool BufferService::HandleStreamCommand(const rimes::buffer::Command& command) {
    using Op = rimes::buffer::CommandOp;
    auto& session = stream_->session;
    SynchronizeStream();
    switch (command.op) {
        case Op::RemoveLast: ApplyStream(session.Backspace(StreamNow())); break;
        case Op::SelectAll: ApplyStream(session.SelectAll()); break;
        case Op::Paste: ApplyStream(session.Insert(command.text, StreamNow())); break;
        case Op::Generate:
            if (!stream_->lease) { stream_->revision.clear(); SynchronizeStream(); }
            ApplyStream(session.Refresh(StreamNow())); break;
        case Op::SetInsertion: case Op::ReturnToEdit: break;
        case Op::CancelGeneration: {
            std::vector<std::uint64_t> running;
            for (const auto& [request, cancelled] : stream_->jobs) { cancelled->store(true); running.push_back(request); }
            stream_->jobs.clear();
            for (const auto request : running)
                ApplyStream(session.AIFailed(request, rimes::stream::Error::Failed, "已停止", StreamNow()));
            break;
        }
        case Op::SelectResult: case Op::CopyResult: {
            const auto view = session.View();
            for (std::size_t row = 0; row < view.rows.size(); ++row) {
                if (view.phase != rimes::stream::Phase::Ready || command.id != kRow + std::to_string(row)) continue;
                if (command.op == Op::SelectResult) ApplyStream(session.Move(static_cast<int>(row) - static_cast<int>(Position(view))));
                else WriteAll(rimes::runtime::Json{{"v", 1}, {"type", "copy_result"}, {"id", command.id}, {"text", Joined(view.rows[row])}}.dump());
            }
            break;
        }
        default: return false;
    }
    Publish();
    return true;
}
bool BufferService::CanDeliverStream() const {
    auto* target = LiveTarget();
    return target && model_.visible() && model_.capture_enabled() && !model_.secure() && !model_.password_field() &&
        !ProtectedInput(target->capabilityFlags()) && model_.preedit().empty() && !delivery_conflict_ &&
        !stream_->session.Deliverable().empty() && StreamGranted();
}
bool BufferService::DeliverStream(bool all) {
    SynchronizeStream();
    if (!CanDeliverStream()) return false;
    auto& session = stream_->session;
    auto* const target = LiveTarget();
    const auto epoch = focus_epoch_;
    if (!ApplyStream(session.PrepareDelivery())) return false;
    bool sent = false, drained = false;
    for (const auto& planned : session.Deliverable()) {
        // The native commit may come back with another focus or another line.
        const auto generation = session.Generation();
        const auto segment = session.DeliverySegment(planned.id, generation);
        if (!segment || !CanDeliverStream() || LiveTarget() != target || focus_epoch_ != epoch) break;
        try { target->commitString(segment->text); }
        catch (const std::exception&) { delivery_conflict_ = true; break; }
        sent = true;
        auto step = session.Delivered({segment->id}, generation);
        drained = step.drained;
        if (!ApplyStream(std::move(step))) { delivery_conflict_ = true; break; }
        if (!all) break;
    }
    if (drained && model_.empty() && model_.close_after_last()) CloseAndPause();
    else Publish();
    return sent;
}
void BufferService::ShowStream(rimes::buffer::Snapshot& snapshot) {
    const auto& session = stream_->session;
    const auto view = session.View();
    snapshot.blocks.clear(); snapshot.auto_send_progress.clear();
    snapshot.results.clear(); snapshot.result_blocks.clear(); snapshot.selected_result.clear();
    if (!view.source.empty()) snapshot.blocks.push_back({kLine, view.source, rimes::buffer::Origin::Local, 0});
    snapshot.staged_text = view.source;
    snapshot.empty = view.source.empty();
    snapshot.insertion_index = static_cast<int>(snapshot.blocks.size());
    snapshot.phase = Shown(view.phase);
    // An empty line needs no words, and a finished one speaks for itself.
    const bool quiet = view.phase == rimes::stream::Phase::Idle || (view.phase == rimes::stream::Phase::Ready && view.rows.size() == 1);
    snapshot.message = quiet && !view.source_selected && view.source.empty() ? "" : view.status;
    if (snapshot.message.size() > 512) snapshot.message = "推断失败，可重试";
    const auto position = Position(view);
    const bool ready = view.phase == rimes::stream::Phase::Ready;
    for (std::size_t row = 0; row < view.rows.size() && row < 5; ++row) {
        if (view.rows[row].empty()) continue;
        const auto id = kRow + std::to_string(row);
        snapshot.results.push_back({id, Joined(view.rows[row]), static_cast<unsigned>(row), ready});
        if (row != position) continue;
        snapshot.selected_result = id;
        for (const auto& chip : view.rows[row])
            snapshot.result_blocks.push_back({kRow + std::string("piece-") + std::to_string(chip.id), chip.text, rimes::buffer::Origin::Local, 0});
    }
    if (snapshot.selected_result.empty() && !snapshot.results.empty()) snapshot.selected_result = snapshot.results.front().id;
    snapshot.can_generate = !view.source.empty() && view.phase != rimes::stream::Phase::Running;
}
} // namespace fcitx
