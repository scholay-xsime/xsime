// What the programs of XSIME do with the account, one thing at a time, for account_test.py.
// Every line that comes out is JSON.
#include "account_client.hpp"
#include "ai_plugins.hpp"
#include "built_in_ai.hpp"
#include "qr_code.hpp"
#include <algorithm>
#include <iostream>
#include <poll.h>
#include <unistd.h>

using namespace rimes;
using runtime::Json;
namespace {
void Say(const Json& line) { std::cout << line.dump() << std::endl; }
}
int main(int count, char** words) {
    const std::vector<std::string> arguments(words + 1, words + count);
    std::atomic<bool> cancelled{false};
    // The end of what comes in is the user's "stop".
    std::thread([&] {
        for (char byte; read(STDIN_FILENO, &byte, 1) > 0;) {}
        cancelled = true;
    }).detach();
    const auto& what = arguments.at(0);
    if (what == "qr") { // the code of a text, row by row
        const auto code = xsime::service::MakeQrCode(arguments.at(1));
        Json rows = Json::array();
        for (int y = 0; code && y < code->size; ++y) {
            Json row = Json::array();
            for (int x = 0; x < code->size; ++x) row.push_back(code->At(x, y));
            rows.push_back(row);
        }
        Say(rows);
        return 0;
    }
    if (what == "watch") {
        const bool is_there = account::Watch(cancelled, [](const Json& message) { Say(message); }, arguments.size() > 1 ? arguments[1] : "account");
        Say({{"ended", is_there}});
        return 0;
    }
    if (what == "call") {
        account::Hooks hooks;
        hooks.open = [](const std::string& page) { Say({{"open", page}}); return page.find("nowhere") == page.npos && !std::getenv("PROBE_NO_BROWSER"); };
        const auto reply = account::Call(arguments.at(1), Json::parse(arguments.size() > 2 ? arguments[2] : "{}"), cancelled, hooks);
        Say({{"ok", reply.ok}, {"result", reply.result}, {"kind", reply.kind}, {"code", reply.code}, {"message", reply.message}});
        return 0;
    }
    runtime::ConfigurationStore store(runtime::UserRoot() / "configuration");
    if (what == "answer") { Say(account::Answer(arguments.at(1))); return 0; } // the browser came back
    if (what == "choose") { // whom a plug-in asks
        auto next = store.Load();
        next["plugins"][arguments.at(1)]["connector"] = arguments.at(2);
        store.Save(next, next.at("revision"));
        Say(true);
        return 0;
    }
    if (what == "use-built-in") { // the button on the account page
        auto next = store.Load();
        runtime::UseBuiltInAI(next);
        store.Save(next, next.at("revision"));
        Say(true);
        return 0;
    }
    if (what == "asks") { // whom a plug-in asks now
        const auto now = store.Freeze(arguments.at(1));
        Say({now.connector, now.provider.value("id", "")});
        return 0;
    }
    if (what == "use") { // with these plug-ins, and no other
        const auto use = runtime::UseOfBuiltInAI(store.Load(), [&](const std::string& id) {
            return std::find(arguments.begin() + 1, arguments.end(), id) != arguments.end(); });
        Say(use == runtime::BuiltInAIUse::NoPlugin ? "no plug-in" : use == runtime::BuiltInAIUse::Used ? "used" : "unused");
        return 0;
    }
    if (what == "own-provider") {
        auto next = store.Load();
        next["providers"].push_back({{"id", std::string(32, 'a')}, {"name", "Mine"}, {"baseURL", "http://127.0.0.1:9/v1"}, {"documentationURL", ""}, {"model", "m"}});
        next["activeProvider"] = std::string(32, 'a');
        store.Save(next, next.at("revision"));
        Say(true);
        return 0;
    }
    if (what == "settings") { Say(store.Load()); return 0; }
    if (what == "polish") {
        runtime::RunWriter(latex::Kind::Polisher, arguments.at(1), store.Freeze("builtin.polisher"), cancelled, [](runtime::PluginAnswer answer) {
            Say({{"text", answer.text}, {"finished", answer.finished}, {"success", answer.success}, {"message", answer.message}});
        });
        return 0;
    }
    if (what == "stream") {
        runtime::RunStreamInput(arguments.at(1), 3, store.Freeze("builtin.stream-input"), cancelled, [](runtime::StreamAnswer answer) {
            Json readings = Json::array();
            for (const auto& reading : answer.readings) readings.push_back({reading.index, reading.text});
            Say({{"readings", readings}, {"finished", answer.finished}, {"success", answer.success}, {"message", answer.message}});
        });
        return 0;
    }
    if (what == "plain") {
        runtime::RunAIRequest(arguments.at(1), store.Freeze("builtin.openai-compatible"), cancelled, [](runtime::AIUpdate update) {
            Say({{"text", update.text}, {"finished", update.finished}, {"success", update.error == runtime::AIError::None}, {"message", runtime::AIMessage(update)}});
        });
        return 0;
    }
    return 2;
}
