#include <Windows.h>
#include "../core/control.hpp"
#include <iostream>
#include <iterator>
#include <string>
namespace {
// A stand-in for Claude Code. The prompt names the scenario, the program's own
// name the state of its login.
int Claude(int argc, wchar_t** argv) {
  using J = rimes::windows::core::Json;
  std::wstring program(MAX_PATH, 0), all;
  program.resize(GetModuleFileNameW(nullptr, program.data(), MAX_PATH));
  for (int i = 1; i < argc; ++i) all += std::wstring(argv[i]) + L"|";
  const bool old = program.find(L"claude-old") != std::wstring::npos;
  if (all == L"--help|") {
    std::cout << "Usage: claude [options]\n  -p, --print  Print\n  --verbose  More\n"
        "  --output-format <format>  Format\n  --include-partial-messages  Parts\n  --tools <tools...>  Tools\n"
        "  --disable-slash-commands  None\n";
    std::cout << (old ? "  Prose that mentions --safe-mode\n" : "  --safe-mode  Safe\n");
    std::cout << "  --strict-mcp-config  Strict\n  --no-session-persistence  None\n"
        "  --permission-mode <mode>  Mode\n  --no-chrome  None\n";
    return 0;
  }
  if (all == L"auth|status|--json|") {
    const bool in = program.find(L"claude-out") == std::wstring::npos;
    std::cout << J{{"loggedIn", in}, {"email", "private@example.invalid"}}.dump() << "\n";
    return in ? 0 : 1;
  }
  if (all != L"--print|--verbose|--output-format|stream-json|--include-partial-messages|--tools||--disable-slash-commands|"
             L"--safe-mode|--strict-mcp-config|--no-session-persistence|--permission-mode|dontAsk|--no-chrome|"
             L"--model|claude-opus-5-5|--effort|high|") return 8;
  const std::string input((std::istreambuf_iterator<char>(std::cin)), {});
  const auto is = [&](const char* name) { return input.find(std::string("scenario:") + name) != std::string::npos; };
  const auto emit = [](J value) { value["session_id"] = "fixture"; std::cout << value.dump() << "\n" << std::flush; };
  const auto event = [&](J value) { emit({{"type", "stream_event"}, {"event", std::move(value)}}); };
  emit({{"type", "system"}, {"subtype", "init"}, {"tools", is("tools") ? J::array({"Bash"}) : J::array()},
        {"mcp_servers", J::array()}, {"model", is("model") ? "other" : "claude-opus-5-5"}, {"permissionMode", "dontAsk"}});
  event({{"type", "content_block_start"}, {"content_block", {{"type", "thinking"}}}});
  event({{"type", "content_block_delta"}, {"delta", {{"type", "thinking_delta"}, {"thinking", "private reasoning"}}}});
  event({{"type", "content_block_start"}, {"content_block", {{"type", is("block") ? "tool_use" : "text"}}}});
  event({{"type", "content_block_delta"}, {"delta", {{"type", "text_delta"}, {"text", "你好。"}}}});
  Sleep(is("delay") ? 30000 : 60);
  event({{"type", "content_block_delta"}, {"delta", {{"type", "text_delta"}, {"text", "第二句💡。"}}}});
  if (is("unfinished")) return 0;
  emit({{"type", "result"}, {"subtype", is("failed") ? "error_during_execution" : "success"}, {"is_error", is("failed")},
        {"result", "你好。第二句💡。"}});
  return is("exit") ? 4 : 0;
}
}
int wmain(int argc, wchar_t** argv) {
  if (argc > 1 && (std::wstring(argv[1]) == L"--help" || std::wstring(argv[1]) == L"auth" || std::wstring(argv[1]) == L"--print"))
    return Claude(argc, argv);
  const std::wstring mode = argc > 1 ? argv[1] : L"success";
  if (mode == L"login" && argc == 3 && std::wstring(argv[2]) == L"status") {
    std::wstring program(MAX_PATH, 0);
    program.resize(GetModuleFileNameW(nullptr, program.data(), MAX_PATH));
    const bool in = program.find(L"codex-in") != std::wstring::npos, out = program.find(L"codex-out") != std::wstring::npos;
    std::cerr << (in ? "Logged in using ChatGPT\n" : out ? "Not logged in\n" : "Error checking login status: fixture\n");
    return in ? 0 : 1;
  }
  if (mode == L"login-output" || mode == L"login-cancel") {
    std::cerr << "https://auth.openai.com/oauth/authorize?state=" << std::flush;
    Sleep(50);
    std::cerr << "fixture&code_challenge=fixture\n" << std::flush;
    Sleep(mode == L"login-cancel" ? 30000 : 100);
    std::cout << "login-complete\n" << std::flush;
    return 0;
  }
  if (mode.starts_with(L"app-")) {
    using J = rimes::windows::core::Json;
    const auto emit = [](const J& value) { std::cout << value.dump() << "\n" << std::flush; };
    std::string line;
    while (std::getline(std::cin, line)) {
      const auto j = J::parse(line); const auto method = j.value("method", "");
      if (method == "initialize") emit({{"id",1},{"result",J::object()}});
      else if (method == "mcpServerStatus/list") emit({{"id",2},{"result",{{"data",mode == L"app-mcp" ? J::array({1}) : J::array()}}}});
      else if (method == "thread/start") emit({{"id",3},{"result",{{"thread",{{"id","t"}}},{"model",mode == L"app-model" ? "other" : "fixture-model"}}}});
      else if (method == "turn/start") {
        if (j["params"]["input"][0]["text"] != "synthetic source" || j["params"]["effort"] != "high") return 9;
        emit({{"id",4},{"result",{{"turn",{{"id","u"}}}}}});
        const auto event = [&](const char* method, J params) {
          params["threadId"] = "t"; params["turnId"] = "u"; emit({{"method",method},{"params",params}});
        };
        if (mode == L"app-tool") { event("item/started",{{"item",{{"type","commandExecution"},{"id","bad"}}}}); continue; }
        event("item/reasoning/summaryTextDelta",{{"itemId","r"},{"delta","公开摘要"},{"summaryIndex",0}});
        event("item/reasoning/textDelta",{{"itemId","r"},{"delta","private chain never shown"}});
        event("item/started",{{"item",{{"type","agentMessage"},{"id","a"},{"phase","final_answer"}}}});
        event("item/agentMessage/delta",{{"itemId","a"},{"delta","你好。"}});
        Sleep(mode == L"app-delay" ? 30000 : 60);
        if (mode == L"app-malformed") { std::cout << "broken\n" << std::flush; continue; }
        event("item/agentMessage/delta",{{"itemId","a"},{"delta","第二块💡。"}});
        event("item/completed",{{"item",{{"type","agentMessage"},{"id","a"},{"phase","final_answer"},{"text","你好。第二块💡。"}}}});
        if (mode == L"app-unfinished") return 0;
        event("turn/completed",{{"turn",{{"id","u"},{"status","completed"}}}});
      }
    }
    return 0;
  }
  if (mode.starts_with(L"worker")) {
    if (mode == L"worker-blocked") { Sleep(30000); return 0; }
    std::string line; unsigned count = 0;
    while (std::getline(std::cin, line)) {
      if (mode == L"worker-delay") { Sleep(30000); return 0; }
      if (mode == L"worker-invalid") { std::cout << "first\nextra\n" << std::flush; continue; }
      std::cout << GetCurrentProcessId() << ":" << ++count << ":" << line << "\n" << std::flush;
    }
    return 0;
  }
  if (mode == L"blocked") { Sleep(30000); return 0; }
  const std::string input((std::istreambuf_iterator<char>(std::cin)), {});
  if (input != "synthetic source & ; \"中文💡\"") return 9;
  if (mode == L"delay") { Sleep(30000); return 0; }
  if (mode == L"stderr") { std::cerr << std::string(1100000, 'x'); return 1; }
  std::cout << "{\"type\":\"thread.started\",\"thread_id\":\"fixture\"}\n{\"type\":\"turn.started\"}\n";
  if (mode == L"tool") {
    std::cout << "{\"type\":\"item.started\",\"item\":{\"type\":\"command_execution\"}}\n"; return 0;
  }
  if (mode == L"malformed") { std::cout << "not-json\n"; return 0; }
  std::cout << "{\"type\":\"item.completed\",\"item\":{\"type\":\"reasoning\",\"text\":\"private reasoning\"}}\n";
  std::cout << "{\"type\":\"item.completed\",\"item\":{\"type\":\"agent_message\",\"text\":\"你好💡\"}}\n";
  if (mode != L"unfinished") std::cout << "{\"type\":\"turn.completed\"}\n";
  return mode == L"nonzero" ? 3 : 0;
}
