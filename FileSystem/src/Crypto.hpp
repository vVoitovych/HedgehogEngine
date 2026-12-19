#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <vector>

// Cryptography for packed archives, over Windows CNG (bcrypt.lib); the engine writes none of its own.
// Private to FileSystem: FileSystemTest compiles this source directly. Every function may be called
// from several threads at once (CNG's algorithm pseudo-handles are shared and stateless; key handles
// live inside one call). None throws: failures return nullopt or false. An unexpected CNG failure is
// logged with its NTSTATUS; a wrong key, tag or signature, the expected refusal, is not. Key
// material passing through temporary buffers is wiped before they are freed.
namespace FS::Crypto
{
    inline constexpr size_t AES_KEY_SIZE      = 32; // AES-256
    inline constexpr size_t GCM_NONCE_SIZE    = 12;
    inline constexpr size_t GCM_TAG_SIZE      = 16;
    inline constexpr size_t SHA256_SIZE       = 32;
    inline constexpr size_t ECDSA_PUBLIC_SIZE = 64; // P-256: X then Y, big-endian
    inline constexpr size_t ECDSA_PRIVATE_SIZE = 96; // X, Y, then the private scalar d
    inline constexpr size_t ECDSA_SIGNATURE_SIZE = 64; // r then s

    using Sha256Digest    = std::array<std::byte, SHA256_SIZE>;
    using EcdsaSignature  = std::array<std::byte, ECDSA_SIGNATURE_SIZE>;

    struct EcdsaKeyPair
    {
        std::vector<std::byte> PrivateKey; // ECDSA_PRIVATE_SIZE bytes
        std::vector<std::byte> PublicKey;  // ECDSA_PUBLIC_SIZE bytes
    };

    // Zeroes bytes in a way the compiler cannot drop (key material about to be freed).
    void Wipe(std::span<std::byte> bytes);

    // Fills out from the system's cryptographic random generator.
    [[nodiscard]] bool RandomBytes(std::span<std::byte> out);

    [[nodiscard]] std::optional<Sha256Digest> Sha256(std::span<const std::byte> data);
    [[nodiscard]] std::optional<Sha256Digest> HmacSha256(std::span<const std::byte> key,
                                                         std::span<const std::byte> data);

    // AES-256-GCM. Encrypt returns the ciphertext followed by the GCM_TAG_SIZE-byte tag; Decrypt takes
    // that and returns the plaintext, or nullopt when key, nonce, associated data, ciphertext or tag
    // does not match. A nonce must never be used twice with one key.
    [[nodiscard]] std::optional<std::vector<std::byte>> AesGcmEncrypt(std::span<const std::byte> key,
                                                                      std::span<const std::byte> nonce,
                                                                      std::span<const std::byte> associatedData,
                                                                      std::span<const std::byte> plaintext);
    [[nodiscard]] std::optional<std::vector<std::byte>> AesGcmDecrypt(std::span<const std::byte> key,
                                                                      std::span<const std::byte> nonce,
                                                                      std::span<const std::byte> associatedData,
                                                                      std::span<const std::byte> ciphertextAndTag);

    // ECDSA over P-256 with SHA-256 of the data.
    [[nodiscard]] std::optional<EcdsaKeyPair>   GenerateEcdsaKeyPair();
    [[nodiscard]] std::optional<EcdsaSignature> EcdsaSign(std::span<const std::byte> privateKey,
                                                          std::span<const std::byte> data);
    // False for a wrong signature, a wrong key, changed data or a malformed key.
    [[nodiscard]] bool EcdsaVerify(std::span<const std::byte> publicKey,
                                   std::span<const std::byte> data,
                                   std::span<const std::byte> signature);
}
