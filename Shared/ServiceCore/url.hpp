#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace xsime::service {

/// The parts of an address, as they were written.
struct Url {
    std::string scheme;
    bool has_user = false;
    /// Without the brackets of an IPv6 address.
    std::string host;
    std::string port;
    std::string path;
    std::optional<std::string> query;
    std::optional<std::string> fragment;

    /// Nothing for what is no absolute address. Only characters an address may have
    /// are taken; everything else would have to be percent-encoded.
    static std::optional<Url> Parse(std::string_view text);

    /// `scheme://host:port`, in lower case.
    std::string Origin() const;
    /// The first value of each name, decoded. A plus sign is a plus sign.
    std::vector<std::pair<std::string, std::string>> QueryItems() const;
};

/// Encodes everything but letters, digits and `-._~`.
std::string PercentEncode(std::string_view text);

} // namespace xsime::service
