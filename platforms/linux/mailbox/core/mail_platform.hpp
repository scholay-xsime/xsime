#pragma once
// Linux implementations of the MailCore platform hooks.
#include "mail_service.hpp"
#include <filesystem>
#include <memory>

namespace rimes::mailbox::mail {

/// Implicit-TLS socket over OpenSSL with certificate and host-name checks.
/// Honours RIMES_MAIL_PROXY, then ALL_PROXY / HTTPS_PROXY (socks5:// or http://)
/// so Gmail works behind a local proxy; RIMES_MAIL_NO_PROXY disables proxies.
std::unique_ptr<rimes::mail::Transport> MakeTransport();
rimes::mail::TransportFactory TransportFactory();

/// Authorization codes in the Secret Service (GNOME Keyring, KWallet) via libsecret.
class SecretServiceStore final : public rimes::mail::SecretStore {
  public:
    void Save(const std::string& account_id, const std::string& address, const std::string& secret) override;
    std::optional<std::string> Load(const std::string& account_id) override;
    void Remove(const std::string& account_id) override;
};

/// MX hosts through the system resolver (res_query).
rimes::mail::MxResolver SystemMxResolver();

/// Installs the iconv charset converter once.
void InitializeMailCore();

/// `<user root>/mail`, next to `<user root>/mailbox`.
std::filesystem::path DefaultMailRoot();

} // namespace rimes::mailbox::mail
