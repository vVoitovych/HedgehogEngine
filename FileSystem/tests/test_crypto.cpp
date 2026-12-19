#include "doctest/doctest/doctest.h"

#include "FileSystem/src/Crypto.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

using namespace FS;

namespace
{
    std::vector<std::byte> Hex(std::string_view hex)
    {
        std::vector<std::byte> bytes;
        for (size_t i = 0; i + 1 < hex.size(); i += 2)
        {
            bytes.push_back(static_cast<std::byte>(std::stoi(std::string(hex.substr(i, 2)), nullptr, 16)));
        }
        return bytes;
    }

    std::vector<std::byte> Text(std::string_view text)
    {
        std::vector<std::byte> bytes(text.size());
        std::transform(text.begin(), text.end(), bytes.begin(), [](char c) { return static_cast<std::byte>(c); });
        return bytes;
    }

    template <typename Bytes>
    std::vector<std::byte> ToVector(const Bytes& bytes)
    {
        return std::vector<std::byte>(bytes.begin(), bytes.end());
    }

    std::vector<std::byte> Concat(std::vector<std::byte> a, const std::vector<std::byte>& b)
    {
        a.insert(a.end(), b.begin(), b.end());
        return a;
    }

    // One GCM vector from McGrew and Viega, "The Galois/Counter Mode of Operation", AES-256 test cases.
    struct GcmVector
    {
        const char* Name;
        const char* Key;
        const char* Nonce;
        const char* Aad;
        const char* Plaintext;
        const char* Ciphertext;
        const char* Tag;
    };

    const GcmVector GCM_VECTORS[] = {
        { "test case 13 (empty)", "0000000000000000000000000000000000000000000000000000000000000000",
          "000000000000000000000000", "", "", "", "530f8afbc74536b9a963b4f1c4cb738b" },
        { "test case 14 (one block)", "0000000000000000000000000000000000000000000000000000000000000000",
          "000000000000000000000000", "", "00000000000000000000000000000000", "cea7403d4d606b6e074ec5d3baf39d18",
          "d0d1c8a799996bf0265b98b5d48ab919" },
        { "test case 16 (associated data, partial block)",
          "feffe9928665731c6d6a8f9467308308feffe9928665731c6d6a8f9467308308", "cafebabefacedbaddecaf888",
          "feedfacedeadbeeffeedfacedeadbeefabaddad2",
          "d9313225f88406e5a55909c5aff5269a86a7a9531534f7da2e4c303d8a318a721c3c0c95956809532fcf0e2449a6b525b16aedf5aa0de657ba637b39",
          "522dc1f099567d07f47f37a32a84427d643a8cdcbfe5c0c97598a2bd2555d1aa8cb08e48590dbb3da7b08b1056828838c5f61e6393ba7a0abcc9f662",
          "76fc6ece0f4e1768cddf8853bb2d551b" },
    };
}

TEST_CASE("Crypto - AES-256-GCM matches the published vectors both ways")
{
    for (const GcmVector& vector : GCM_VECTORS)
    {
        CAPTURE(vector.Name);
        const auto key      = Hex(vector.Key);
        const auto nonce    = Hex(vector.Nonce);
        const auto aad      = Hex(vector.Aad);
        const auto plain    = Hex(vector.Plaintext);
        const auto expected = Concat(Hex(vector.Ciphertext), Hex(vector.Tag));

        const auto sealed = Crypto::AesGcmEncrypt(key, nonce, aad, plain);
        REQUIRE(sealed.has_value());
        CHECK(*sealed == expected);

        const auto opened = Crypto::AesGcmDecrypt(key, nonce, aad, expected);
        REQUIRE(opened.has_value());
        CHECK(*opened == plain);
    }
}

