#pragma once
// rimes-account: the user's sign-in, 犀术AI, and this computer as one of the account's devices. One process for all programs of the user, so that one alone reads the keyring, and one
// alone keeps the connection to the service.
#include "account_line.hpp"
#include "user_service.hpp"
#include <functional>

namespace rimes::account {
struct ServerParts {
    xsime::service::UserServiceParts service; // without `inbox` and `settings`, which are made here
    std::filesystem::path root;               // the user's data folder
    std::function<bool()> has_keyring;        // whether there is a Secret Service at all
    // Whether reading a secret would ask for a password now. Asks the user nothing.
    std::function<bool()> is_keyring_locked = [] { return false; };
    std::function<void(const std::string& thread)> received = [](const std::string&) {}; // a text is in Mailbox
    // It ends when nobody has asked for anything for so long. Longer than the half hour in which
    // the question for the keyring's password does not come back: a new process would ask again.
    // While the devices are in use it stays.
    std::chrono::milliseconds quiet = std::chrono::minutes(45);
};
enum class Ended {
    Quiet,
    // Its program was replaced by an update, and somebody still counts on it: the new one is to go on.
    Replaced,
};
Ended Serve(Listener& listener, ServerParts parts);
} // namespace rimes::account
