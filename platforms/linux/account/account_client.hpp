#pragma once
// What the input method, the settings and Mailbox know of the account. The
// sign-in, the keyring and the network are in rimes-account, which is started
// when it is needed. Every call blocks: never on a thread that draws or types.
#include "account_line.hpp"
#include <atomic>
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

// The account now and after every change, until `cancelled` or rimes-account ends. The first
// message carries the "words" of the page as well. False when it could not be started.
bool Watch(const std::atomic<bool>& cancelled, const std::function<void(const Json& message)>& receive);
} // namespace rimes::account
