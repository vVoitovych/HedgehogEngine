#include "Crypto.hpp"

#include "Logger/api/Logger.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>

#include <cstdio>
#include <cstring>
#include <limits>
#include <string>

namespace FS::Crypto
{
    namespace
    {
        constexpr ULONG ECC_KEY_BYTES = 32; // P-256 coordinate and scalar size

        // Expected refusals, which are not logged (ntstatus.h clashes with windows.h, so spelt here).
        constexpr NTSTATUS STATUS_AUTH_TAG_MISMATCH_VALUE  = static_cast<NTSTATUS>(0xC000A002L);
        constexpr NTSTATUS STATUS_INVALID_SIGNATURE_VALUE  = static_cast<NTSTATUS>(0xC000A000L);

        // True for success. An unexpected failure is logged with the call that failed and its NTSTATUS;
        // a refusal the caller asked about (a tag or signature that does not match) is not.
        bool Check(NTSTATUS status, const char* call)
        {
            if (status >= 0)
            {
                return true;
            }
            if (status != STATUS_AUTH_TAG_MISMATCH_VALUE && status != STATUS_INVALID_SIGNATURE_VALUE)
            {
                char code[16];
                std::snprintf(code, sizeof(code), "0x%08lX", static_cast<unsigned long>(status));
                LOGERROR("[Crypto] ", call, " failed with NTSTATUS ", std::string(code));
            }
            return false;
        }

        bool FitsUlong(size_t size)
        {
            return size <= std::numeric_limits<ULONG>::max();
        }

        // CNG takes non-const input pointers it never writes through.
        PUCHAR In(std::span<const std::byte> bytes)
        {
            return bytes.empty() ? nullptr : reinterpret_cast<PUCHAR>(const_cast<std::byte*>(bytes.data()));
        }

        // An output pointer CNG never takes for a size query: a null pbOutput asks only for the size
        // and does no work, so an empty output still gets a real (unused) byte.
        PUCHAR Out(std::span<std::byte> bytes, std::byte& emptyStandIn)
        {
            return reinterpret_cast<PUCHAR>(bytes.empty() ? &emptyStandIn : bytes.data());
        }

        // Clears key material or plaintext before its memory is freed.
        class ScopedWipe
        {
        public:
            explicit ScopedWipe(std::span<std::byte> bytes)
                : m_Bytes(bytes)
            {
            }
            ~ScopedWipe() { SecureZeroMemory(m_Bytes.data(), m_Bytes.size()); }

            ScopedWipe(const ScopedWipe&)            = delete;
            ScopedWipe& operator=(const ScopedWipe&) = delete;
            ScopedWipe(ScopedWipe&&)                 = delete;
            ScopedWipe& operator=(ScopedWipe&&)      = delete;

        private:
            std::span<std::byte> m_Bytes;
        };

        // Owns a CNG key handle for the length of one call.
        class KeyHandle
        {
        public:
            KeyHandle() = default;
            ~KeyHandle()
            {
                if (m_Handle)
                {
                    BCryptDestroyKey(m_Handle);
                }
            }

            KeyHandle(const KeyHandle&)            = delete;
            KeyHandle& operator=(const KeyHandle&) = delete;
            KeyHandle(KeyHandle&&)                 = delete;
            KeyHandle& operator=(KeyHandle&&)      = delete;

            BCRYPT_KEY_HANDLE* Out() { return &m_Handle; }
            BCRYPT_KEY_HANDLE  Get() const { return m_Handle; }

        private:
            BCRYPT_KEY_HANDLE m_Handle = nullptr;
        };

        bool ImportAesKey(std::span<const std::byte> key, KeyHandle& handle)
        {
            if (key.size() != AES_KEY_SIZE)
            {
                return false;
            }
            return Check(BCryptGenerateSymmetricKey(BCRYPT_AES_GCM_ALG_HANDLE, handle.Out(), nullptr, 0, In(key),
                                                    static_cast<ULONG>(key.size()), 0),
                         "BCryptGenerateSymmetricKey");
        }

        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO MakeGcmInfo(std::span<const std::byte> nonce,
                                                          std::span<const std::byte> associatedData,
                                                          std::span<std::byte>       tag)
        {
            BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info;
            BCRYPT_INIT_AUTH_MODE_INFO(info);
            info.pbNonce    = In(nonce);
            info.cbNonce    = static_cast<ULONG>(nonce.size());
            info.pbAuthData = In(associatedData);
            info.cbAuthData = static_cast<ULONG>(associatedData.size());
            info.pbTag      = reinterpret_cast<PUCHAR>(tag.data());
            info.cbTag      = static_cast<ULONG>(tag.size());
            return info;
        }

        ULONG EccMagic(bool isPrivate)
        {
            return isPrivate ? BCRYPT_ECDSA_PRIVATE_P256_MAGIC : BCRYPT_ECDSA_PUBLIC_P256_MAGIC;
        }

