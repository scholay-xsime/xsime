#pragma once
#include <string>

namespace rimes::windows::broker {
class UserSecurityContext;
// Requests settings in the existing Broker through authenticated protocol v2.
// The entire connect/handshake/command has a 15-second deadline. No input
// session or document target is created.
bool RequestSettings(const UserSecurityContext& security,
                     std::wstring* error) noexcept;
// The same with the address the sign-in page came back with: the running Broker
// is the one that waits for it.
bool ForwardSignIn(const UserSecurityContext& security,
                   const std::wstring& address, std::wstring* error) noexcept;
}
