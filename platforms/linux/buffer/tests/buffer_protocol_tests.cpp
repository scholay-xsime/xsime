#include <cstdlib>
#include <iostream>
#include <string>

#include "buffer_model.hpp"
#include "buffer_protocol.hpp"
#include <nlohmann/json.hpp>

namespace {

int failures = 0;

void Expect(bool condition, const char* message) {
    if (!condition) {
        std::cerr << "FAIL: " << message << '\n';
        ++failures;
    }
}

}  // namespace

int main() {
    using rimes::buffer::BufferModel;
    using rimes::buffer::Command;
    using rimes::buffer::CommandOp;
    using rimes::buffer::Origin;

    BufferModel model;
    model.activate_capture("tok");
    model.set_visible(true);
    model.append("你好", Origin::Rime);
    model.set_preedit("nihao");
    const auto snapshot = rimes::buffer::MakeSnapshot(model);
    const auto json = rimes::buffer::EncodeSnapshot(snapshot);
    Expect(json.find("\"type\":\"snapshot\"") != std::string::npos, "snapshot type");
    Expect(json.find("你好") != std::string::npos, "snapshot includes block text");
    Expect(json.find("nihao") != std::string::npos, "snapshot includes preedit");
    Expect(json.find("\"capturing\":true") != std::string::npos, "capturing flag");

    model.set_password_field(true);
    const auto shielded = rimes::buffer::EncodeSnapshot(rimes::buffer::MakeSnapshot(model));
    Expect(shielded.find("你好") == std::string::npos, "password field scrubs plaintext");
    Expect(shielded.find("\"secure\":true") != std::string::npos, "secure flag");

    std::string frame;
    Expect(rimes::buffer::EncodeFrame(json, &frame), "frame encodes");
    std::uint32_t length = 0;
    Expect(rimes::buffer::DecodeFrameHeader(frame.data(), &length), "frame header");
    Expect(length == json.size(), "frame length matches payload");

    Command command;
    std::string error;
    Expect(rimes::buffer::ParseCommand(R"({"v":1,"op":"send_next"})", &command, &error),
           "parse send_next");
    Expect(command.op == CommandOp::SendNext, "send_next op");
    Expect(rimes::buffer::ParseCommand(R"({"op":"paste","text":"hello \"x\""})", &command, &error),
           "parse paste");
    Expect(command.op == CommandOp::Paste && command.text == "hello \"x\"", "paste text");
    Expect(rimes::buffer::ParseCommand(R"({"op":"drag_begin"})", &command, &error),
           "parse drag_begin");
    Expect(command.op == CommandOp::DragBegin, "drag_begin op");
    Expect(!rimes::buffer::ParseCommand(R"({"op":"nope"})", &command, &error), "unknown op fails");

    nlohmann::json receipt{{"v", 1}, {"op", "receive_mailbox"}, {"id", "11111111-2222-3333-4444-555555555555"},
        {"thread", "11111111-2222-3333-4444-555555555556"}, {"message", "11111111-2222-3333-4444-555555555557"},
        {"revision", std::string(64, 'a')}, {"module", "inbox"}, {"scope", "host:1"}, {"generation", 0}};
    Expect(rimes::buffer::ParseCommand(receipt.dump(), &command, &error) && command.op == CommandOp::ReceiveMailbox && command.peer == -1,
           "receipt identities not parsed");
    for (const auto& key : {"thread", "message", "revision", "scope", "generation", "module"}) {
        auto missing = receipt; missing.erase(key);
        Expect(!rimes::buffer::ParseCommand(missing.dump(), &command, &error), "receipt missing authority accepted");
    }
    auto injected = receipt; injected["text"] = "untrusted renderer text";
    Expect(!rimes::buffer::ParseCommand(injected.dump(), &command, &error), "renderer body replaced authoritative source");
    injected = receipt; injected["generation"] = -1;
    Expect(!rimes::buffer::ParseCommand(injected.dump(), &command, &error), "negative generation accepted");
    injected = receipt; injected["peer"] = 88; injected["peer_generation"] = 99;
    Expect(rimes::buffer::ParseCommand(injected.dump(), &command, &error) && command.peer == -1 && command.peer_generation == 0,
           "renderer forged host connection identity");
    auto mail = receipt; mail["module"] = "mail"; mail["message"] = "4321";
    Expect(rimes::buffer::ParseCommand(mail.dump(), &command, &error) && command.module == "mail" && command.message == "4321",
           "mail receipt by account and IMAP UID");
    mail["message"] = "11111111-2222-3333-4444-555555555557";
    Expect(!rimes::buffer::ParseCommand(mail.dump(), &command, &error), "mail receipt requires a numeric UID");
    auto chat_uid = receipt; chat_uid["message"] = "4321";
    Expect(!rimes::buffer::ParseCommand(chat_uid.dump(), &command, &error), "inbox receipt still requires a message UUID");
    mail = receipt; mail["module"] = "mail"; mail["message"] = "1"; mail["text"] = "forged";
    Expect(!rimes::buffer::ParseCommand(mail.dump(), &command, &error), "mail receipt carries no renderer text");
    const auto escaped = rimes::buffer::JsonEscape("a\"b\\c");
    Expect(escaped == "\"a\\\"b\\\\c\"", "json escape");

    Expect(rimes::buffer::ParseCommand(R"({"op":"paste","text":"\u4f60\u597d\ud83d\ude42"})", &command, &error)
           && command.text == "你好🙂", "Unicode command survives IPC");
    for (const auto* bad : {R"({"nested":{"op":"send_all"}})", R"({"op":"send_all"} garbage)",
            R"({"op":"paste","text":"\ud800"})", R"({"op":"paste","text":"\u0000"})",
            R"({"op":"set_insertion","index":4294967297})", R"({"op":"set_insertion","index":1.5})",
            R"({"v":2,"op":"show"})", R"({"op":"select_result"})"})
        Expect(!rimes::buffer::ParseCommand(bad, &command, &error), "invalid command rejected");
    Expect(rimes::buffer::ParseCommand(R"({"op":"open_mailbox_image","id":"fixture-thread"})", &command, &error) && command.id == "fixture-thread",
           "image open command retains the exact Mailbox thread");
    Expect(!rimes::buffer::ParseCommand(R"({"op":"open_mailbox_image"})", &command, &error), "image open without identity rejected");
    Expect(rimes::buffer::ParseCommand(R"({"op":"configure_plugin","plugin":"builtin.codex-cli","id":"skill","value":""})", &command, &error) && command.text.empty(),
           "explicit empty Skill is retained");
    Expect(!rimes::buffer::ParseCommand(R"({"op":"configure_plugin","plugin":"builtin.codex-cli","id":"apiKey","value":"x"})", &command, &error), "renderer cannot set credentials");
    for (const auto* option : {"connector", "citationStyle", "timing"})
        Expect(rimes::buffer::ParseCommand(std::string(R"({"op":"configure_plugin","plugin":"builtin.scholay","id":")") + option + R"(","value":"x"})", &command, &error) &&
               command.id == option, "toolbar option of a plug-in");
    Expect(!rimes::buffer::ParseCommand(R"({"op":"configure_plugin","plugin":"builtin.scholay","id":"minicodAPIKey","value":"x"})", &command, &error), "renderer cannot set a plug-in's key");
    {
        using rimes::morse::Symbol;
        auto keyed = snapshot;
        keyed.morse.shown = true; keyed.morse.dash_threshold = 0.2; keyed.morse.rejected_until = 11;
        keyed.morse.tape.now = 10; keyed.morse.tape.pressed = true; keyed.morse.tape.candidate = 'A';
        keyed.morse.tape.pending = {Symbol::Dot, Symbol::Dash}; keyed.morse.tape.letter_ticks = {9.5};
        keyed.morse.tape.marks = {{9, 9.1, Symbol::Dot}, {9.9, {}, {}}};
        rimes::buffer::Snapshot read;
        Expect(rimes::buffer::ParseSnapshot(rimes::buffer::EncodeSnapshot(keyed), &read) && read.morse.shown && read.morse.tape.marks.size() == 2 &&
               read.morse.tape.pending == keyed.morse.tape.pending && read.morse.tape.candidate == 'A' && !read.morse.tape.marks[1].end, "Morse bar round trip");
        Expect(!read.morse.At(10).press_is_dash && read.morse.At(10.2).press_is_dash && read.morse.At(10.5).last_rejected && !read.morse.At(11.5).last_rejected &&
               read.morse.Moving(100), "Morse bar moves by itself");
        keyed.secure = true;
        Expect(rimes::buffer::EncodeSnapshot(keyed).find("morse") == std::string::npos, "protected Morse bar");
    }
    auto dual = snapshot;
    dual.active_plugin = "builtin.fixture";
    dual.phase = rimes::buffer::DerivedPhase::Ready;
    dual.results = {{"result", "Result includes ],{ and 中文🙂", 0, true}};
    dual.selected_result = "result";
    dual.plugin_options = {{"model", "模型", "fixture", {{"fixture", "Fixture"}}}};
    dual.ai_text = true;
    dual.mailbox_image = true; dual.mailbox_thread = "private-image-thread";
    dual.result_blocks = {{"child-1", "Result includes ", rimes::buffer::Origin::Local, 0},
                          {"child-2", "],{ and 中文🙂", rimes::buffer::Origin::Local, 0}};
    rimes::buffer::Snapshot decoded;
    Expect(rimes::buffer::ParseSnapshot(rimes::buffer::EncodeSnapshot(dual), &decoded), "dual snapshot round trip");
    Expect(decoded.results.size() == 1 && decoded.results.front().text == dual.results.front().text &&
           decoded.blocks.front().text == snapshot.blocks.front().text, "nested arrays and Unicode remain distinct");
    Expect(decoded.ai_text, "AI label round trip");
    Expect(decoded.plugin_options.size() == 1 && decoded.plugin_options[0].choices[0].id == "fixture" && decoded.mailbox_thread == "private-image-thread", "plugin controls and image identity round trip");
    Expect(decoded.result_blocks.size() == 2 && decoded.result_blocks.back().text == "],{ and 中文🙂",
           "derived segment ranges preserve Unicode text without duplicate transport");
    auto invalid_parts = dual;
    invalid_parts.result_blocks[0].text += "x";
    Expect(!rimes::buffer::ParseSnapshot(rimes::buffer::EncodeSnapshot(invalid_parts), &decoded), "invalid result segment lengths rejected");
    Expect(!rimes::buffer::ParseSnapshot(R"({"type":"snapshot","visible":"true"})", &decoded), "wrong snapshot types rejected");
    dual.secure = true;
    dual.target = "private-target"; dual.caret = {123, 456, 20, 30, true};
    dual.target = "private-target-name";
    const auto protected_dual = rimes::buffer::EncodeSnapshot(dual);
    Expect(protected_dual.find("Result includes") == std::string::npos && protected_dual.find("你好") == std::string::npos,
           "protected snapshot scrubs both rails");
    Expect(protected_dual.find("private-target-name") == std::string::npos, "protected IPC scrubs target identity before rendering");
    Expect(rimes::buffer::ParseSnapshot(protected_dual, &decoded) && decoded.results.empty() && decoded.blocks.empty() && decoded.result_blocks.empty(),
           "protected renderer has no plaintext");
    Expect(!decoded.mailbox_image && decoded.mailbox_thread.empty() && protected_dual.find("private-image-thread") == std::string::npos, "protected image identity leaked");
    Expect(decoded.target.empty() && !decoded.caret.valid && protected_dual.find("private-target") == std::string::npos,
           "protected target/caret leaked");
    dual.secure = false; dual.password_field = true;
    Expect(rimes::buffer::EncodeSnapshot(dual).find("private-target") == std::string::npos, "password-only target leaked");
    std::string unescaped;
    Expect(rimes::buffer::JsonUnescape(R"(\u4f60\u597d\ud83d\ude42)", &unescaped) && unescaped == "你好🙂",
           "Capsule shared unescape preserves Unicode");

    if (failures != 0) {
        std::cerr << failures << " protocol checks failed\n";
        return EXIT_FAILURE;
    }
    std::cout << "ok: buffer protocol\n";
    return EXIT_SUCCESS;
}
