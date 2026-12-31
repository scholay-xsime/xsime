#pragma once
#include "bytes.hpp"
#include <cstddef>
#include <optional>
#include <string_view>

namespace xsime::service {

/// Every cryptographic operation of this library. An adapter hands each one to a
/// mature library; none is written here. A failure that is not in the input, such
/// as no memory, throws std::runtime_error.
class Crypto {
  public:
    static constexpr std::size_t kKeyLength = 32;
    static constexpr std::size_t kSignatureLength = 64;
    static constexpr std::size_t kNonceLength = 12;
    static constexpr std::size_t kTagLength = 16;

    virtual ~Crypto() = default;

    virtual Bytes Random(std::size_t count) const = 0;
    virtual Bytes Sha256(std::string_view data) const = 0;
    virtual Bytes HmacSha256(std::string_view key, std::string_view data) const = 0;
    /// HKDF with SHA-256 and an empty salt.
    virtual Bytes HkdfSha256(std::string_view secret, std::string_view info, std::size_t count) const = 0;

    /// Ed25519. A private key is its 32-byte seed.
    virtual Bytes SigningPublicKey(std::string_view seed) const = 0;
    virtual Bytes Sign(std::string_view seed, std::string_view message) const = 0;
    virtual bool Verify(std::string_view public_key, std::string_view message, std::string_view signature) const = 0;

    /// X25519. A private key is any 32 bytes.
    virtual Bytes AgreementPublicKey(std::string_view private_key) const = 0;
    /// Nothing for a public key of low order, whose result would be all zeros.
    virtual std::optional<Bytes> Agree(std::string_view private_key, std::string_view public_key) const = 0;

    /// ChaCha20-Poly1305 with a 12-byte nonce. The tag follows the ciphertext.
    virtual Bytes Seal(std::string_view key, std::string_view nonce, std::string_view associated, std::string_view plaintext) const = 0;
    /// Nothing when the tag does not fit.
    virtual std::optional<Bytes> Open(std::string_view key, std::string_view nonce, std::string_view associated, std::string_view sealed) const = 0;

    /// Compares without telling by its duration where two values differ.
    static bool Equal(std::string_view a, std::string_view b) {
        if (a.size() != b.size()) return false;
        volatile unsigned char difference = 0;
        for (std::size_t index = 0; index < a.size(); ++index)
            difference = static_cast<unsigned char>(difference | static_cast<unsigned char>(a[index] ^ b[index]));
        return difference == 0;
    }
};

/// The adapter this library was built with: OpenSSL 3 on Linux, libsodium on
/// Windows and Android.
const Crypto& TheCrypto();

} // namespace xsime::service
