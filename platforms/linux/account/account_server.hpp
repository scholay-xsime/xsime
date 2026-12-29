#pragma once
// rimes-account: the user's sign-in, 犀术AI and, later, this computer as one of the account's
// devices. One process for all programs of the user, so that one alone reads the keyring, and one
// alone keeps the connection to the service.
#include "account_line.hpp"
#include "user_service.hpp"
#include <functional>

namespace rimes::account {
struct ServerParts {
    xsime::service::UserServiceParts service;
    std::filesystem::path root;        // the user's data folder
    std::function<bool()> has_keyring; // whether there is a Secret Service at all
    // It ends when nobody has asked for anything for so long. Longer than the half hour in which
    // the question for the keyring's password does not come back: a new process would ask again.
    std::chrono::milliseconds quiet = std::chrono::minutes(45);
};
// Runs until it has been quiet, or its program was replaced by an update.
void Serve(Listener& listener, ServerParts parts);
} // namespace rimes::account
