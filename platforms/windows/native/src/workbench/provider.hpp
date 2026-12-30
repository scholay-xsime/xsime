#pragma once
#include <Windows.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include "model.hpp"
#include "../core/control.hpp"
#include <map>
namespace rimes::windows::workbench {
struct ConnectionProfile {
  std::string id, name, kind = "openai-compatible", base_url, model, executable;
  std::string documentation_url;
};
struct Settings {
  std::vector<ConnectionProfile> connections;
  std::string active_connection;
  // Who chose the text AI in use: nobody, the user another one ("own"), or
  // 犀术AI ("service"), which comes back with the next sign-in.
  std::string text_ai_choice;
  // What was in use when 犀术AI came, and is again when it goes.
  std::string connection_before_service;
  unsigned buffer_width = 760, send_hold_ms = 600;
  bool follow_system_theme = false;
  bool align_to_input_box = true, reset_on_app_switch = false;
  bool gateway_enabled = true;
  unsigned candidate_width = 460, candidate_height = 34, candidate_label_size = 10;
  bool chord_enabled = false;
  unsigned chord_interval_ms = 50;
  core::Json chord_profile; // Applied portable keymap snapshot, never a draft.
  bool imported_scheme = false;  // Runtime-only; never persisted to settings.json.
  std::string input_scope = "builtin"; // Package identity, runtime-only.
  core::Json input_options = core::Json::object();
  std::map<std::string, bool> InputOptionsFor(const std::string& id) const {
    const auto scope = input_scope + ":" + id;
    std::map<std::string, bool> result;
    if (input_options.is_object() && input_options.contains(scope) && input_options.at(scope).is_object())
      for (const auto& [key, value] : input_options.at(scope).items()) if (value.is_boolean()) result[key] = value.get<bool>();
    return result;
  }
  std::uint64_t revision = 1;
  std::string schema = "rime_ice", base_url, model, target_language = "English";
  std::string ai_connector = "openai-compatible", codex_path, codex_model;
  std::string chatgpt_model = "gpt-6-sol", chatgpt_effort = "medium";
  // The connector's own program and model, then the Buffer plug-in's choices.
  std::string claude_path, claude_cli_model;
  std::string claude_model = "claude-opus-5-5", claude_effort = "medium";
  // Which connector polishes and writes formulas; empty is the current one.
  std::string polisher_connector, latex_connector, reference_connector;
  std::string reference_style = "gbt7714", morse_speed = "standard";
  // 意识流输入 asks often, so it keeps its own connector like on the Mac.
  std::string stream_connector = "openai-compatible", stream_pace = "balanced";
  unsigned stream_candidates = 5;
  std::string translation_provider = "local";
  std::string source_language = "Chinese";
  bool translation_speech = false;
  unsigned auto_send_seconds = 0;
  bool close_after_send = true;
  // Persisted appearance colorway: night|day|quiet|rasta. Default night.
  std::string theme = "night";
  bool ascii = false, traditional = false, ascii_punctuation = false;
  unsigned candidate_count = 9;
  bool vertical_candidates = false;
  unsigned font_size = 16, hotkey_modifiers = MOD_ALT | MOD_SHIFT,
           hotkey_key = 'B';
  unsigned send_modifiers = MOD_ALT | MOD_SHIFT, send_key = VK_RETURN;
  unsigned previous_plugin_modifiers = MOD_ALT | MOD_SHIFT, previous_plugin_key = VK_UP;
  unsigned next_plugin_modifiers = MOD_ALT | MOD_SHIFT, next_plugin_key = VK_DOWN;
  unsigned settings_modifiers = MOD_ALT | MOD_SHIFT, settings_key = 'S';
  unsigned capsule_modifiers = MOD_ALT | MOD_SHIFT, capsule_key = 'C';
  unsigned capture_modifiers = MOD_ALT | MOD_SHIFT, capture_key = '4';
};
inline constexpr const char* kCodexKind = "codex-cli";
inline constexpr const char* kClaudeKind = "claude-code-cli";
inline constexpr const char* kApiKind = "openai-compatible";
// 犀术AI among the connections. An ordinary one without a key to every reader of
// the settings, also to an earlier version; the account answers for it. Its
// identity never changes, so a choice made once finds it again.
inline constexpr const char* kServiceAiConnection = "xsime-ai";
inline constexpr const char* kServiceAiName = "犀术AI";
inline bool AsksServiceAi(const Settings& settings) {
  return settings.ai_connector == kApiKind && settings.active_connection == kServiceAiConnection;
}
inline bool ConnectorKind(const std::string& kind) {
  return kind == kCodexKind || kind == kClaudeKind || kind == kApiKind;
}
inline bool ValidStreamChoices(unsigned candidates, const std::string& pace) {
  return candidates >= 1 && candidates <= 5 && (pace == "fast" || pace == "balanced" || pace == "stable");
}
void MigrateConnections(Settings* settings);
// Brings the connections in line with what the account's service offers: an
// address, or nothing. 犀术AI becomes the text AI in use only where no other one
// is: `in_use` says whether the current one is ready although nobody chose it,
// or nothing where that could not be found out. True when something changed.
bool SyncServiceAi(Settings* settings, const std::optional<std::string>& offer, std::optional<bool> in_use);
// Settings that come back from an editor say nothing about 犀术AI: it stays as it
// is in `current`, whatever the editor had read before.
void KeepServiceAi(const Settings& current, Settings* edited);
bool SelectConnection(Settings* settings, const std::string& id);
bool ValidConnections(const Settings& settings);
std::string EffectiveTheme(const Settings& settings);
std::string CredentialIdentity(const Settings& settings);
std::wstring Wide(const std::string& text);
std::string Utf8(const std::wstring& text);
bool LoadSettings(Settings* value, std::string* error);
bool ValidSettings(const Settings& value);
bool ValidBufferShortcuts(const Settings& value);
bool SaveSettings(const Settings& value, std::string* error);
bool SaveSecret(const std::wstring& key, const std::string& endpoint,
                std::string* error, const std::string& identity = "");
bool HasSecret();
bool SaveConnectionSecrets(const Settings&, const std::map<std::string, std::wstring>&, std::string*);
// Internal dependency seam used by the loopback transport tests; no UI supplies
// a key here.
bool GenerateWithKey(const Settings& config, const Generation& job,
                     std::wstring key,
                     const std::function<bool(const std::string&)>& chunk,
                     const std::function<bool()>& cancelled,
                     std::string* error);
bool GenerateAPI(const Settings& config, const Generation& job,
                 const std::function<bool(const std::string&)>& chunk,
                 const std::function<bool()>& cancelled, std::string* error);
// Common text-connector seam. Both transports obey the frozen Generation and
// cancellation contract; only Runtime may publish or deliver their output.
bool GenerateText(const Settings& config, const Generation& job,
                  const std::function<bool(const std::string&)>& chunk,
                  const std::function<bool()>& cancelled, std::string* error);
using TextGenerator = std::function<bool(const Settings&, const Generation&, const std::function<bool(const std::string&)>&,
                                         const std::function<bool()>&, std::string*)>;
// The same with somebody who asks 犀术AI. Without one it cannot be asked.
bool GenerateTextWith(const TextGenerator& service_ai, const Settings& config, const Generation& job,
                      const std::function<bool(const std::string&)>& chunk,
                      const std::function<bool()>& cancelled, std::string* error);
}  // namespace rimes::windows::workbench
