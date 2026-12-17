#pragma once
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace rimes::mail {

struct ProviderPreset {
    std::string id;
    std::string name;
    std::vector<std::string> domains;
    std::string imap_host;
    std::uint16_t imap_port;
    std::string smtp_host;
    std::uint16_t smtp_port;
    /// Where the user creates the authorization code / app password.
    std::string password_help;
    /// MX host suffixes that identify this provider on a custom domain.
    std::vector<std::string> mx_suffixes;
    /// The server files SMTP submissions in Sent itself (Gmail); do not APPEND.
    bool smtp_saves_sent;
};

/// Built from providers.json (see providers.generated.hpp).
const std::vector<ProviderPreset>& ProviderPresets();
std::optional<ProviderPreset> FindPreset(const std::string& id);
std::optional<ProviderPreset> MatchAddress(const std::string& address);
std::optional<ProviderPreset> MatchMxHosts(const std::vector<std::string>& hosts);
std::string AddressDomain(const std::string& address);

/// Looks up MX hosts of `domain`; returns an empty list on failure or timeout.
using MxResolver = std::function<std::vector<std::string>(const std::string& domain, std::chrono::milliseconds timeout)>;
/// Address domain first; hosted custom domains by their MX records.
std::optional<ProviderPreset> DetectPreset(const std::string& address, const MxResolver& resolver,
                                           std::chrono::milliseconds timeout = std::chrono::seconds(4));
/// Decodes an uncompressed DNS wire-format name (length-prefixed labels).
std::optional<std::string> DecodeDnsName(const std::vector<std::uint8_t>& bytes);

} // namespace rimes::mail
