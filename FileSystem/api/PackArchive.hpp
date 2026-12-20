#pragma once

#include "FileSystemApi.hpp"
#include "FileReader.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace FS
{
    // The .hpak package archive: one file holding a package's content, the one definition of its
    // format for the writer (the Cooker) and the reader (a packaged game). Little-endian:
    //
    //   header  48 bytes: magic "HPAK", u32 version, u32 flags, u32 reserved (0),
    //                     u64 table offset, u64 table size, 16-byte archive ID
    //   data    each file's bytes, back to back from offset PACK_HEADER_SIZE, in entry order
    //   table   u32 count, then per entry: u16 path length, path (UTF-8), u64 size, u64 data
    //           offset, u64 first chunk; when encrypted, then one 16-byte tag per chunk; when signed,
    //           then one 32-byte SHA-256 per chunk of its sealed bytes
    //
    // A file's data is read in PACK_CHUNK_SIZE chunks from its offset; chunks are numbered across
    // the whole archive in entry order (an empty file has none), so each has an index of its own.
    // A reader accepts only PACK_VERSION: packages are always rebuilt whole. The one flag is
    // PACK_FLAG_ENCRYPTED; an archive with any other flag set is refused.
    //
    // Encrypted (a PackKey given): the archive ID is random, and the archive's own key is
    // HMAC-SHA256(key, "HPAK archive key" + ID), so nonces can be counters without ever repeating
    // under one key. Each chunk is sealed alone with AES-256-GCM (nonce: u32 0, u64 chunk index), its
    // ciphertext as long as its plaintext and its tag in the table, so a reader decrypts only the
    // chunks it reads. The table is sealed whole (nonce: u32 1, u64 0) with the header as associated
    // data; its size counts its tag. A plain archive's ID is zero.
    //
    // Signed (PACK_FLAG_SIGNED, only with PACK_FLAG_ENCRYPTED; PackSecrets given): a PACK_SIGNATURE_SIZE
    // ECDSA P-256 signature (SHA-256; r then s) of the header followed by the sealed table ends the file,
    // after the table (whose size does not count it). The table holds a SHA-256 of every sealed chunk,
    // checked when the chunk is read, so the signature covers all the data without it being read at
    // open. The GCM tags alone would not: whoever holds the encryption key can change a chunk and keep
    // its tag.
    inline constexpr char     PACK_MAGIC[4]       = { 'H', 'P', 'A', 'K' };
    inline constexpr uint32_t PACK_VERSION        = 2;
    inline constexpr uint64_t PACK_HEADER_SIZE    = 48;
    inline constexpr uint64_t PACK_CHUNK_SIZE     = 64 * 1024;
    inline constexpr uint32_t PACK_FLAG_ENCRYPTED = 1;
    inline constexpr uint32_t PACK_FLAG_SIGNED    = 2;
    inline constexpr size_t   PACK_KEY_SIZE       = 32;
    inline constexpr size_t   PACK_TAG_SIZE       = 16;
    inline constexpr size_t   PACK_DIGEST_SIZE    = 32; // SHA-256
    inline constexpr size_t   PACK_ID_SIZE        = 16;
    inline constexpr size_t   PACK_PUBLIC_KEY_SIZE  = 64; // P-256: X then Y, big-endian
    inline constexpr size_t   PACK_SIGNING_KEY_SIZE = 96; // X, Y, then the private scalar d
    inline constexpr size_t   PACK_SIGNATURE_SIZE   = 64;

    // A 256-bit key an archive is encrypted with. Kept out of logs and files by whoever holds it.
    using PackKey = std::array<std::byte, PACK_KEY_SIZE>;
    using PackPublicKey  = std::array<std::byte, PACK_PUBLIC_KEY_SIZE>;
    using PackSigningKey = std::array<std::byte, PACK_SIGNING_KEY_SIZE>;

    // What a packaged game holds to open its archive: the key it is encrypted with and the public key
    // its signature is checked with. A struct of plain fields (CODING_CONVENTIONS 4.5 waived for key
    // material): copies are allowed, and every copy wipes itself when destroyed.
    struct PackKeys
    {
        PackKey       Encryption{};
        PackPublicKey Verification{};

        PackKeys()                           = default;
        PackKeys(const PackKeys&)            = default;
        PackKeys& operator=(const PackKeys&) = default;
        PackKeys(PackKeys&&)                 = default;
        PackKeys& operator=(PackKeys&&)      = default;
        FILE_SYSTEM_API ~PackKeys();
    };

    // What the packager holds to write an archive: the game's keys and the private key that signs.
    // Never shipped, stored or logged. Like PackKeys, every copy wipes itself when destroyed.
    struct PackSecrets
    {
        PackKeys       Keys;
        PackSigningKey Signing{};

        PackSecrets()                              = default;
        PackSecrets(const PackSecrets&)            = default;
        PackSecrets& operator=(const PackSecrets&) = default;
        PackSecrets(PackSecrets&&)                 = default;
        PackSecrets& operator=(PackSecrets&&)      = default;
        FILE_SYSTEM_API ~PackSecrets();
    };

    // A fresh random encryption key and signing key pair, or nullopt, logged, when the system's
    // cryptography fails.
    [[nodiscard]] FILE_SYSTEM_API std::optional<PackSecrets> GeneratePackSecrets();

    // PackKeys as bytes, the form a packaged game carries them in: a language-neutral RCDATA resource
    // of Game.exe named PACK_KEYS_RESOURCE_NAME, written by packaging. PACK_KEYS_BLOB_SIZE bytes:
    //
    //   [ 0,  4)  magic "HKEY" (PACK_KEYS_BLOB_MAGIC)
    //   [ 4,  8)  u32 version, little-endian (PACK_KEYS_BLOB_VERSION)
    //   [ 8, 40)  PackKeys::Encryption
    //   [40,104)  PackKeys::Verification
    inline constexpr wchar_t                  PACK_KEYS_RESOURCE_NAME[] = L"HEDGEHOG_PACK_KEYS";
    inline constexpr std::array<std::byte, 4> PACK_KEYS_BLOB_MAGIC   = { std::byte{ 'H' }, std::byte{ 'K' },
                                                                         std::byte{ 'E' }, std::byte{ 'Y' } };
    inline constexpr uint32_t                 PACK_KEYS_BLOB_VERSION = 1;
    inline constexpr size_t PACK_KEYS_BLOB_SIZE = 8 + PACK_KEY_SIZE + PACK_PUBLIC_KEY_SIZE;

    // A serialized PackKeys. It holds the encryption key, so like PackKeys it wipes itself when
    // destroyed (CODING_CONVENTIONS 4.5 waived for key material).
    struct PackKeysBlob
    {
        std::array<std::byte, PACK_KEYS_BLOB_SIZE> Bytes{};

        PackKeysBlob()                               = default;
        PackKeysBlob(const PackKeysBlob&)            = default;
        PackKeysBlob& operator=(const PackKeysBlob&) = default;
        PackKeysBlob(PackKeysBlob&&)                 = default;
        PackKeysBlob& operator=(PackKeysBlob&&)      = default;
        FILE_SYSTEM_API ~PackKeysBlob();
    };

    [[nodiscard]] FILE_SYSTEM_API PackKeysBlob SerializePackKeys(const PackKeys& keys) noexcept;

    // The keys in a blob, or nullopt, logged, when it is not one (another size or magic, or another
    // version).
    [[nodiscard]] FILE_SYSTEM_API std::optional<PackKeys> ParsePackKeys(std::span<const std::byte> blob);

    // The key a path inside an archive is found by: backslashes to slashes, repeated slashes, "."
    // and ".." folded, ASCII letters lowered (other bytes kept as they are). nullopt for an empty path,
    // a rooted one, one holding ":" (a drive or a mount), or one whose ".." leaves the archive's root.
    [[nodiscard]] FILE_SYSTEM_API std::optional<std::string> MakePackKey(std::string_view path);

    // One file in an archive. Path is as written (folded, case kept); Size is its byte count.
    struct PackEntry
    {
        std::string Path;
        uint64_t    Size       = 0;
        uint64_t    Offset     = 0; // of its data from the archive's start
        uint64_t    FirstChunk = 0; // archive-wide index of its first chunk
    };

    // Collects files and writes them as one archive. Entries are sorted by key, whatever order they
    // were added in, so equal input gives equal bytes in a plain archive.
    class PackWriter
    {
    public:
        // Adds the file at source under archivePath (a relative path, folded on Write). Nothing is
        // read until Write.
        FILE_SYSTEM_API void Add(std::string archivePath, std::filesystem::path source);

        // Writes the archive to a temporary file beside target, then renames it over target, so a
        // failed write leaves target as it was. False, logged, when a path is invalid, two paths are
        // equal ignoring case, a file's path is also another's folder ("a" and "a/b"), a source cannot
        // be read, or the file cannot be written: replacing an archive that any process has open
        // (PackArchive::Open) fails too. One writer per target.
        [[nodiscard]] FILE_SYSTEM_API bool Write(const std::filesystem::path& target) const;

        // Writes the archive encrypted with key, as above. Each write picks a new archive ID, so two
        // encrypted writes of equal input differ.
        [[nodiscard]] FILE_SYSTEM_API bool Write(const std::filesystem::path& target, const PackKey& key) const;

        // Writes the archive encrypted with secrets.Keys.Encryption and signed with secrets.Signing, as
        // above: what a packaged game ships.
        [[nodiscard]] FILE_SYSTEM_API bool Write(const std::filesystem::path& target, const PackSecrets& secrets) const;

    private:
        [[nodiscard]] bool WriteWith(const std::filesystem::path& target, const PackKey* key,
                                     const PackSigningKey* signing, const PackPublicKey* verification) const;

        std::vector<std::pair<std::string, std::filesystem::path>> m_Files;
    };

    // A read-only archive, memory-mapped: every method is const and safe from any thread without
    // locks. Readers it hands out keep it alive.
    class PackArchive : public std::enable_shared_from_this<PackArchive>
    {
    public:
        // The archive at path, or nullptr, logged, when it cannot be opened or is not a valid archive
        // of this version: every offset and size is checked against the file before use.
        [[nodiscard]] FILE_SYSTEM_API static std::shared_ptr<const PackArchive> Open(
            const std::filesystem::path& path);

        // The encrypted archive at path, opened with key: nullptr, logged, as above, and also when key is
        // wrong, the archive is plain or signed, or its header or table was changed. Open(path) refuses an
        // encrypted archive.
        [[nodiscard]] FILE_SYSTEM_API static std::shared_ptr<const PackArchive> Open(
            const std::filesystem::path& path, const PackKey& key);

        // The signed, encrypted archive at path: its signature is checked with keys.Verification before
        // anything is decrypted, then it opens with keys.Encryption as above. nullptr, logged, for an
        // unsigned archive, one signed with another key, or one whose header or table was changed.
        [[nodiscard]] FILE_SYSTEM_API static std::shared_ptr<const PackArchive> Open(
            const std::filesystem::path& path, const PackKeys& keys);

        FILE_SYSTEM_API ~PackArchive();

        PackArchive(const PackArchive&)            = delete;
        PackArchive& operator=(const PackArchive&) = delete;
        PackArchive(PackArchive&&)                 = delete;
        PackArchive& operator=(PackArchive&&)      = delete;

        // The entry path names (folded by MakePackKey), or nullptr.
        [[nodiscard]] FILE_SYSTEM_API const PackEntry* Find(std::string_view path) const;

        // Every entry, sorted by key.
        [[nodiscard]] FILE_SYSTEM_API const std::vector<PackEntry>& List() const;

        // The whole file path names, or nullopt when there is none, or when it cannot be read (a disk
        // error under the mapping, or too large to hold), or when a chunk of an encrypted archive fails to
        // authenticate (changed or moved data), which alone is logged.
        [[nodiscard]] FILE_SYSTEM_API std::optional<std::vector<std::byte>> Read(std::string_view path) const;

        // A reader over the file path names, or nullptr when there is none. Logs nothing; its Read fails,
        // logged, on a chunk that fails to authenticate. An encrypted reader holds one decrypted chunk.
        [[nodiscard]] FILE_SYSTEM_API std::unique_ptr<FileReader> OpenReader(std::string_view path) const;

    private:
        struct Mapping;
        class EntryReader;

        explicit PackArchive(std::unique_ptr<Mapping> mapping);
        static std::unique_ptr<Mapping> MapFile(const std::filesystem::path& path, std::string& error);
        static std::shared_ptr<const PackArchive> OpenWith(const std::filesystem::path& path, const PackKey* key,
                                                           const PackPublicKey* verification);

        // Decrypts chunk index of entry into out (resized to the chunk). False, logged, when it fails to
        // authenticate or cannot be read.
        [[nodiscard]] bool DecryptChunk(const PackEntry& entry, uint64_t index, std::vector<std::byte>& out) const;

        std::unique_ptr<Mapping>                m_Mapping;
        std::vector<PackEntry>                  m_Entries;
        std::unordered_map<std::string, size_t> m_Index; // key -> entry
        bool                                    m_Encrypted = false;
        PackKey                                 m_ArchiveKey{}; // wiped on destruction
        std::vector<std::byte>                  m_ChunkTags;    // PACK_TAG_SIZE bytes per chunk
        std::vector<std::byte>                  m_ChunkDigests; // PACK_DIGEST_SIZE bytes per chunk, when signed
        bool                                    m_Signed = false;
    };
}
