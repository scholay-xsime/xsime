#include "buffer_hotkey_config.hpp"
#include "official_features.hpp"
#include "runtime.hpp"

#include <algorithm>

// 意识流输入 in the Buffer. The rules are the shared stream::Session; this file
// gives it keys, a clock, the connector and the way into the text field. The
// draft of the other Buffer modes stays untouched beside it. Everything here
// runs under Runtime's mutex except the connector itself.
namespace rimes::windows::workbench {
using core::Json;

bool Runtime::StreamSelected() const { return ai_mode_ && ai_plugin_ == official::kStream; }

void Runtime::ApplyStream(stream::Step step) {
  for (const auto& action : step.actions) {
    if (action.kind == stream::Action::Kind::Cancel) {
      for (auto& worker : stream_workers_) if (worker.request == action.request) worker.thread.request_stop();
    } else if (action.kind == stream::Action::Kind::StartAI) {
      StartStream(action);
    }
  }
  if (step.changed) Changed();
}

void Runtime::StartStream(const stream::Action& action) {
  Settings effective;
  const auto grant = plugins_.Grant(official::kStream);
  const auto connector = StreamConnectorPlugin();
  const auto connector_grant = connector.empty() ? std::string{} : plugins_.Grant(connector);
  if (stopping_ || grant.empty() || (!connector.empty() && connector_grant.empty()) ||
      !EffectiveGenerationSettings(false, &effective)) {
    ApplyStream(stream_.AIFailed(action.request, stream::Error::Unavailable, "请先在设置 > 连接器中配置该插件的模型。", StreamNow()));
    return;
  }
  Generation job;
  job.id = action.request; job.settings_revision = settings_.revision;
  job.plugin_id = official::kStream; job.plugin_grant = grant;
  job.connector_id = connector; job.connector_grant = connector_grant;
  job.instruction = stream::SystemPrompt(action.maximum);
  job.source = action.prompt;
  if (connector == official::kCodex) { job.model = settings_.chatgpt_model; job.effort = settings_.chatgpt_effort; }
  if (connector == official::kClaude) { job.model = settings_.claude_model; job.effort = settings_.claude_effort; }
  if (connector.empty()) {
    try { job.request_body = stream::RequestBody(effective.model, action.prompt, action.maximum); } catch (...) {}
  }
  stream_workers_.push_back({action.request, false, {}});
  auto& worker = stream_workers_.back();
  worker.thread = std::jthread([this, &worker, effective, job, maximum = action.maximum](std::stop_token stop) mutable {
    const auto request = job.id;
    std::string answer, error;
    std::vector<stream::Block> shown;
    const auto allowed = [&] {
      return !stopping_ && !stop.stop_requested() && plugins_.Grant(job.plugin_id) == job.plugin_grant &&
          (job.connector_id.empty() || plugins_.Grant(job.connector_id) == job.connector_grant);
    };
    const auto show = [&](std::string text) {
      if (text.size() > stream::kMaximumAnswerBytes) return false;
      answer = std::move(text);
      const auto readings = stream::PartialReadings(answer, maximum);
      std::lock_guard lock(mutex_);
      if (!allowed()) return false;
      for (const auto& reading : readings) {
        if (std::find(shown.begin(), shown.end(), reading) == shown.end())
          ApplyStream(stream_.AIReading(request, reading, StreamNow()));
      }
      shown = readings;
      return true;
    };
    const auto cancelled = [&] { std::lock_guard lock(mutex_); return !allowed(); };
    const Settings config = effective;
    job.snapshot = show;
    job.progress = [&](bool summary, const std::string& text) {
      std::lock_guard lock(mutex_);
      if (!allowed()) return false;
      if (!summary) ApplyStream(stream_.AIActivity(request, text));
      return true;
    };
    bool ok = false;
    std::vector<stream::Block> readings;
    auto failure = stream::Error::Failed;
    try {
      ok = generate_(config, job, [&](const std::string& text) { return show(answer + text); }, cancelled, &error);
      if (ok) readings = stream::DecodeReadings(answer, maximum);
    } catch (const stream::Failure& problem) { ok = false; failure = problem.code; error.clear(); }
    catch (...) { ok = false; error.clear(); }
    std::lock_guard lock(mutex_);
    // A request that was cancelled is no longer known to the session, which
    // ignores this. A withdrawn permission must not leave it waiting.
    if (ok && allowed()) ApplyStream(stream_.AIFinished(request, readings, StreamNow()));
    else if (!stopping_) ApplyStream(stream_.AIFailed(request, failure, error, StreamNow()));
    worker.done = true; // last: Tick may join this thread from now on
  });
}

std::string Runtime::StreamConnectorPlugin() const {
  const auto& kind = settings_.stream_connector;
  return kind == kCodexKind ? official::kCodex : kind == kClaudeKind ? official::kClaude : "";
}

// The session learns here what it may use. Nothing changes under a delivery.
void Runtime::SyncStream() {
  if (!StreamSelected() || model_.Pending()) return;
  RefreshReadinessLocked(false);
  const auto readiness = GenerationReadinessLocked(false);
  const auto connector = StreamConnectorPlugin();
  const auto grant = connector.empty() ? std::string("api") : plugins_.Grant(connector);
  stream::Settings next;
  next.candidates = settings_.stream_candidates;
  next.pace = stream::ParsePace(settings_.stream_pace);
  if (grant.empty()) next.ai_unavailable = connector == official::kCodex ? "请先在设置 > 插件中启用 ChatGPT。" : "请先在设置 > 插件中启用 Claude。";
  else if (!readiness.ready) next.ai_unavailable = readiness.message;
  next.engine_name = connector == official::kCodex ? "ChatGPT" : connector == official::kClaude ? "Claude" : "AI";
  next.delivery_key = Utf8(ShortcutTitle(settings_.send_key, settings_.send_modifiers));
  const auto identity = grant + "\n" + std::to_string(settings_.revision) + "\n" + settings_.stream_connector +
      "\n" + std::to_string(next.candidates) + "\n" + settings_.stream_pace + "\n" + next.delivery_key +
      "\n" + next.ai_unavailable.value_or("\t");
  if (identity == stream_identity_) return;
  stream_identity_ = identity;
  ApplyStream(stream_.Configure(std::move(next), StreamNow()));
}

// What was typed belongs to the text field it was typed for.
void Runtime::CheckStream() {
  if (model_.Pending()) return;
  const bool elsewhere = stream_target_ && model_.bound && stream_target_ != model_.bound;
  if ((!StreamSelected() || !model_.visible || elsewhere) && (!stream_.Raw().empty() || stream_target_)) {
    stream_target_ = {}; stream_held_.clear();
    const auto step = stream_.Invalidate();
    for (const auto& action : step.actions)
      for (auto& worker : stream_workers_) if (worker.request == action.request) worker.thread.request_stop();
  }
  if (!StreamSelected()) stream_identity_.clear();
  const bool arrows = StreamSelected() && model_.visible && model_.capture && stream_.OwnsNavigation();
  if (arrows == stream_arrows_) return;
  stream_arrows_ = arrows;
  for (auto& [id, entry] : sessions_) {
    (void)id;
    std::erase_if(entry.events, [](const Json& e) { return e.value("kind", "") == "buffer_arrows"; });
    if (!arrows || entry.target == model_.bound)
      entry.events.push_back({{"kind", "buffer_arrows"}, {"enabled", arrows}});
  }
  event_.notify_all();
}

void Runtime::TickStream() {
  std::erase_if(stream_workers_, [](const auto& worker) { return worker.done; });
  if (!StreamSelected()) return;
  SyncStream();
  if (!model_.Pending()) ApplyStream(stream_.Tick(StreamNow()));
}

void Runtime::StreamInsert(const std::string& text, bool direct) {
  if (model_.Pending()) { // waits for the answer about the text being sent
    if (stream_held_.size() + text.size() <= stream::kMaximumRawBytes) stream_held_ += text;
    return;
  }
  SyncStream();
  if (!stream_target_) stream_target_ = model_.bound;
  const auto now = StreamNow();
  if (direct && text == " ") ApplyStream(stream_.Space(now));
  else if (direct && text == ",") ApplyStream(stream_.Comma(now));
  else if (direct && text.size() == 1) ApplyStream(stream_.Type(text.front(), now));
  else ApplyStream(stream_.Insert(text, now));
  ++model_.revision; // keeps the caret in view
}

std::optional<bool> Runtime::StreamKey(const core::KeyEvent& key, bool down, bool composing, bool send) {
  if (composing || (!send && key.virtual_key == VK_ESCAPE)) return std::nullopt;
  const auto now = StreamNow();
  if (send) {
    if (down && !(key.event_flags & static_cast<unsigned>(core::KeyEventFlags::kRepeat))) {
      return_held_ = true; return_key_ = key.virtual_key; return_target_ = model_.bound;
      return_progress_ = false; pressed_at_ = clock_(); return_sent_ = true;
      if (!model_.Pending() && !model_.uncertain) {
        SyncStream();
        const auto step = stream_.Return(now);
        // Not handled: the reading is confirmed and this press sends it.
        return_sent_ = step.handled || stream_.Deliverable().empty();
        ApplyStream(step);
      }
      return_progress_ = !return_sent_;
      Changed();
    }
    return true;
  }
  if (core::HasHostCommandModifier(key.modifiers)) return false;
  const bool shift = (key.modifiers & static_cast<unsigned>(core::KeyModifiers::kShift)) != 0;
  switch (key.virtual_key) {
    case VK_UP: case VK_DOWN:
      if (shift || !stream_.OwnsNavigation()) return false;
      if (down && !model_.Pending()) ApplyStream(stream_.Move(key.virtual_key == VK_UP ? -1 : 1));
      return true;
    case VK_LEFT: case VK_RIGHT: case VK_HOME: case VK_END: case VK_DELETE: case VK_RETURN:
      return true;
    case VK_BACK:
      if (down && model_.Pending()) {
        while (!stream_held_.empty() && (static_cast<unsigned char>(stream_held_.back()) & 0xc0) == 0x80) stream_held_.pop_back();
        if (!stream_held_.empty()) stream_held_.pop_back();
      } else if (down) { ApplyStream(stream_.Backspace(now)); ++model_.revision; Changed(); }
      return true;
    case VK_SPACE:
      if (down) StreamInsert(" ", true);
      return true;
    default: return false;
  }
}

std::optional<Delivery> Runtime::SendStream(bool all) {
  if (model_.Pending()) return {};
  SyncStream(); CheckStream();
  ApplyStream(stream_.PrepareDelivery());
  const auto segments = stream_.Deliverable();
  if (segments.empty() || plugins_.Grant(official::kStream).empty()) return {};
  const auto generation = stream_.Generation();
  const auto segment = stream_.DeliverySegment(segments.front().id, generation);
  if (!segment) return {};
  auto delivery = model_.SendText({segment->id, segment->text, {}, false, true});
  if (delivery) stream_delivery_ = StreamDelivery{delivery->request, segment->id, generation, all};
  return delivery;
}

// Called after the model has settled its acknowledgement.
void Runtime::StreamDelivered(std::uint64_t request, bool accepted) {
  if (!stream_delivery_ || stream_delivery_->request != request) return;
  const auto sent = *stream_delivery_;
  stream_delivery_.reset();
  bool drained = false;
  if (accepted) {
    auto step = stream_.Delivered({sent.segment}, sent.generation);
    drained = step.drained;
    ApplyStream(std::move(step));
  }
  if (drained) stream_target_ = {};
  if (const auto held = std::exchange(stream_held_, {}); !held.empty()) {
    StreamInsert(held, false);
  } else if (accepted && drained && settings_.close_after_send && model_.visible && model_.preedit.empty()) {
    model_.Close(); CaptureChanged();
  } else if (accepted && sent.all && !drained) {
    Queue(SendStream(true));
  }
}

bool Runtime::StreamDeliveryCurrent(std::uint64_t request) const {
  if (!stream_delivery_ || stream_delivery_->request != request) return true;
  return stream_.DeliverySegment(stream_delivery_->segment, stream_delivery_->generation).has_value();
}

Json Runtime::CopyStreamTicket() const {
  std::string text;
  for (const auto& segment : stream_.Deliverable()) text += segment.text;
  if (text.empty() || !model_.visible || model_.Pending() || model_.uncertain || !model_.preedit.empty()) return {};
  return {{"revision", model_.revision}, {"generation", stream_.Generation()}, {"text", text},
          {"session", model_.bound.session}, {"context", model_.bound.context}, {"capture", model_.capture}};
}

void Runtime::ShowStream(Json* snapshot) const {
  const auto view = stream_.View();
  const bool ready = !stream_.Deliverable().empty();
  auto& out = *snapshot;
  Json rows = Json::array(), selected = Json::array();
  std::string text;
  for (const auto& row : view.rows) {
    Json chips = Json::array();
    bool chosen = false;
    for (const auto& chip : row) {
      chips.push_back({{"id", chip.id}, {"text", chip.text}, {"ordinal", chip.ordinal}, {"selected", chip.selected},
                       {"old", chip.retained_tail.has_value()}});
      chosen = chosen || chip.selected;
    }
    if (chosen || rows.empty()) { selected = chips; text.clear(); for (const auto& chip : row) text += chip.text; }
    rows.push_back(std::move(chips));
  }
  out["source"] = view.source;
  out["source_blocks"] = view.source.empty() ? Json::array() : Json::array({{{"id", 1}, {"text", view.source}, {"age_ms", 0}}});
  out["insertion"] = view.source.empty() ? 0 : 1;
  out["selected"] = view.source_selected;
  out["result"] = text; out["result_blocks"] = selected;
  out["preview"] = ""; out["stream_blocks"] = Json::array(); out["reasoning_summary"] = "";
  out["complete_result"] = ready;
  out["busy"] = view.phase == stream::Phase::Running;
  out["generation_ready"] = view.phase != stream::Phase::Unavailable;
  out["generation_unavailable"] = view.message;
  out["ai_text"] = !view.rows.empty();
  if (!model_.Pending() && !model_.uncertain) out["status"] = view.status;
  out["stream"] = {{"rows", std::move(rows)}, {"status", out["status"]}, {"candidates", settings_.stream_candidates},
                   {"pace", std::string(stream::PaceName(stream::ParsePace(settings_.stream_pace)))}};
}

bool Runtime::SetStreamChoices(unsigned candidates, const std::string& pace) {
  std::lock_guard lock(mutex_);
  if (stopping_ || !settings_valid_ || !ValidStreamChoices(candidates, pace)) return false;
  auto next = settings_; next.stream_candidates = candidates; next.stream_pace = pace;
  std::string error;
  if (!SaveSettings(next, &error)) { model_.status = error; Changed(); return false; }
  settings_ = std::move(next); SyncStream(); Changed(); return true;
}
}  // namespace rimes::windows::workbench
