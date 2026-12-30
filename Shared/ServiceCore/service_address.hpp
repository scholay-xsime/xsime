#pragma once
// The address of the service a user signs in at: the official one, or a server of their own.
// The rule is docs/protocols/service-address.md. `ServiceAddress` in RimesCore is the same rule
// for the Apple apps; both are held to docs/protocols/vectors/service-address-v1.json.
#include <string>
#include <string_view>

namespace xsime::service::service_address {

/// The official service. Accounts and 犀术AI are this site's.
inline constexpr const char* kOfficial = "https://xsime.com";

/// The origin to keep and to call: `scheme://host[:port]` in lower case. HTTPS, except that a
/// server on this device or on the user's own network may be plain HTTP. Throws
/// `ServiceError::InvalidAddress` for anything else.
std::string Normalize(std::string_view address);
/// Whether the address is the official service's. One that cannot be used is not.
bool IsOfficial(std::string_view address);
/// The host of an address, for telling the user where they sign in: `xsime.com`,
/// `192.168.1.20:8080`. The text as it is for one that cannot be used.
std::string Shown(std::string_view address);
/// A host, as `Normalize` writes it, that plain HTTP may reach: this device, the private and
/// link-local ranges, the shared range (100.64/10) and names under `.local`.
bool IsOnOwnNetwork(std::string_view host);

} // namespace xsime::service::service_address
