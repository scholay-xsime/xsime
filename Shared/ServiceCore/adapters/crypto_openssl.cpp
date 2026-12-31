// Crypto over OpenSSL 3.
#include "../crypto.hpp"
#include <array>
#include <climits>
#include <memory>
#include <openssl/core_names.h>
#include <openssl/evp.h>
#include <openssl/kdf.h>
#include <openssl/params.h>
#include <openssl/rand.h>
#include <stdexcept>

namespace xsime::service {
namespace {
template <auto Free> struct Deleter {
    template <typename T> void operator()(T* value) const { Free(value); }
};
using Key = std::unique_ptr<EVP_PKEY, Deleter<EVP_PKEY_free>>;
using KeyContext = std::unique_ptr<EVP_PKEY_CTX, Deleter<EVP_PKEY_CTX_free>>;
using DigestContext = std::unique_ptr<EVP_MD_CTX, Deleter<EVP_MD_CTX_free>>;
using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, Deleter<EVP_CIPHER_CTX_free>>;
using Kdf = std::unique_ptr<EVP_KDF, Deleter<EVP_KDF_free>>;
using KdfContext = std::unique_ptr<EVP_KDF_CTX, Deleter<EVP_KDF_CTX_free>>;

void Require(bool worked) {
    if (!worked) throw std::runtime_error("OpenSSL refused an operation");
}

/// Never null: with a null pointer OpenSSL takes an empty key for a missing one.
const char* Start(std::string_view bytes) { return bytes.data() == nullptr ? "" : bytes.data(); }
const unsigned char* In(std::string_view bytes) { return reinterpret_cast<const unsigned char*>(Start(bytes)); }
unsigned char* Out(Bytes& bytes) { return reinterpret_cast<unsigned char*>(bytes.data()); }
int Length(std::string_view bytes) {
    Require(bytes.size() <= static_cast<std::size_t>(INT_MAX));
    return static_cast<int>(bytes.size());
}

Key PrivateKey(int type, std::string_view bytes) {
    Require(bytes.size() == Crypto::kKeyLength);
    Key key(EVP_PKEY_new_raw_private_key(type, nullptr, In(bytes), bytes.size()));
    Require(key != nullptr);
    return key;
}

Bytes PublicKey(int type, std::string_view private_key) {
    const Key key = PrivateKey(type, private_key);
    Bytes out(Crypto::kKeyLength, '\0');
    std::size_t length = out.size();
    Require(EVP_PKEY_get_raw_public_key(key.get(), Out(out), &length) == 1 && length == out.size());
    return out;
}

class OpenSslCrypto final : public Crypto {
  public:
    Bytes Random(std::size_t count) const override {
        Bytes out(count, '\0');
        if (count > 0) Require(RAND_priv_bytes(Out(out), Length(out)) == 1);
        return out;
    }

    Bytes Sha256(std::string_view data) const override {
        Bytes out(32, '\0');
        Require(EVP_Digest(data.data(), data.size(), Out(out), nullptr, EVP_sha256(), nullptr) == 1);
        return out;
    }

    Bytes HmacSha256(std::string_view key, std::string_view data) const override {
        Bytes out(32, '\0');
        std::size_t length = 0;
        Require(EVP_Q_mac(nullptr, "HMAC", nullptr, "SHA256", nullptr, Start(key), key.size(), In(data), data.size(), Out(out), out.size(), &length) != nullptr
                && length == out.size());
        return out;
    }

    Bytes HkdfSha256(std::string_view secret, std::string_view info, std::size_t count) const override {
        const Kdf kdf(EVP_KDF_fetch(nullptr, "HKDF", nullptr));
        Require(kdf != nullptr);
        const KdfContext context(EVP_KDF_CTX_new(kdf.get()));
        Require(context != nullptr);
        char digest[] = "SHA256";
        const std::array<OSSL_PARAM, 4> parameters{
            OSSL_PARAM_construct_utf8_string(OSSL_KDF_PARAM_DIGEST, digest, 0),
            OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_KEY, const_cast<char*>(Start(secret)), secret.size()),
            OSSL_PARAM_construct_octet_string(OSSL_KDF_PARAM_INFO, const_cast<char*>(Start(info)), info.size()),
            OSSL_PARAM_construct_end(),
        };
        Bytes out(count, '\0');
        Require(EVP_KDF_derive(context.get(), Out(out), out.size(), parameters.data()) == 1);
        return out;
    }

    Bytes SigningPublicKey(std::string_view seed) const override { return PublicKey(EVP_PKEY_ED25519, seed); }

    Bytes Sign(std::string_view seed, std::string_view message) const override {
        const Key key = PrivateKey(EVP_PKEY_ED25519, seed);
        const DigestContext context(EVP_MD_CTX_new());
        Require(context != nullptr && EVP_DigestSignInit(context.get(), nullptr, nullptr, nullptr, key.get()) == 1);
        Bytes out(kSignatureLength, '\0');
        std::size_t length = out.size();
        Require(EVP_DigestSign(context.get(), Out(out), &length, In(message), message.size()) == 1 && length == out.size());
        return out;
    }