TEST_CASE("Crypto - AES-256-GCM refuses any changed byte and wrong inputs")
{
    const GcmVector& vector = GCM_VECTORS[2];
    const auto       key    = Hex(vector.Key);
    const auto       nonce  = Hex(vector.Nonce);
    const auto       aad    = Hex(vector.Aad);
    const auto       sealed = Concat(Hex(vector.Ciphertext), Hex(vector.Tag));
    REQUIRE(Crypto::AesGcmDecrypt(key, nonce, aad, sealed).has_value());

    // Every byte of ciphertext and tag, one at a time.
    for (size_t i = 0; i < sealed.size(); ++i)
    {
        CAPTURE(i);
        auto changed = sealed;
        changed[i] ^= std::byte{ 0x01 };
        CHECK_FALSE(Crypto::AesGcmDecrypt(key, nonce, aad, changed).has_value());
    }

    auto otherKey = key;
    otherKey[0] ^= std::byte{ 0x80 };
    CHECK_FALSE(Crypto::AesGcmDecrypt(otherKey, nonce, aad, sealed).has_value());
    auto otherNonce = nonce;
    otherNonce[11] ^= std::byte{ 0x01 };
    CHECK_FALSE(Crypto::AesGcmDecrypt(key, otherNonce, aad, sealed).has_value());
    auto otherAad = aad;
    otherAad[0] ^= std::byte{ 0x01 };
    CHECK_FALSE(Crypto::AesGcmDecrypt(key, nonce, otherAad, sealed).has_value());

    // Truncated, and malformed sizes.
    CHECK_FALSE(Crypto::AesGcmDecrypt(key, nonce, aad, std::span(sealed).first(sealed.size() - 1)).has_value());
    CHECK_FALSE(Crypto::AesGcmDecrypt(key, nonce, aad, std::span(sealed).first(Crypto::GCM_TAG_SIZE - 1)).has_value());
    CHECK_FALSE(Crypto::AesGcmEncrypt(std::span(key).first(16), nonce, aad, Text("x")).has_value());
    CHECK_FALSE(Crypto::AesGcmEncrypt(key, std::span(nonce).first(8), aad, Text("x")).has_value());
}

