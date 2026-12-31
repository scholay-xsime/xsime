#include "claude_cli.hpp"

#include <cstdlib>
#include <iostream>

using namespace rimes::windows::workbench;
namespace {
void Check(bool ok, const char* reason) {
  if (!ok) { std::cerr << "FAIL: " << reason << '\n'; std::exit(1); }
}
constexpr const char* kStart = "{\"type\":\"system\",\"subtype\":\"init\",\"tools\":[]}\n";
constexpr const char* kResult = "{\"type\":\"result\",\"subtype\":\"success\",\"is_error\":false,\"result\":\"公开🙂。\"}";
std::string Answer(const std::string& wire, std::size_t step = 0) {
  std::string activity;
  ClaudeStream stream("claude-opus-5-5", [](const std::string&) { return true; },
                      [&](const std::string& text) { activity = text; return true; });
  for (std::size_t at = 0; at < wire.size(); at += step ? step : wire.size())
    if (!stream.Feed(std::string_view(wire).substr(at, step ? step : wire.size()))) return "refused";
  Check(activity.find("private") == std::string::npos, "reasoning never becomes a status line");
  return stream.Finish() ? stream.Text() : "refused";
}
void Stream() {
  const std::string start = kStart, result = kResult;
  Check(Answer(start + result) == "公开🙂。" && Answer(start + result, 1) == "公开🙂。", "final text, whole or byte by byte");
  Check(Answer(start + "{\"type\":\"result\",\"subtype\":\"success\",\"structured_output\":{\"blocks\":[]}}\n") == "{\"blocks\":[]}", "structured output");
  const auto event = [](const std::string& body) { return "{\"type\":\"stream_event\",\"event\":" + body + "}\n"; };
  Check(Answer(start + event("{\"type\":\"content_block_delta\",\"delta\":{\"type\":\"thinking_delta\",\"thinking\":\"private\"}}") + result) == "公开🙂。", "reasoning is skipped");
  for (const auto& wire : {result, start, start + start + result, start + result + "\n" + result,
           std::string("{\"type\":\"system\",\"subtype\":\"init\",\"tools\":[\"Bash\"]}\n") + result,
           std::string("{\"type\":\"system\",\"subtype\":\"init\",\"mcp_servers\":[\"x\"]}\n") + result,
           std::string("{\"type\":\"system\",\"subtype\":\"init\",\"permissionMode\":\"default\"}\n") + result,
           std::string("{\"type\":\"system\",\"subtype\":\"init\",\"model\":\"other\"}\n") + result,
           start + event("{\"type\":\"content_block_start\",\"content_block\":{\"type\":\"tool_use\"}}") + result,
           start + event("{\"type\":\"content_block_delta\",\"delta\":{\"type\":\"input_json_delta\",\"partial_json\":\"{}\"}}") + result,
           start + "{\"type\":\"result\",\"subtype\":\"error\",\"is_error\":true,\"result\":\"x\"}",
           start + "{\"type\":\"result\",\"subtype\":\"success\",\"result\":\"\"}",
           start + "{\"type\":\"user\"}\n" + result, start + "{\"type\":\"control_request\"}\n" + result,
           start + "{\"type\":\"result\",\"type\":\"result\"}\n", start + "broken\n" + result,
           start + std::string(ClaudeStream::kLineLimit + 1, 'x')})
    Check(Answer(wire) == "refused", "tools, foreign records and damaged streams are refused");
}
}  // namespace

int main(int argc, char** argv) {
  Check(argc == 2, "fixture path required");
  Stream();
  Check(ClaudeDeclares("  -p, --print   Print\n", "--print") && ClaudeDeclares("  --tools <tools...>  T\n", "--tools") &&
        ClaudeDeclares("--effort=<level>\tLevel\n", "--effort") && !ClaudeDeclares("  Text with --print in it\n", "--print") &&
        !ClaudeDeclares("  --print-all  All\n", "--print") && !ClaudeDeclares("  --other  see --print\n", "--print"), "declared options");
  const auto plain = ClaudeTextArguments("--dangerous", "ultra");
  Check(plain.size() == 14 && plain.back() == L"--no-chrome", "an unknown model or depth never reaches the command line");

  const auto root = std::filesystem::temp_directory_path() / (L"rimes-claude-test-" + std::to_wstring(GetCurrentProcessId()));
  std::filesystem::create_directories(root);
  const std::filesystem::path fixture = std::filesystem::absolute(std::filesystem::path(argv[1]));
  const auto copy = [&](const wchar_t* name) {
    std::filesystem::copy_file(fixture, root / name, std::filesystem::copy_options::overwrite_existing);
    return root / name;
  };
  const auto claude = copy(L"claude.exe"), out = copy(L"claude-out.exe"), old = copy(L"claude-old.exe");
  Check(ResolveClaude(Utf8(claude.wstring())) == std::filesystem::canonical(claude), "a chosen program");
  for (const auto& path : {std::string("claude.exe"), Utf8((root / L"missing.exe").wstring()), Utf8(root.wstring())}) {
    bool refused = false;
    try { (void)ResolveClaude(path); } catch (const std::exception&) { refused = true; }
    Check(refused, "relative, missing and foreign paths are refused");
  }
  const auto go = [] { return false; };
  auto state = CheckClaude(claude, go);
  Check(state.supported && state.ready, "logged in");
  state = CheckClaude(out, go);
  Check(state.supported && !state.ready, "logged out");
  state = CheckClaude(old, go);
  Check(!state.supported && !state.ready, "an old version is recognised");

  Settings config; config.claude_path = Utf8(claude.wstring());
  for (const auto* scenario : {"ok", "tools", "model", "block", "unfinished", "failed", "exit", "delay", "cancel"}) {
    const std::string name = scenario;
    Generation job; job.source = "中文 scenario:" + std::string(name == "cancel" ? "delay" : name); job.instruction = "Answer.";
    job.model = "claude-opus-5-5"; job.effort = "high";
    std::string shown, status, error; bool early = false;
    job.snapshot = [&](const std::string& text) { early = early || text == "你好。"; shown = text; return true; };
    job.progress = [&](bool, const std::string& text) { status = text; return true; };
    const auto started = GetTickCount64();
    const auto stop = [&] { return (name == "cancel" || name == "delay") && early && GetTickCount64() - started > 200; };
    const bool ok = GenerateClaude(config, job, {}, stop, &error);
    Check(ok == (name == "ok"), scenario);
    Check(!ok || (early && shown == "你好。第二句💡。" && !status.empty()), "text arrives while it is written");
    Check(ok || !error.empty(), "a failure says so");
    Check(name != "tools" && name != "model" ? true : shown.empty(), "nothing is shown from a refused session");
    Check(GetTickCount64() - started < 10000, "a cancelled process ends at once");
  }
  std::filesystem::remove_all(root);
  std::cout << "Claude connector tests passed\n";
  return 0;
}
