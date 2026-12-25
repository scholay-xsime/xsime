#include "session/protected_input.hpp"
#include "buffer_service.hpp"
#include <algorithm>
#include <fcitx-utils/utf8.h>
namespace fcitx {
namespace {
using rimes::morse::Sound;
const char* Name(Sound sound) {
    switch (sound) {
        case Sound::KeyDown: return "key_down";
        case Sound::KeyUp: return "key_up";
        case Sound::Letter: return "letter";
        case Sound::Reject: return "reject";
        case Sound::Shutdown: break;
    }
    return "shutdown";
}
std::uint32_t Physical(const Key& key) { return key.code() ? static_cast<std::uint32_t>(key.code()) : static_cast<std::uint32_t>(key.sym()); }
// Some toolkits report a held key as pairs of release and press. No person is
// this quick, so a release counts only when no press follows it.
constexpr double kRepeatGap = 0.015;
}
// The words keyed so far. The person's own blocks stay in the model as with 意识流输入.
struct BufferService::Morse {
    std::function<double()> clock;
    std::unique_ptr<rimes::morse::Workspace> workspace;
    std::unique_ptr<EventSourceTime> timer;
    std::string revision;
    std::optional<rimes::plugins::Lease> lease;
    std::optional<std::pair<std::uint32_t, double>> released; // waits for kRepeatGap
    double rejected_at = -1e9;
    bool open = false;
};
double BufferService::MorseNow() const { return morse_->clock(); }
void BufferService::BindMorse(std::function<double()> clock) {
    morse_ = std::make_shared<Morse>();
    morse_->clock = clock ? std::move(clock) : [] {
        return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    };
    // The window plays the tone: no sound device in the input method itself.
    morse_->workspace = std::make_unique<rimes::morse::Workspace>("standard", [this](Sound sound) {
        if (sound == Sound::Reject) morse_->rejected_at = MorseNow();
        WriteAll(rimes::runtime::Json{{"v", 1}, {"type", "sound"}, {"name", Name(sound)}}.dump());
    });
    derived_adapters_[rimes::morse::kPluginID] = {"buffer.write", {}, true};
}
bool BufferService::Keying() const { return morse_ && plugins_ && plugins_->SelectedBuffer() == rimes::morse::kPluginID; }
bool BufferService::MorseTakesKeys(InputContext* ic, bool composing) const { return !composing && Keying() && model_.captures(TokenFor(ic)); }
bool BufferService::MorseGranted() const {
    try { return morse_->lease && validate_ && validate_(*morse_->lease); }
    catch (const std::exception&) { return false; }
}
void BufferService::SynchronizeMorse() {
    if (!morse_) return;
    auto& workspace = *morse_->workspace;
    const bool hidden = model_.secure() || model_.password_field();
    if (morse_->lease && !MorseGranted()) { morse_->lease.reset(); morse_->revision.clear(); }
    if (!Keying()) { morse_->lease.reset(); morse_->revision.clear(); }
    else if (morse_->revision != configuration_revision_ || morse_->revision.empty()) try {
        const auto lease = plugins_->Authorize(rimes::morse::kPluginID, "buffer.write");
        const auto configuration = freeze_ ? freeze_(rimes::morse::kPluginID) : rimes::runtime::RequestConfiguration{};
        if (lease && validate_ && validate_(*lease) && configuration.revision == configuration_revision_) {
            morse_->lease = lease; morse_->revision = configuration.revision;
            workspace.SetTiming(configuration.plugin.at("timing").get<std::string>());
        }
    } catch (const std::exception&) { morse_->lease.reset(); }
    workspace.SetProtected(hidden);
    const bool open = morse_->lease.has_value() && model_.visible() && model_.capture_enabled() && !focus_suspended_;
    if (open != morse_->open) {
        // Another plug-in ends the words; a closed window or another field only ends the key.
        if (!morse_->lease) { morse_->released.reset(); workspace.SetSelected(false, MorseNow()); workspace.Reset(); }
        else if (open) workspace.SetSelected(true, MorseNow());
        else PauseMorse();
        morse_->open = open;
    } else if (!morse_->lease && !workspace.Words().empty()) { workspace.SetSelected(false, MorseNow()); workspace.Reset(); }
    ArmMorseTimer();
}
void BufferService::PauseMorse() {
    if (!morse_) return;
    SettleMorseRelease(MorseNow() + kRepeatGap);
    morse_->workspace->Pause(MorseNow());
}
void BufferService::SettleMorseRelease(double time) {
    if (!morse_->released || time < morse_->released->second + kRepeatGap) return;
    const auto [code, at] = *morse_->released;
    morse_->released.reset();
    morse_->workspace->KeyUp(code, at);
}
void BufferService::ArmMorseTimer() {
    auto due = morse_->workspace->NextDeadline();
    if (morse_->released) due = std::min(due.value_or(1e18), morse_->released->second + kRepeatGap);
    if (!due || !instance_) { if (morse_->timer) morse_->timer->setEnabled(false); return; }
    const auto wait = static_cast<std::uint64_t>(std::max(*due - MorseNow(), rimes::morse::Workspace::kMinimumWait) * 1e6);
    if (!morse_->timer)
        morse_->timer = instance_->eventLoop().addTimeEvent(CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + wait, 1000,
            [this](EventSourceTime* source, uint64_t) { source->setEnabled(false); MorseTick(); return true; });
    else { morse_->timer->setTime(now(CLOCK_MONOTONIC) + wait); morse_->timer->setOneShot(); }
}
void BufferService::MorseTick() {
    if (!morse_) return;
    SettleMorseRelease(MorseNow());
    morse_->workspace->Advance(MorseNow());
    Publish();
}
// Every key-up, also one that arrives in another field, or a tone would stay on.
bool BufferService::HandleMorseRelease(KeyEvent& event) {
    if (!morse_ || !event.isRelease()) return false;
    const auto code = Physical(event.rawKey());
    if (code == morse_space_) {
        if (!morse_->workspace->Tape(MorseNow()).pressed) { if (!morse_->workspace->KeyUp(code, MorseNow())) return false; }
        else morse_->released = {code, MorseNow()};
    } else if (!morse_->workspace->KeyUp(code, MorseNow())) return false;
    ArmMorseTimer();
    event.filterAndAccept();
    return true;
}
bool BufferService::HandleMorseKey(KeyEvent& event, bool composing) {
    if (event.isRelease() || composing) return false;
    const auto& key = event.rawKey();
    const auto code = Physical(key);
    const auto time = MorseNow();
    bool repeat = key.states().test(KeyState::Repeat);
    if (morse_->released && morse_->released->first == code && time < morse_->released->second + kRepeatGap) {
        morse_->released.reset(); repeat = true; // the key never came up
    }
    SettleMorseRelease(time + kRepeatGap);
    SynchronizeMorse();
    const bool backspace = IsBackspaceKey(key) || IsBackspaceKey(event.key());
    const bool space = key.sym() == FcitxKey_space;
    const bool shortcut = key.states().testAny(KeyStates{KeyState::Ctrl, KeyState::Alt, KeyState::Super});
    using Kind = rimes::morse::Workspace::Key;
    const bool taken = morse_->workspace->KeyDown(space ? Kind::Space : backspace ? Kind::Backspace : Kind::Other,
        code, repeat, shortcut, Key::keySymToUnicode(key.sym()), time);
    if (taken && space) morse_space_ = code;
    // Nothing to erase, select or paste here; the person's own blocks are out of sight and stay.
    const bool edits = backspace || (key.states().test(KeyState::Ctrl) &&
        (key.sym() == FcitxKey_a || key.sym() == FcitxKey_A || key.sym() == FcitxKey_v || key.sym() == FcitxKey_V));
    if (!taken && !edits) return false;
    Publish();
    event.filterAndAccept();
    return true;
}
bool BufferService::HandleMorseCommand(const rimes::buffer::Command& command) {
    using Op = rimes::buffer::CommandOp;
    switch (command.op) {
        case Op::RemoveLast: morse_->workspace->EraseOne(); break;
        case Op::Generate: morse_->workspace->Reset(); break;
        case Op::CopyResult: {
            const auto text = morse_->workspace->OutputText();
            if (!text.empty() && !morse_->workspace->Incomplete())
                WriteAll(rimes::runtime::Json{{"v", 1}, {"type", "copy_result"}, {"id", command.id}, {"text", text}}.dump());
            break;
        }
        case Op::SelectAll: case Op::Paste: case Op::SetInsertion: case Op::ReturnToEdit: case Op::CancelGeneration: case Op::SelectResult: break;
        default: return false;
    }
    Publish();
    return true;
}
bool BufferService::CanDeliverMorse() const {
    auto* target = LiveTarget();
    return target && model_.visible() && model_.capture_enabled() && !model_.secure() && !model_.password_field() &&
        !ProtectedInput(target->capabilityFlags()) && model_.preedit().empty() && !delivery_conflict_ && MorseGranted() &&
        (!morse_->workspace->Deliverable().empty() || morse_->workspace->Incomplete());
}
bool BufferService::DeliverMorse(bool all) {
    SynchronizeMorse();
    if (!CanDeliverMorse()) return false;
    auto& workspace = *morse_->workspace;
    auto* const target = LiveTarget();
    const auto epoch = focus_epoch_;
    SettleMorseRelease(MorseNow() + kRepeatGap);
    bool sent = false, drained = false;
    if (workspace.PrepareDelivery(MorseNow())) for (const auto& word : workspace.Deliverable()) {
        const auto generation = workspace.Generation();
        if (!CanDeliverMorse() || LiveTarget() != target || focus_epoch_ != epoch) break;
        try { target->commitString(word.text); }
        catch (const std::exception&) { delivery_conflict_ = true; break; }
        sent = true;
        if (!workspace.Consume({word.id}, generation, &drained)) { delivery_conflict_ = true; break; }
        if (!all) break;
    }
    if (drained && model_.empty() && model_.close_after_last()) CloseAndPause();
    else Publish();
    return sent;
}
void BufferService::ShowMorse(rimes::buffer::Snapshot& snapshot) {
    const auto& workspace = *morse_->workspace;
    snapshot.blocks.clear(); snapshot.auto_send_progress.clear();
    snapshot.results.clear(); snapshot.result_blocks.clear(); snapshot.selected_result.clear();
    snapshot.staged_text.clear();
    snapshot.insertion_index = 0;
    snapshot.can_generate = false;
    if (model_.secure() || model_.password_field()) return;
    const auto text = workspace.OutputText();
    const bool ready = !text.empty() && !workspace.Incomplete();
    snapshot.empty = text.empty();
    snapshot.phase = ready ? rimes::buffer::DerivedPhase::Ready : rimes::buffer::DerivedPhase::Idle;
    snapshot.message = ready ? "" : workspace.Status();
    if (!text.empty()) {
        snapshot.results.push_back({"morse-words", text, 0, ready});
        snapshot.selected_result = "morse-words";
        const auto& words = workspace.Words();
        for (std::size_t at = 0; at < words.size(); ++at) {
            if (words[at].text.empty()) continue;
            if (snapshot.result_blocks.size() < 200) snapshot.result_blocks.push_back({"morse-" + std::to_string(words[at].id), words[at].text, rimes::buffer::Origin::Local, 0});
            else snapshot.result_blocks.back().text += words[at].text;
        }
    }
    snapshot.morse.shown = true;
    snapshot.morse.tape = workspace.Tape(MorseNow());
    snapshot.morse.dash_threshold = workspace.CurrentTiming().dash_threshold;
    snapshot.morse.rejected_until = morse_->rejected_at + rimes::morse::kRejectedSeconds;
}
} // namespace fcitx
