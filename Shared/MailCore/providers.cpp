#include "providers.hpp"
#include "providers.generated.hpp"
#include "text_util.hpp"

namespace rimes::mail {

std::optional<ProviderPreset> FindPreset(const std::string& id) {
    for (const auto& preset : ProviderPresets())
        if (preset.id == id) return preset;
    return std::nullopt;
}

std::string AddressDomain(const std::string& address) {
    const auto at = address.rfind('@');
    if (at == std::string::npos) return {};
    return Lower(Trim(std::string_view(address).substr(at + 1), " \t<>"));
}

std::optional<ProviderPreset> MatchAddress(const std::string& address) {
    const std::string domain = AddressDomain(address);
    if (domain.empty()) return std::nullopt;
    for (const auto& preset : ProviderPresets())
        for (const auto& candidate : preset.domains)
            if (candidate == domain) return preset;
    return std::nullopt;
}

std::optional<ProviderPreset> MatchMxHosts(const std::vector<std::string>& hosts) {
    for (const auto& raw : hosts) {
        const std::string host = Lower(Trim(raw, "."));
        for (const auto& preset : ProviderPresets())
            for (const auto& suffix : preset.mx_suffixes)
                if (host == suffix || EndsWith(host, "." + suffix)) return preset;
    }
    return std::nullopt;
}

std::optional<ProviderPreset> DetectPreset(const std::string& address, const MxResolver& resolver,
                                           std::chrono::milliseconds timeout) {
    if (auto direct = MatchAddress(address)) return direct;
    const std::string domain = AddressDomain(address);
    if (domain.find('.') == std::string::npos || !resolver) return std::nullopt;
    return MatchMxHosts(resolver(domain, timeout));
}

std::optional<std::string> DecodeDnsName(const std::vector<std::uint8_t>& bytes) {
    std::string name;
    std::size_t index = 0;
    while (index < bytes.size()) {
        const std::size_t length = bytes[index];
        if (length == 0) break;
        if (length >= 64 || index + 1 + length > bytes.size()) return std::nullopt;
        if (!name.empty()) name.push_back('.');
        name.append(reinterpret_cast<const char*>(bytes.data() + index + 1), length);
        index += 1 + length;
    }
    if (name.empty()) return std::nullopt;
    return Lower(name);
}

} // namespace rimes::mail
