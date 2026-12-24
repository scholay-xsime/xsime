// Secrets on Windows: files that the system encrypts for this user (DPAPI).
#include "../private_file.hpp"
#include "platform.hpp"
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

class ProtectedFiles final : public ServiceSecretStore {
  public:
    explicit ProtectedFiles(std::filesystem::path folder) : folder_(std::move(folder)) {}

    std::optional<Bytes> Read(const std::string& key) override {
        const auto sealed = ReadPrivateFile(File(key));
        if (!sealed) return std::nullopt;
        DATA_BLOB in = Blob(*sealed), about = Blob(key);
        Block out;
        if (!CryptUnprotectData(&in, nullptr, &about, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out.blob)) throw SystemError("CryptUnprotectData", static_cast<int>(GetLastError()));
        return out.Copy();
    }
    void Write(const std::string& key, const Bytes& data) override {
        DATA_BLOB in = Blob(data), about = Blob(key);
        Block out;
        if (!CryptProtectData(&in, L"XSIME", &about, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out.blob)) throw SystemError("CryptProtectData", static_cast<int>(GetLastError()));
        const std::lock_guard<std::mutex> lock(mutex_);
        MakePrivateFolder(folder_);
        WritePrivateFile(File(key), out.Copy());
    }
    void Delete(const std::string& key) override { RemoveFile(File(key)); }

  private:
    std::filesystem::path File(const std::string& key) const { return folder_ / (key + ".bin"); }

    const std::filesystem::path folder_;
    /// `WritePrivateFile` wants one at a time. Processes take turns by the locks around their work.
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
