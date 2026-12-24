#pragma once
// What Linux and Windows supply: HTTP, a place for secrets, and which machine this is.
#include "../device_storage.hpp"
#include "../http.hpp"
#include "../service_account.hpp"
#include <memory>

namespace xsime::service::platform {

/// The system's HTTP client: libcurl on Linux, WinHTTP on Windows. One for the whole program;
/// it keeps connections open for the next request. It goes through the user's proxy.
std::shared_ptr<Transport> MakeTransport();

/// Items this user alone can read. On Linux they are in the Secret Service (GNOME Keyring,
/// KWallet): `folder` is not used there. On Windows each is a file in `folder`, encrypted for
/// this user by the system (DPAPI), as the Credential Manager's items are, which hold no more
/// than 2,560 bytes. Every process of the program gives the same folder.
std::shared_ptr<ServiceSecretStore> MakeSecretStore(const std::filesystem::path& folder);
/// The keys of this device in the same place.
std::shared_ptr<DeviceSecretStore> MakeDeviceSecretStore(std::shared_ptr<ServiceSecretStore> store);

/// A name for this machine that says nothing about it, for `DeviceStorage`. Empty when the system
/// does not tell. A home folder that is copied to another machine does not make two of one device.
Bytes MachineId();

} // namespace xsime::service::platform
