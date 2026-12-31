#pragma once
// The address of the service a user signs in at: the official one, or a server of their own.
// The rule is docs/protocols/service-address.md. `ServiceAddress` in RimesCore is the same rule
// for the Apple apps; both are held to docs/protocols/vectors/service-address-v1.json.
#include <string>
#include <string_view>

namespace xsime::service::service_address {

/// The official service. Accounts and 犀术AI are this site's.
inline constexpr const char* kOfficial = "https://xsime.com";

/// Where plain HTTP may go. The rule allows this device and the user's own network; a platform
/// that cannot reach those without HTTPS takes less, and says so.
enum class PlainHttp {
    /// This device and the user's own network: all the rule allows.
    kOwnNetwork,
    /// This device only.
    kThisDevice,
    /// Nowhere. Android: the system turns plain HTTP away for the whole app.
    kNever,
};

/// The origin to keep and to call: `scheme://host[:port]` in lower case. HTTPS, except that a
/// server on this device or on the user's own network may be plain HTTP where `plain` has it.
/// Throws `ServiceError::AddressNeedsHttps` for an address the rule takes and `plain` does not,
/// and `ServiceError::InvalidAddress` for any other that cannot be used.
std::string Normalize(std::string_view address, PlainHttp plain = PlainHttp::kOwnNetwork);
/// Whether the address is the official service's. One that cannot be used is not.
bool IsOfficial(std::string_view address);
/// The host of an address, for telling the user where they sign in: `xsime.com`,
/// `192.168.1.20:8080`. The text as it is for one that cannot be used.
std::string Shown(std::string_view address);
/// A host, as `Normalize` writes it, that plain HTTP may reach: this device, the private and
/// link-local ranges, the shared range (100.64/10) and names under `.local`.
bool IsOnOwnNetwork(std::string_view host);
/// A host, as `Normalize` writes it, that is this device: `localhost`, 127/8 and `::1`.
bool IsOnThisDevice(std::string_view host);

} // namespace xsime::service::service_address
