#pragma once
#include "provider.hpp"

#include <array>
#include <filesystem>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace rimes::windows::workbench {
// The choices of the Mac's Claude channel.
struct ClaudeModelChoice { const char* id; const wchar_t* title; };
inline constexpr std::array<ClaudeModelChoice, 4> kClaudeModels = {{
    ClaudeModelChoice{"claude-opus-5-5", L"Claude Opus 5.5"}, {"opus", L"Opus"},
    {"sonnet", L"Sonnet"}, {"haiku", L"Haiku"}}};
inline constexpr std::array<std::string_view, 5> kClaudeEfforts = {"low", "medium", "high", "xhigh", "max"};
inline bool ValidClaudeModel(std::string_view model) {
  for (const auto& choice : kClaudeModels) if (model == choice.id) return true;
  return false;
}
inline bool ValidClaudeEffort(std::string_view effort) {
  for (const auto value : kClaudeEfforts) if (value == effort) return true;
  return false;
}

// Reads the CLI's stream of JSON lines. Only a successful final record gives
// text; tools, a second session or an unknown block end the request. Reasoning
// is reported as activity, never as text.
class ClaudeStream {
 public:
  static constexpr std::size_t kWireLimit = 1024 * 1024, kLineLimit = 512 * 1024, kTextLimit = 256 * 1024;
  using Report = std::function<bool(const std::string&)>;
  // `text` gets the whole answer so far, `activity` a line for the status.
  ClaudeStream(std::string model, Report text, Report activity)
      : model_(std::move(model)), on_text_(std::move(text)), on_activity_(std::move(activity)) {}

  bool Feed(std::string_view bytes) {
    if (failed_ || bytes.size() > kWireLimit - total_) return Fail();
    total_ += bytes.size();
    pending_.append(bytes);
    for (std::size_t end = 0; (end = pending_.find('\n')) != std::string::npos;) {
      const auto line = pending_.substr(0, end);
      pending_.erase(0, end + 1);
      if (line.size() > kLineLimit || !Record(line)) return Fail();
    }
    return pending_.size() <= kLineLimit || Fail();
  }
  bool Finish() {
    if (failed_) return false;
    const auto line = std::move(pending_);
    pending_.clear();
    return (line.empty() || Record(line)) && started_ && done_ && !final_.empty();
  }
  const std::string& Text() const { return final_; }

 private:
  bool Fail() { failed_ = true; return false; }
  bool Say(const char* text) { return !on_activity_ || on_activity_(text); }
  static bool TextBlock(const std::string& kind) {
    return kind == "text" || kind == "thinking" || kind == "redacted_thinking";
  }
  bool Record(const std::string& line) {
    using core::Json;
    if (line.find_first_not_of(" \r\t") == std::string::npos) return true;
    try {
      std::vector<std::set<std::string>> keys;
      const auto value = Json::parse(line, [&](int depth, Json::parse_event_t event, Json& item) {
        if (depth > 32) throw std::runtime_error("depth");
        if (event == Json::parse_event_t::object_start) keys.emplace_back();
        else if (event == Json::parse_event_t::object_end) keys.pop_back();
        else if (event == Json::parse_event_t::key && !keys.back().insert(item.get<std::string>()).second)
          throw std::runtime_error("duplicate key");
        return true;
      });
      const auto type = value.at("type").get<std::string>();
      if (value.contains("session_id")) {
        const auto id = value.at("session_id").get<std::string>();
        if (id.empty() || id.size() > 256 || (!session_.empty() && session_ != id)) return false;
        session_ = id;
      }
      if (type == "system") {
        const auto subtype = value.value("subtype", "");
        if (subtype == "api_retry") return Say("Claude 正在重试…");
        if (subtype != "init") return true;
        if (started_ || done_) return false;
        for (const auto* key : {"tools", "mcp_servers"})
          if (value.contains(key) && (!value.at(key).is_array() || !value.at(key).empty())) return false;
        if (value.contains("permissionMode") && value.at("permissionMode") != "dontAsk") return false;
        if (model_.starts_with("claude-") && value.contains("model") && value.at("model") != model_) return false;
        started_ = true;
        return Say("已连接 Claude…");
      }
      if (type == "rate_limit_event") return Say("Claude 接近用量限制…");
      if (type == "stream_event") {
        if (!started_ || done_) return false;
        const auto& event = value.at("event");
        const auto kind = event.at("type").get<std::string>();
        if (kind == "content_block_start") {
          const auto block = event.at("content_block").at("type").get<std::string>();
          return TextBlock(block) && Say(block == "text" ? "Claude 正在组织回复…" : "Claude 正在思考…");
        }
        if (kind != "content_block_delta") return true;
        const auto& delta = event.at("delta");
        const auto part = delta.at("type").get<std::string>();
        if (part == "thinking_delta" || part == "signature_delta") return true;
        if (part != "text_delta") return false;
        const auto text = delta.at("text").get<std::string>();
        if (text.find('\0') != std::string::npos || text.size() > kTextLimit - so_far_.size()) return false;
        so_far_ += text;
        return text.empty() || !on_text_ || on_text_(so_far_);
      }
      if (type == "assistant") {
        if (!started_ || done_) return false;
        for (const auto& block : value.at("message").at("content"))
          if (!TextBlock(block.at("type").get<std::string>())) return false;
        return true;
      }
      if (type == "result") {
        if (!started_ || done_ || value.value("is_error", false) || value.value("subtype", "") != "success") return false;
        final_ = value.contains("structured_output") ? value.at("structured_output").dump()
                                                     : value.at("result").get<std::string>();
        if (final_.empty() || final_.size() > kTextLimit || final_.find('\0') != std::string::npos) return false;
        return done_ = true;
      }
      return type != "error" && type != "control_request" && type != "user";
    } catch (...) { return false; }
  }

  std::string model_, session_, pending_, so_far_, final_;
  Report on_text_, on_activity_;
  std::size_t total_ = 0;
  bool started_ = false, done_ = false, failed_ = false;
};

// True when the CLI's own help declares the option, not merely mentions it.
bool ClaudeDeclares(std::string_view help, std::string_view option);
std::vector<std::wstring> ClaudeTextArguments(const std::string& model, const std::string& effort);
std::filesystem::path ResolveClaude(const std::string& override_path);
// Whether the CLI can be used: its options, then its own login.
struct ClaudeState { bool ready = false, supported = false; };
ClaudeState CheckClaude(const std::filesystem::path& executable, const std::function<bool()>& cancelled);
bool LoginClaude(const std::filesystem::path& executable, const std::function<bool()>& cancelled, std::string* error);
bool RunClaudeText(const std::filesystem::path& executable, const std::vector<std::wstring>& arguments,
                   const std::string& input, const Generation& job,
                   const std::function<bool(const std::string&)>& snapshot,
                   const std::function<bool()>& cancelled, std::string* error, unsigned timeout_ms = 120000);
bool GenerateClaude(const Settings&, const Generation&,
                    const std::function<bool(const std::string&)>&,
                    const std::function<bool()>&, std::string*);
}  // namespace rimes::windows::workbench