        bool ImportEccKey(std::span<const std::byte> key, bool isPrivate, KeyHandle& handle)
        {
            const size_t expected = isPrivate ? ECDSA_PRIVATE_SIZE : ECDSA_PUBLIC_SIZE;
            if (key.size() != expected)
            {
                return false;
            }
            std::vector<std::byte> blob(sizeof(BCRYPT_ECCKEY_BLOB) + key.size());
            const ScopedWipe       wipe(blob);
            BCRYPT_ECCKEY_BLOB     header{};
            header.dwMagic = EccMagic(isPrivate);
            header.cbKey   = ECC_KEY_BYTES;
            std::memcpy(blob.data(), &header, sizeof(header));
            std::memcpy(blob.data() + sizeof(header), key.data(), key.size());
            // A malformed key (a point off the curve) is the caller's input, so it is refused quietly.
            return BCryptImportKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, nullptr,
                                       isPrivate ? BCRYPT_ECCPRIVATE_BLOB : BCRYPT_ECCPUBLIC_BLOB, handle.Out(),
                                       reinterpret_cast<PUCHAR>(blob.data()), static_cast<ULONG>(blob.size()),
                                       0) >= 0;
        }

        // The key bytes (X, Y and, for a private blob, d) after the blob header, or nullopt.
        std::optional<std::vector<std::byte>> ExportEccKey(BCRYPT_KEY_HANDLE key, bool isPrivate)
        {
            const LPCWSTR          type     = isPrivate ? BCRYPT_ECCPRIVATE_BLOB : BCRYPT_ECCPUBLIC_BLOB;
            const size_t           expected = isPrivate ? ECDSA_PRIVATE_SIZE : ECDSA_PUBLIC_SIZE;
            std::vector<std::byte> blob(sizeof(BCRYPT_ECCKEY_BLOB) + expected);
            const ScopedWipe       wipe(blob);
            ULONG                  written = 0;
            if (!Check(BCryptExportKey(key, nullptr, type, reinterpret_cast<PUCHAR>(blob.data()),
                                       static_cast<ULONG>(blob.size()), &written, 0),
                       "BCryptExportKey") ||
                written != blob.size())
            {
                return std::nullopt;
            }
            BCRYPT_ECCKEY_BLOB header{};
            std::memcpy(&header, blob.data(), sizeof(header));
            if (header.dwMagic != EccMagic(isPrivate) || header.cbKey != ECC_KEY_BYTES)
            {
                LOGERROR("[Crypto] BCryptExportKey gave an unexpected P-256 key blob");
                return std::nullopt;
            }
            return std::vector<std::byte>(blob.begin() + sizeof(BCRYPT_ECCKEY_BLOB), blob.end());
        }
    }

    void Wipe(std::span<std::byte> bytes)
    {
        SecureZeroMemory(bytes.data(), bytes.size());
    }

    bool RandomBytes(std::span<std::byte> out)
    {
        if (out.empty())
        {
            return true;
        }
        if (!FitsUlong(out.size()))
        {
            return false;
        }
        return Check(BCryptGenRandom(BCRYPT_RNG_ALG_HANDLE, reinterpret_cast<PUCHAR>(out.data()),
                                     static_cast<ULONG>(out.size()), 0),
                     "BCryptGenRandom");
    }

    std::optional<Sha256Digest> Sha256(std::span<const std::byte> data)
    {
        if (!FitsUlong(data.size()))
        {
            return std::nullopt;
        }
        Sha256Digest digest{};
        if (!Check(BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, In(data), static_cast<ULONG>(data.size()),
                              reinterpret_cast<PUCHAR>(digest.data()), static_cast<ULONG>(digest.size())),
                   "BCryptHash(SHA-256)"))
        {
            return std::nullopt;
        }
        return digest;
    }

    std::optional<Sha256Digest> HmacSha256(std::span<const std::byte> key, std::span<const std::byte> data)
    {
        if (!FitsUlong(key.size()) || !FitsUlong(data.size()))
        {
            return std::nullopt;
        }
        Sha256Digest digest{};
        if (!Check(BCryptHash(BCRYPT_HMAC_SHA256_ALG_HANDLE, In(key), static_cast<ULONG>(key.size()), In(data),
                              static_cast<ULONG>(data.size()), reinterpret_cast<PUCHAR>(digest.data()),
                              static_cast<ULONG>(digest.size())),
                   "BCryptHash(HMAC-SHA256)"))
        {
            return std::nullopt;
        }
        return digest;
    }

    std::optional<std::vector<std::byte>> AesGcmEncrypt(std::span<const std::byte> key,
                                                        std::span<const std::byte> nonce,
                                                        std::span<const std::byte> associatedData,
                                                        std::span<const std::byte> plaintext)
    {
        if (nonce.size() != GCM_NONCE_SIZE || !FitsUlong(associatedData.size()) ||
            !FitsUlong(plaintext.size() + GCM_TAG_SIZE))
        {
            return std::nullopt;
        }
        KeyHandle handle;
        if (!ImportAesKey(key, handle))
        {
            return std::nullopt;
        }

        std::vector<std::byte>                output(plaintext.size() + GCM_TAG_SIZE);
        const std::span<std::byte>            ciphertext(output.data(), plaintext.size());
        const std::span<std::byte>            tag(output.data() + plaintext.size(), GCM_TAG_SIZE);
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info = MakeGcmInfo(nonce, associatedData, tag);
        std::byte                             emptyStandIn{};
        ULONG                                 written = 0;
        if (!Check(BCryptEncrypt(handle.Get(), In(plaintext), static_cast<ULONG>(plaintext.size()), &info, nullptr, 0,
                                 Out(ciphertext, emptyStandIn), static_cast<ULONG>(ciphertext.size()), &written, 0),
                   "BCryptEncrypt") ||
            written != plaintext.size())
        {
            return std::nullopt;
        }
        return output;
    }

    std::optional<std::vector<std::byte>> AesGcmDecrypt(std::span<const std::byte> key,
                                                        std::span<const std::byte> nonce,
                                                        std::span<const std::byte> associatedData,
                                                        std::span<const std::byte> ciphertextAndTag)
    {
        if (nonce.size() != GCM_NONCE_SIZE || ciphertextAndTag.size() < GCM_TAG_SIZE ||
            !FitsUlong(associatedData.size()) || !FitsUlong(ciphertextAndTag.size()))
        {
            return std::nullopt;
        }
        KeyHandle handle;
        if (!ImportAesKey(key, handle))
        {
            return std::nullopt;
        }

        const size_t                        size       = ciphertextAndTag.size() - GCM_TAG_SIZE;
        const auto                          ciphertext = ciphertextAndTag.first(size);
        std::array<std::byte, GCM_TAG_SIZE> tag{};
        std::memcpy(tag.data(), ciphertextAndTag.data() + size, GCM_TAG_SIZE);

        std::vector<std::byte>                plaintext(size);
        BCRYPT_AUTHENTICATED_CIPHER_MODE_INFO info = MakeGcmInfo(nonce, associatedData, tag);
        std::byte                             emptyStandIn{};
        ULONG                                 written = 0;
        // A tag that does not match (STATUS_AUTH_TAG_MISMATCH) fails here, and whatever was written is wiped.
        if (!Check(BCryptDecrypt(handle.Get(), In(ciphertext), static_cast<ULONG>(size), &info, nullptr, 0,
                                 Out(plaintext, emptyStandIn), static_cast<ULONG>(size), &written, 0),
                   "BCryptDecrypt") ||
            written != size)
        {
            SecureZeroMemory(plaintext.data(), plaintext.size());
            return std::nullopt;
        }
        return plaintext;
    }

    std::optional<EcdsaKeyPair> GenerateEcdsaKeyPair()
    {
        KeyHandle handle;
        if (!Check(BCryptGenerateKeyPair(BCRYPT_ECDSA_P256_ALG_HANDLE, handle.Out(), 256, 0),
                   "BCryptGenerateKeyPair") ||
            !Check(BCryptFinalizeKeyPair(handle.Get(), 0), "BCryptFinalizeKeyPair"))
        {
            return std::nullopt;
        }
        auto privateKey = ExportEccKey(handle.Get(), true);
        auto publicKey  = ExportEccKey(handle.Get(), false);
        if (!privateKey || !publicKey)
        {
            return std::nullopt;
        }
        return EcdsaKeyPair{ std::move(*privateKey), std::move(*publicKey) };
    }

    std::optional<EcdsaSignature> EcdsaSign(std::span<const std::byte> privateKey, std::span<const std::byte> data)
    {
        auto      digest = Sha256(data);
        KeyHandle handle;
        if (!digest || !ImportEccKey(privateKey, true, handle))
        {
            return std::nullopt;
        }
        EcdsaSignature signature{};
        ULONG          written = 0;
        if (!Check(BCryptSignHash(handle.Get(), nullptr, reinterpret_cast<PUCHAR>(digest->data()),
                                  static_cast<ULONG>(digest->size()), reinterpret_cast<PUCHAR>(signature.data()),
                                  static_cast<ULONG>(signature.size()), &written, 0),
                   "BCryptSignHash") ||
            written != signature.size())
        {
            return std::nullopt;
        }
        return signature;
    }

    bool EcdsaVerify(std::span<const std::byte> publicKey,
                     std::span<const std::byte> data,
                     std::span<const std::byte> signature)
    {
        if (signature.size() != ECDSA_SIGNATURE_SIZE)
        {
            return false;
        }
        auto      digest = Sha256(data);
        KeyHandle handle;
        if (!digest || !ImportEccKey(publicKey, false, handle))
        {
            return false;
        }
        return Check(BCryptVerifySignature(handle.Get(), nullptr, reinterpret_cast<PUCHAR>(digest->data()),
                                           static_cast<ULONG>(digest->size()), In(signature),
                                           static_cast<ULONG>(signature.size()), 0),
                     "BCryptVerifySignature");
    }
}