TEST_CASE("Crypto - SHA-256 and HMAC-SHA256 match the published vectors")
{
    CHECK(ToVector(*Crypto::Sha256(Text("abc"))) ==
          Hex("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));

    // RFC 4231 test cases 1 and 2.
    const std::vector<std::byte> key1(20, std::byte{ 0x0b });
    CHECK(ToVector(*Crypto::HmacSha256(key1, Text("Hi There"))) ==
          Hex("b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"));
    CHECK(ToVector(*Crypto::HmacSha256(Text("Jefe"), Text("what do ya want for nothing?"))) ==
          Hex("5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"));
}

TEST_CASE("Crypto - random bytes differ between calls")
{
    std::vector<std::byte> a(32);
    std::vector<std::byte> b(32);
    REQUIRE(Crypto::RandomBytes(a));
    REQUIRE(Crypto::RandomBytes(b));
    CHECK(a != b);
    CHECK(Crypto::RandomBytes({}));
}

TEST_CASE("Crypto - ECDSA P-256 signs, verifies and refuses changes")
{
    const auto pair = Crypto::GenerateEcdsaKeyPair();
    REQUIRE(pair.has_value());
    CHECK(pair->PrivateKey.size() == Crypto::ECDSA_PRIVATE_SIZE);
    CHECK(pair->PublicKey.size() == Crypto::ECDSA_PUBLIC_SIZE);

    const auto data      = Text("the file table of an archive");
    const auto signature = Crypto::EcdsaSign(pair->PrivateKey, data);
    REQUIRE(signature.has_value());
    CHECK(Crypto::EcdsaVerify(pair->PublicKey, data, *signature));

    // A changed byte of the data or of the signature.
    for (size_t i = 0; i < data.size(); ++i)
    {
        auto changed = data;
        changed[i] ^= std::byte{ 0x01 };
        CHECK_FALSE(Crypto::EcdsaVerify(pair->PublicKey, changed, *signature));
    }
    for (size_t i = 0; i < signature->size(); ++i)
    {
        auto changed = *signature;
        changed[i] ^= std::byte{ 0x01 };
        CHECK_FALSE(Crypto::EcdsaVerify(pair->PublicKey, data, changed));
    }

    // Another key pair's public key, and malformed keys and signatures.
    const auto other = Crypto::GenerateEcdsaKeyPair();
    REQUIRE(other.has_value());
    CHECK(other->PublicKey != pair->PublicKey);
    CHECK_FALSE(Crypto::EcdsaVerify(other->PublicKey, data, *signature));
    CHECK_FALSE(Crypto::EcdsaVerify(std::span(pair->PublicKey).first(32), data, *signature));
    CHECK_FALSE(Crypto::EcdsaVerify(pair->PublicKey, data, std::span(*signature).first(63)));
    CHECK_FALSE(Crypto::EcdsaSign(std::span(pair->PrivateKey).first(64), data).has_value());
}

TEST_CASE("Crypto - every function is safe from several threads at once")
{
    const GcmVector& vector   = GCM_VECTORS[2];
    const auto       key      = Hex(vector.Key);
    const auto       nonce    = Hex(vector.Nonce);
    const auto       aad      = Hex(vector.Aad);
    const auto       plain    = Hex(vector.Plaintext);
    const auto       expected = Concat(Hex(vector.Ciphertext), Hex(vector.Tag));
    const auto       pair     = Crypto::GenerateEcdsaKeyPair();
    REQUIRE(pair.has_value());

    std::atomic<int>         failures{ 0 };
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t)
    {
        threads.emplace_back(
            [&]
            {
                for (int i = 0; i < 50; ++i)
                {
                    const auto sealed = Crypto::AesGcmEncrypt(key, nonce, aad, plain);
                    const auto opened = Crypto::AesGcmDecrypt(key, nonce, aad, expected);
                    const auto mac    = Crypto::HmacSha256(key, plain);
                    const auto sig    = Crypto::EcdsaSign(pair->PrivateKey, plain);
                    if (!sealed || *sealed != expected || !opened || *opened != plain || !mac || !sig ||
                        !Crypto::EcdsaVerify(pair->PublicKey, plain, *sig))
                    {
                        ++failures;
                    }
                }
            });
    }
    for (std::thread& thread : threads)
    {
        thread.join();
    }
    CHECK(failures.load() == 0);
}

TEST_CASE("Crypto - AES-256-GCM refuses a changed tag on an empty ciphertext")
{
    const GcmVector& vector = GCM_VECTORS[0];
    const auto       key    = Hex(vector.Key);
    const auto       nonce  = Hex(vector.Nonce);
    const auto       sealed = Hex(vector.Tag); // empty ciphertext, tag only
    REQUIRE(Crypto::AesGcmDecrypt(key, nonce, {}, sealed).has_value());
    for (size_t i = 0; i < sealed.size(); ++i)
    {
        CAPTURE(i);
        auto changed = sealed;
        changed[i] ^= std::byte{ 0x01 };
        CHECK_FALSE(Crypto::AesGcmDecrypt(key, nonce, {}, changed).has_value());
    }
}

TEST_CASE("Crypto - empty inputs hash to the published values")
{
    CHECK(ToVector(*Crypto::Sha256({})) == Hex("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    // HMAC-SHA256 with an empty key and empty data.
    CHECK(ToVector(*Crypto::HmacSha256({}, {})) ==
          Hex("b613679a0814d9ec772f95d778c35fc5ff1697c493715653c6c712144292c5ad"));
}

TEST_CASE("Crypto - ECDSA P-256 verifies the RFC 6979 A.2.5 signature of \"sample\"")
{
    const auto publicKey = Concat(Hex("60fed4ba255a9d31c961eb74c6356d68c049b8923b61fa6ce669622e60f29fb6"),
                                  Hex("7903fe1008b8bc99a41ae9e95628bc64f2f1b20c2d7e9f5177a3c294d4462299"));
    const auto signature = Concat(Hex("efd48b2aacb6a8fd1140dd9cd45e81d69d2c877b56aaf991c34d0ea84eaf3716"),
                                  Hex("f7cb1c942d657c41d436c7a1b6e29f65f3e900dbb9aff4064dc4ab2f843acda8"));
    CHECK(Crypto::EcdsaVerify(publicKey, Text("sample"), signature));
    CHECK_FALSE(Crypto::EcdsaVerify(publicKey, Text("test"), signature));
}
