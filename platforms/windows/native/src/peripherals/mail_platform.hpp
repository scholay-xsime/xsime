#pragma once
// Windows implementations of the MailCore platform hooks. Include this before
// <windows.h> in a translation unit that calls rimes::mail::SendMessage: the
// Win32 SendMessage macro would otherwise rename that function.
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

#include "transport.hpp"
#include "providers.hpp"

namespace rimes::mail {
class SecretStore;
}

namespace rimes::windows::peripherals::mail {

/// Implicit-TLS socket over SChannel (TLS 1.2, system certificate validation
/// against the host name). Uses RIMES_MAIL_PROXY / ALL_PROXY / HTTPS_PROXY,
/// then the system (Internet Options) proxy, so Gmail works behind a local
/// proxy; RIMES_MAIL_NO_PROXY disables proxies.
std::unique_ptr<rimes::mail::Transport> MakeTransport();
rimes::mail::TransportFactory TransportFactory();

/// Authorization codes in Windows Credential Manager, target
/// "XSIME Mail/<account id>", never in the mail cache.
std::shared_ptr<rimes::mail::SecretStore> CredentialStore();

/// MX hosts through DnsQuery_W.
rimes::mail::MxResolver SystemMxResolver();

/// Installs the MultiByteToWideChar charset converter once.
void InitializeMailCore();

/// `<peripherals root>/mail`.
std::filesystem::path MailRoot(const std::filesystem::path& peripherals_root);

/// Exposed for tests: "host:port", "http=h:p;https=h:p;socks=h:p" and URLs.
struct Proxy {
  std::string kind;  // "http" or "socks5"
  std::string host;
  std::uint16_t port = 0;
};
std::optional<Proxy> ParseProxy(const std::string& value);

}  // namespace rimes::windows::peripherals::mail
