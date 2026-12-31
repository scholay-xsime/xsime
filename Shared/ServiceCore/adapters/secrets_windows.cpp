// Secrets on Windows: files that the system encrypts for this user (DPAPI).
#include "../private_file.hpp"
#include "platform.hpp"
#include <algorithm>
#include <cstdint>
#include <mutex>
// clang-format off
#include <windows.h>
#include <bcrypt.h>
#include <dpapi.h>
// clang-format on

namespace xsime::service::platform {
namespace {

DATA_BLOB Blob(std::string_view data) { return {static_cast<DWORD>(data.size()), reinterpret_cast<BYTE*>(const_cast<char*>(data.data()))}; }

/// What the system handed out, wiped before it is given back.
struct Block {
    DATA_BLOB blob{};
    ~Block() {
        if (!blob.pbData) return;
        SecureZeroMemory(blob.pbData, blob.cbData);
        LocalFree(blob.pbData);
    }
    Bytes Copy() const { return Bytes(reinterpret_cast<const char*>(blob.pbData), blob.cbData); }
};

/// Tells a damaged file from a whole one. It keeps nobody from changing it: the system does.
Bytes Checksum(std::string_view data) {
    std::uint64_t sum = 0xcbf29ce484222325; // FNV-1a
    for (const char byte : data) sum = (sum ^ static_cast<std::uint8_t>(byte)) * 0x100000001b3;
    Bytes out;
    for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<char>(sum >> shift));
    return out;
}

/// Each file is `kMark`, the checksum of what follows, the machine it was written on, and what the
/// system made of the secret. When the system does not open it, its error does not say whether it
/// ever will: Microsoft documents none to rely on. The rest of the file does.
class ProtectedFiles final : public ServiceSecretStore {
  public:
    explicit ProtectedFiles(std::filesystem::path folder) : folder_(std::move(folder)) {}

    std::optional<Bytes> Read(const std::string& key) override {
        const auto file = ReadPrivateFile(File(key));
        if (!file) return std::nullopt;
        const std::string_view all = *file, rest = all.substr(std::min(all.size(), kMark.size() + kSumLength));
        // Damaged. Nobody opens it again, and signing in puts a new one in its place.
        if (rest.size() <= kMachineLength || all.substr(0, kMark.size()) != kMark || all.substr(kMark.size(), kSumLength) != Checksum(rest)) return std::nullopt;
        DATA_BLOB in = Blob(rest.substr(kMachineLength)), about = Blob(key);
        Block out;
        if (CryptUnprotectData(&in, nullptr, &about, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out.blob)) return out.Copy();
        const DWORD error = GetLastError();
        // Written on another machine, and it came here with the user's folder. It does not open here.
        const Bytes machine = MachineId(), from(rest.substr(0, kMachineLength));
        if (!machine.empty() && from != machine && from != Bytes(kMachineLength, '\0')) return std::nullopt;
        // Whole, and from here. After somebody else has set the user's password, for one, it may
        // open again later, or never.
        if (!machine.empty() && from == machine) throw SealedError("CryptUnprotectData", error);
        throw SystemError("CryptUnprotectData", error);
    }
    void Write(const std::string& key, const Bytes& data) override {
        DATA_BLOB in = Blob(data), about = Blob(key);
        Block out;
        if (!CryptProtectData(&in, L"XSIME", &about, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out.blob)) throw SystemError("CryptProtectData", GetLastError());
        Bytes rest = MachineId();
        rest.resize(kMachineLength);
        rest += out.Copy();
        const std::lock_guard<std::mutex> lock(mutex_);
        MakePrivateFolder(folder_);
        WritePrivateFile(File(key), Bytes(kMark) + Checksum(rest) + rest);
    }
    void Delete(const std::string& key) override {
        const std::lock_guard<std::mutex> lock(mutex_);
        RemoveFile(File(key));
    }

  private:
    static constexpr std::string_view kMark = "XSIMESEC";
    static constexpr std::size_t kSumLength = 8, kMachineLength = 32;

    std::filesystem::path File(const std::string& key) const { return folder_ / (key + ".bin"); }

    const std::filesystem::path folder_;
    /// One at a time changes the files. Processes take turns by the locks around their work.
    std::mutex mutex_;
};

} // namespace

std::shared_ptr<ServiceSecretStore> MakeSecretStore(const std::filesystem::path& folder) { return std::make_shared<ProtectedFiles>(folder); }

Bytes MachineId() {
    wchar_t text[64]{};
    DWORD size = sizeof text;
    // The same for a 32-bit program.
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Cryptography", L"MachineGuid", RRF_RT_REG_SZ | RRF_SUBKEY_WOW6464KEY, nullptr, text, &size) != ERROR_SUCCESS) return {};
    Bytes id;
    for (const wchar_t* letter = text; *letter; ++letter) id.push_back(static_cast<char>(*letter));
    if (id.empty()) return {};
    id.insert(0, "xsime-device-machine-v1:");
    // The system's own SHA-256: nothing else in the adapters needs a library for encryption.
    Bytes digest(32, '\0');
    const auto bytes = [](Bytes& of) { return reinterpret_cast<PUCHAR>(of.data()); };
    BCRYPT_ALG_HANDLE sha256 = nullptr;
    if (BCryptOpenAlgorithmProvider(&sha256, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return {};
    const auto status = BCryptHash(sha256, nullptr, 0, bytes(id), static_cast<ULONG>(id.size()), bytes(digest), static_cast<ULONG>(digest.size()));
    BCryptCloseAlgorithmProvider(sha256, 0);
    if (status != 0) return {};
    return digest;
}

} // namespace xsime::service::platform
