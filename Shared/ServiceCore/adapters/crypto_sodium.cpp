// Crypto over libsodium 1.0.23.
#include "../crypto.hpp"
#include <array>
#include <sodium.h>
#include <stdexcept>

namespace xsime::service {
namespace {
static_assert(crypto_sign_ed25519_SEEDBYTES == Crypto::kKeyLength && crypto_sign_ed25519_PUBLICKEYBYTES == Crypto::kKeyLength);
static_assert(crypto_sign_ed25519_BYTES == Crypto::kSignatureLength);
static_assert(crypto_scalarmult_curve25519_BYTES == Crypto::kKeyLength && crypto_scalarmult_curve25519_SCALARBYTES == Crypto::kKeyLength);
static_assert(crypto_aead_chacha20poly1305_ietf_KEYBYTES == Crypto::kKeyLength && crypto_aead_chacha20poly1305_ietf_NPUBBYTES == Crypto::kNonceLength);
static_assert(crypto_aead_chacha20poly1305_ietf_ABYTES == Crypto::kTagLength);

void Require(bool worked) {
    if (!worked) throw std::runtime_error("libsodium refused an operation");
}

/// Never null: libsodium does not take that, even with a length of 0.
const unsigned char* In(std::string_view bytes) { return reinterpret_cast<const unsigned char*>(bytes.data() == nullptr ? "" : bytes.data()); }
unsigned char* Out(Bytes& bytes) { return reinterpret_cast<unsigned char*>(bytes.data()); }

/// Bytes that must not stay in memory.
template <std::size_t Size> struct Secret {
    std::array<unsigned char, Size> bytes{};
    Secret() = default;
    Secret(const Secret&) = delete;
    Secret& operator=(const Secret&) = delete;
    ~Secret() { sodium_memzero(bytes.data(), bytes.size()); }
    unsigned char* data() { return bytes.data(); }
};

struct SigningPair {
    Secret<crypto_sign_ed25519_SECRETKEYBYTES> secret;
    Bytes open = Bytes(Crypto::kKeyLength, '\0');
    explicit SigningPair(std::string_view seed) {
        Require(seed.size() == Crypto::kKeyLength);
        Require(crypto_sign_ed25519_seed_keypair(Out(open), secret.data(), In(seed)) == 0);
    }
};

class SodiumCrypto final : public Crypto {
  public:
    // It may be asked for more than once, and from several threads.
    SodiumCrypto() { Require(sodium_init() >= 0); }

    Bytes Random(std::size_t count) const override {
        Bytes out(count, '\0');
        if (count > 0) randombytes_buf(out.data(), out.size());
        return out;
    }

    Bytes Sha256(std::string_view data) const override {
        Bytes out(crypto_hash_sha256_BYTES, '\0');
        Require(crypto_hash_sha256(Out(out), In(data), data.size()) == 0);
        return out;
    }

    Bytes HmacSha256(std::string_view key, std::string_view data) const override {
        // The short call takes keys of one length only.
        crypto_auth_hmacsha256_state state;
        Bytes out(crypto_auth_hmacsha256_BYTES, '\0');
        const bool worked = crypto_auth_hmacsha256_init(&state, In(key), key.size()) == 0
                            && crypto_auth_hmacsha256_update(&state, In(data), data.size()) == 0 && crypto_auth_hmacsha256_final(&state, Out(out)) == 0;
        sodium_memzero(&state, sizeof state);
        Require(worked);
        return out;
    }

    Bytes HkdfSha256(std::string_view secret, std::string_view info, std::size_t count) const override {
        Secret<crypto_kdf_hkdf_sha256_KEYBYTES> key;
        Require(crypto_kdf_hkdf_sha256_extract(key.data(), nullptr, 0, In(secret), secret.size()) == 0);
        Bytes out(count, '\0');
        Require(crypto_kdf_hkdf_sha256_expand(Out(out), out.size(), reinterpret_cast<const char*>(In(info)), info.size(), key.data()) == 0);
        return out;
    }

    Bytes SigningPublicKey(std::string_view seed) const override { return SigningPair(seed).open; }

    Bytes Sign(std::string_view seed, std::string_view message) const override {
        SigningPair pair(seed);
        Bytes out(kSignatureLength, '\0');
        Require(crypto_sign_ed25519_detached(Out(out), nullptr, In(message), message.size(), pair.secret.data()) == 0);
        return out;
    }

    bool Verify(std::string_view public_key, std::string_view message, std::string_view signature) const override {
        if (public_key.size() != kKeyLength || signature.size() != kSignatureLength) return false;
        return crypto_sign_ed25519_verify_detached(In(signature), In(message), message.size(), In(public_key)) == 0;
    }

    Bytes AgreementPublicKey(std::string_view private_key) const override {
        Require(private_key.size() == kKeyLength);
        Bytes out(kKeyLength, '\0');
        Require(crypto_scalarmult_curve25519_base(Out(out), In(private_key)) == 0);
        return out;
    }

    std::optional<Bytes> Agree(std::string_view private_key, std::string_view public_key) const override {
        Require(private_key.size() == kKeyLength);
        if (public_key.size() != kKeyLength) return std::nullopt;
        Bytes out(kKeyLength, '\0');
        // libsodium refuses the all-zero result itself. The check here does not depend on that.
        if (crypto_scalarmult_curve25519(Out(out), In(private_key), In(public_key)) != 0) return std::nullopt;
        if (Equal(out, Bytes(kKeyLength, '\0'))) return std::nullopt;
        return out;
    }

    Bytes Seal(std::string_view key, std::string_view nonce, std::string_view associated, std::string_view plaintext) const override {
        Require(key.size() == kKeyLength && nonce.size() == kNonceLength);
        Bytes out(plaintext.size() + kTagLength, '\0');
        unsigned long long length = 0;
        Require(crypto_aead_chacha20poly1305_ietf_encrypt(Out(out), &length, In(plaintext), plaintext.size(), In(associated), associated.size(), nullptr, In(nonce), In(key)) == 0
                && length == out.size());
        return out;
    }

    std::optional<Bytes> Open(std::string_view key, std::string_view nonce, std::string_view associated, std::string_view sealed) const override {
        Require(key.size() == kKeyLength);
        if (nonce.size() != kNonceLength || sealed.size() < kTagLength) return std::nullopt;
        Bytes out(sealed.size() - kTagLength, '\0');
        unsigned long long length = 0;
        if (crypto_aead_chacha20poly1305_ietf_decrypt(Out(out), &length, nullptr, In(sealed), sealed.size(), In(associated), associated.size(), In(nonce), In(key)) != 0)
            return std::nullopt;
        Require(length == out.size());
        return out;
    }
};
} // namespace

const Crypto& TheCrypto() {
    static const SodiumCrypto crypto;
    return crypto;
}

} // namespace xsime::service