    bool Verify(std::string_view public_key, std::string_view message, std::string_view signature) const override {
        if (public_key.size() != kKeyLength || signature.size() != kSignatureLength) return false;
        const Key key(EVP_PKEY_new_raw_public_key(EVP_PKEY_ED25519, nullptr, In(public_key), public_key.size()));
        if (key == nullptr) return false;
        const DigestContext context(EVP_MD_CTX_new());
        Require(context != nullptr);
        if (EVP_DigestVerifyInit(context.get(), nullptr, nullptr, nullptr, key.get()) != 1) return false;
        return EVP_DigestVerify(context.get(), In(signature), signature.size(), In(message), message.size()) == 1;
    }

    Bytes AgreementPublicKey(std::string_view private_key) const override { return PublicKey(EVP_PKEY_X25519, private_key); }

    std::optional<Bytes> Agree(std::string_view private_key, std::string_view public_key) const override {
        if (public_key.size() != kKeyLength) return std::nullopt;
        const Key mine = PrivateKey(EVP_PKEY_X25519, private_key);
        const Key theirs(EVP_PKEY_new_raw_public_key(EVP_PKEY_X25519, nullptr, In(public_key), public_key.size()));
        if (theirs == nullptr) return std::nullopt;
        const KeyContext context(EVP_PKEY_CTX_new(mine.get(), nullptr));
        Require(context != nullptr && EVP_PKEY_derive_init(context.get()) == 1);
        if (EVP_PKEY_derive_set_peer(context.get(), theirs.get()) != 1) return std::nullopt;
        Bytes out(kKeyLength, '\0');
        std::size_t length = out.size();
        // OpenSSL refuses the all-zero result itself. The check here does not depend on that.
        if (EVP_PKEY_derive(context.get(), Out(out), &length) != 1 || length != out.size()) return std::nullopt;
        if (Equal(out, Bytes(kKeyLength, '\0'))) return std::nullopt;
        return out;
    }

    Bytes Seal(std::string_view key, std::string_view nonce, std::string_view associated, std::string_view plaintext) const override {
        Require(key.size() == kKeyLength && nonce.size() == kNonceLength);
        const CipherContext context(EVP_CIPHER_CTX_new());
        Require(context != nullptr && EVP_EncryptInit_ex(context.get(), EVP_chacha20_poly1305(), nullptr, In(key), In(nonce)) == 1);
        int length = 0;
        if (!associated.empty()) Require(EVP_EncryptUpdate(context.get(), nullptr, &length, In(associated), Length(associated)) == 1);
        Bytes out(plaintext.size() + kTagLength, '\0');
        if (!plaintext.empty()) Require(EVP_EncryptUpdate(context.get(), Out(out), &length, In(plaintext), Length(plaintext)) == 1);
        Require(EVP_EncryptFinal_ex(context.get(), Out(out) + plaintext.size(), &length) == 1 && length == 0);
        Require(EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_AEAD_GET_TAG, static_cast<int>(kTagLength), Out(out) + plaintext.size()) == 1);
        return out;
    }

    std::optional<Bytes> Open(std::string_view key, std::string_view nonce, std::string_view associated, std::string_view sealed) const override {
        Require(key.size() == kKeyLength);
        if (nonce.size() != kNonceLength || sealed.size() < kTagLength) return std::nullopt;
        const std::string_view ciphertext = sealed.substr(0, sealed.size() - kTagLength);
        Bytes tag(sealed.substr(ciphertext.size()));
        const CipherContext context(EVP_CIPHER_CTX_new());
        Require(context != nullptr && EVP_DecryptInit_ex(context.get(), EVP_chacha20_poly1305(), nullptr, In(key), In(nonce)) == 1);
        Require(EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_AEAD_SET_TAG, static_cast<int>(kTagLength), tag.data()) == 1);
        int length = 0;
        if (!associated.empty()) Require(EVP_DecryptUpdate(context.get(), nullptr, &length, In(associated), Length(associated)) == 1);
        Bytes out(ciphertext.size() + kTagLength, '\0');
        if (!ciphertext.empty() && EVP_DecryptUpdate(context.get(), Out(out), &length, In(ciphertext), Length(ciphertext)) != 1) return std::nullopt;
        if (EVP_DecryptFinal_ex(context.get(), Out(out) + ciphertext.size(), &length) != 1) return std::nullopt;
        out.resize(ciphertext.size());
        return out;
    }
};
} // namespace

const Crypto& TheCrypto() {
    static const OpenSslCrypto crypto;
    return crypto;
}

} // namespace xsime::service
