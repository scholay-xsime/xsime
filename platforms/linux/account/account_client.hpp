#pragma once
// What the input method, the settings and Mailbox know of the account. The
// sign-in, the keyring and the network are in rimes-account, which is started
// when it is needed. Every call blocks: never on a thread that draws or types.
#include "account_line.hpp"
#include <atomic>
#include <filesystem>
#include <functional>

namespace rimes::account {
struct Reply {
    bool ok = false;
    Json result;
    // Why not. `message` is for the person, in the service's own words. The kinds are
    // those of ServiceBridge, and "cancelled", "timeout" and "unavailable" from here.
    std::string kind, code, message;
};
struct Hooks {
    // The answer so far, and whether the model is still thinking.
    std::function<void(const std::string& answer, bool thinking)> progress;
    // Shows the sign-in page in the browser, and says whether it could.
    std::function<bool(const std::string& page)> open;
};
using namespace std::chrono_literals;

// Closing the connection calls a request off, except for a sign-in: the page in the
// browser is still there when the window is not.
Reply Call(const std::string& name, const Json& arguments, const std::atomic<bool>& cancelled, const Hooks& hooks = {},
           std::chrono::milliseconds limit = 1h);

// The address the browser came back with. False when no sign-in waits for it; rimes-account is
// then not started either.
bool Answer(const std::string& address);

// The state now and after every change, until `cancelled` or rimes-account ends. False when it
// could not be started. Watched is
//   "account"  what the page 账号 shows. The first message carries the "words" of the page, too.
//   "devices"  that and the user's devices. A pairing code is only good while somebody watches this.
//   "sync"     the same without the pairing.
//   "phones"   to whom a text can be sent, and nothing else.
bool Watch(const std::atomic<bool>& cancelled, const std::function<void(const Json& message)>& receive, const std::string& what = "account");

// The folder that is there once this computer was one of the account's devices. Empty when none can be.
std::filesystem::path DevicesFolder();
// Whether it ever was. Looks for the folder, no more.
bool AreDevicesUsed();
// Has rimes-account go on with them, for the start of the input method. Waits for nothing.
void KeepDevices();
} // namespace rimes::account
