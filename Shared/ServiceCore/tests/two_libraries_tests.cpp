// libsodium against OpenSSL, where both can be had: on Linux, when this library is built with
// libsodium. A phone and a Linux computer must read what the other writes.
#include "../crypto.hpp"
#include "harness.hpp"
#include <stdexcept>

namespace xsime::service {
/// `TheCrypto` of adapters/crypto_openssl.cpp, which is compiled under this name here.
const Crypto& TheOtherCrypto();
} // namespace xsime::service

using namespace xsime::service;
using namespace xsime::service::testing;

namespace {
/// Whether the adapter says that this program asked for something impossible.
template <typename Work> bool Throws(const Work& work) {
    try {
        work();
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}
} // namespace

TEST(crypto, BothLibrariesAgree) {
    const Crypto &one = TheCrypto(), &other = TheOtherCrypto();
    // Every length around the blocks of the hash and the cipher, and some long ones.
    for (std::size_t round = 0; round < 400; ++round) {
        const std::size_t length = round < 300 ? round : round * 97;
        const Bytes data = one.Random(length), key = one.Random(32), nonce = one.Random(12), extra = one.Random(round % 70);
        CHECK_EQ(one.Sha256(data), other.Sha256(data));
        CHECK_EQ(one.HmacSha256(extra, data), other.HmacSha256(extra, data));
        CHECK_EQ(one.HkdfSha256(data, extra, 1 + round), other.HkdfSha256(data, extra, 1 + round));
        CHECK_EQ(one.SigningPublicKey(key), other.SigningPublicKey(key));
        const Bytes signature = one.Sign(key, data), signer = one.SigningPublicKey(key);
        CHECK_EQ(signature, other.Sign(key, data));
        CHECK(one.Verify(signer, data, signature) && other.Verify(signer, data, signature));
        CHECK_EQ(one.AgreementPublicKey(key), other.AgreementPublicKey(key));
        const Bytes peer = one.AgreementPublicKey(one.Random(32));
        CHECK(one.Agree(key, peer).has_value());
        CHECK(one.Agree(key, peer) == other.Agree(key, peer));
        const Bytes sealed = one.Seal(key, nonce, extra, data);
        CHECK_EQ(sealed, other.Seal(key, nonce, extra, data));
        CHECK(one.Open(key, nonce, extra, sealed) == data && other.Open(key, nonce, extra, sealed) == data);
        // One changed bit, anywhere.
        const auto Changed = [&](Bytes bytes) {
            const std::size_t bit = (round * 7919) % (bytes.size() * 8);
            bytes[bit / 8] = static_cast<char>(bytes[bit / 8] ^ (1 << (bit % 8)));
            return bytes;
        };
        for (const Crypto* crypto : {&one, &other}) {
            CHECK(!crypto->Verify(signer, data, Changed(signature)));
            CHECK(!crypto->Verify(Changed(signer), data, signature));
            CHECK(!crypto->Verify(signer, data + "x", signature));
            CHECK(!crypto->Open(key, nonce, extra, Changed(sealed)));
            CHECK(!crypto->Open(key, Changed(nonce), extra, sealed));
            CHECK(!crypto->Open(Changed(key), nonce, extra, sealed));
            CHECK(!crypto->Open(key, nonce, extra + "x", sealed));
        }
    }
}

TEST(crypto, BothLibrariesRefuseTheSame) {
    for (const Crypto* crypto : {&TheCrypto(), &TheOtherCrypto()}) {
        const Bytes key(32, '\x07'), nonce(12, '\0');
        // The points of low order (RFC 7748, section 6.1; https://cr.yp.to/ecdh.html), and the same with a high bit that does not count.
        for (const char* point : {"0000000000000000000000000000000000000000000000000000000000000000", "0100000000000000000000000000000000000000000000000000000000000000",
                                  "e0eb7a7c3b41b8ae1656e3faf19fc46ada098deb9c32b1fd866205165f49b800", "5f9c95bca3508c24b1d0b1559c83ef5b04445cc4581c8e86d8224eddd09f1157",
                                  "ecffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f", "edffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f",
                                  "eeffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff7f"}) {
            Bytes low = Hex(point);
            CHECK(!crypto->Agree(key, low));
            low.back() = static_cast<char>(low.back() | 0x80);
            CHECK(!crypto->Agree(key, low));
        }
        // Lengths: from outside an answer, from this program an error.
        CHECK(!crypto->Agree(key, Bytes(31, '\x09')));
        CHECK(!crypto->Agree(key, ""));
        CHECK(!crypto->Verify(Bytes(33, '\x01'), "", Bytes(64, '\0')));
        CHECK(!crypto->Open(key, Bytes(11, '\0'), "", Bytes(16, '\0')));
        CHECK(!crypto->Open(key, nonce, "", Bytes(15, '\0')));
        CHECK(Throws([&] { crypto->Seal(Bytes(31, '\0'), nonce, "", ""); }));
        CHECK(Throws([&] { crypto->Seal(key, Bytes(24, '\0'), "", ""); }));
        CHECK(Throws([&] { crypto->Sign("", ""); }));
        CHECK(Throws([&] { crypto->SigningPublicKey(Bytes(64, '\0')); }));
        CHECK(Throws([&] { crypto->AgreementPublicKey(Bytes(33, '\0')); }));
        CHECK(Throws([&] { crypto->HkdfSha256("x", "", 255 * 32 + 1); }));
        // Views of nothing, whose pointer is null.
        CHECK_EQ(crypto->Sha256({}), Hex("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
        CHECK_EQ(crypto->HmacSha256({}, {}), Hex("b613679a0814d9ec772f95d778c35fc5ff1697c493715653c6c712144292c5ad"));
        CHECK_EQ(crypto->HkdfSha256({}, {}, 32).size(), 32u);
        CHECK(crypto->Open(key, nonce, {}, crypto->Seal(key, nonce, {}, {})) == Bytes());
        CHECK(crypto->Verify(crypto->SigningPublicKey(key), {}, crypto->Sign(key, {})));
    }
}
