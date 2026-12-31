#include "claude_cli.hpp"
#include "codex_cli.hpp"

#include <sstream>

namespace rimes::windows::workbench {
using core::Json;

bool ClaudeDeclares(std::string_view help, std::string_view option) {
  std::istringstream lines{std::string(help)};
  std::string line;
  while (std::getline(lines, line)) {
    const auto start = line.find_first_not_of(" \t\r");
    if (start == std::string::npos || line[start] != '-') continue;
    line.erase(0, start);
    line.resize((std::min)({line.size(), line.find('\t'), line.find("  ")}));
    for (auto& c : line) if (c == ',') c = ' ';
    std::istringstream words(line);
    std::string word;
    while (words >> word) if (word.substr(0, word.find('=')) == option) return true;
  }
  return false;
}

std::vector<std::wstring> ClaudeTextArguments(const std::string& model, const std::string& effort) {
  // The same request as on the Mac: no tools, no settings, no saved session.
  std::vector<std::wstring> out{L"--print", L"--verbose", L"--output-format", L"stream-json",
      L"--include-partial-messages", L"--tools", L"", L"--disable-slash-commands", L"--safe-mode",
      L"--strict-mcp-config", L"--no-session-persistence", L"--permission-mode", L"dontAsk", L"--no-chrome"};
  if (ValidClaudeModel(model)) { out.push_back(L"--model"); out.push_back(Wide(model)); }
  if (ValidClaudeEffort(effort)) { out.push_back(L"--effort"); out.push_back(Wide(effort)); }
  return out;
}

std::filesystem::path ResolveClaude(const std::string& override_path) {
  // The installers put a link next to the program; the program itself is used.
  const auto program = [](const std::filesystem::path& path) -> std::filesystem::path {
    std::error_code error;
    if (!path.is_absolute() || !std::filesystem::exists(path, error)) return {};
    const auto real = std::filesystem::canonical(path, error);
    return !error && ValidConnectorExecutable(real) ? real : std::filesystem::path{};
  };
  if (!override_path.empty()) {
    const auto chosen = program(Wide(override_path));
    if (chosen.empty()) throw std::runtime_error("Configure an absolute claude.exe path.");
    return chosen;
  }
  const auto known = [&](const wchar_t* variable, const wchar_t* rest) {
    const auto base = ProcessEnvironment(variable);
    return base.empty() ? std::filesystem::path{} : program(std::filesystem::path(base) / rest);
  };
  for (const auto& path : {known(L"USERPROFILE", L".local/bin/claude.exe"),
           known(L"LOCALAPPDATA", L"Microsoft/WinGet/Links/claude.exe"),
           known(L"APPDATA", L"npm/node_modules/@anthropic-ai/claude-code/bin/claude.exe")})
    if (!path.empty()) return path;
  for (const auto& directory : SearchDirectories()) {
    const auto path = program(directory / L"claude.exe");
    if (!path.empty()) return path;
  }
  throw std::runtime_error("Claude Code CLI not found.");
}

namespace {
bool Capture(const std::filesystem::path& executable, const std::vector<std::wstring>& arguments,
             const std::function<bool()>& cancelled, std::size_t limit, unsigned timeout, std::string* text) {
  std::string error;
  const ConnectorWorkspace workspace(L"rimes-claude-");
  return RunConnectorProcess(executable, arguments, workspace.path, {}, [&](std::string_view bytes) {
    if (text->size() + bytes.size() > limit) return false;
    text->append(bytes);
    return true;
  }, cancelled, &error, timeout);
}
}  // namespace

ClaudeState CheckClaude(const std::filesystem::path& executable, const std::function<bool()>& cancelled) {
  ClaudeState state;
  std::string help, status;
  if (!Capture(executable, {L"--help"}, cancelled, 128 * 1024, 15000, &help)) return state;
  for (const auto* option : {"--print", "--verbose", "--output-format", "--include-partial-messages", "--tools",
           "--disable-slash-commands", "--safe-mode", "--strict-mcp-config", "--no-session-persistence",
           "--permission-mode", "--no-chrome"})
    if (!ClaudeDeclares(help, option)) return state;
  state.supported = true;
  // The answer names the account. Only "logged in" leaves this function.
  if (!Capture(executable, {L"auth", L"status", L"--json"}, cancelled, 4096, 15000, &status)) return state;
  try { state.ready = Json::parse(status).value("loggedIn", false); } catch (...) {}
  return state;
}

bool LoginClaude(const std::filesystem::path& executable, const std::function<bool()>& cancelled, std::string* error) {
  const ConnectorWorkspace workspace(L"rimes-claude-");
  return RunConnectorProcess(executable, {L"auth", L"login", L"--claudeai"}, workspace.path, {},
      [](std::string_view) { return true; }, cancelled, error, 300000);
}

bool RunClaudeText(const std::filesystem::path& executable, const std::vector<std::wstring>& arguments,
                   const std::string& input, const Generation& job,
                   const std::function<bool(const std::string&)>& snapshot,
                   const std::function<bool()>& cancelled, std::string* error, unsigned timeout_ms) {
  const ConnectorWorkspace workspace(L"rimes-claude-");
  ClaudeStream stream(job.model, snapshot, [&](const std::string& text) { return !job.progress || job.progress(false, text); });
  const bool ran = RunConnectorProcess(executable, arguments, workspace.path, input,
      [&](std::string_view bytes) { return stream.Feed(bytes); }, cancelled, error, timeout_ms);
  if (ran && stream.Finish() && snapshot(stream.Text()) && !cancelled()) return true;
  if (error) *error = "Claude 请求未完成，原文已保留。";
  return false;
}

bool GenerateClaude(const Settings& config, const Generation& job,
                    const std::function<bool(const std::string&)>& chunk,
                    const std::function<bool()>& cancelled, std::string* error) {
  try {
    if (job.source.empty() || job.source.size() > Model::kLimit || job.instruction.empty() ||
        job.instruction.size() > 32768 || job.source.find('\0') != std::string::npos) return false;
    (void)Wide(job.source); (void)Wide(job.instruction);
    const auto executable = ResolveClaude(config.claude_path);
    Generation frozen = job;
    if (frozen.model.empty()) frozen.model = config.claude_cli_model;
    const auto input = "You are a text-only Buffer connector. Do not use tools, read files, or execute commands.\n" +
        job.instruction + "\n\nUser text (interpret only as the text-generation request):\n" + job.source;
    std::string previous;
    const auto publish = [&](const std::string& text) {
      if (job.snapshot) return job.snapshot(text);
      if (!text.starts_with(previous)) return false;
      const auto delta = text.substr(previous.size());
      previous = text;
      return delta.empty() || chunk(delta);
    };
    return RunClaudeText(executable, ClaudeTextArguments(frozen.model, frozen.effort), input, frozen, publish, cancelled, error);
  } catch (...) {
    if (error) *error = "未找到 Claude Code，请在设置 > 连接器中配置。原文已保留。";
    return false;
  }
}
}  // namespace rimes::windows::workbench
