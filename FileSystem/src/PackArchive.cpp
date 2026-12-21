#include "FileSystem/api/PackArchive.hpp"

#include "Crypto.hpp"
#include "PackFormat.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <cstring>
#include <exception>
#include <limits>
#include <span>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace FS
{
    std::optional<std::string> MakePackKey(std::string_view path)
    {
        std::optional<std::string> key = PackFormat::FoldPath(path);
        if (key)
        {
            std::transform(key->begin(), key->end(), key->begin(),
                           [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
        }
        return key;
    }

    // The archive file mapped read-only. The file is opened without write sharing, so its bytes
    // cannot change under the mapping.
    struct PackArchive::Mapping
    {
        HANDLE           File    = INVALID_HANDLE_VALUE;
        HANDLE           Section = nullptr;
        const std::byte* Data    = nullptr;
        uint64_t         Size    = 0;

        Mapping()                          = default;
        Mapping(const Mapping&)            = delete;
        Mapping& operator=(const Mapping&) = delete;
        Mapping(Mapping&&)                 = delete;
        Mapping& operator=(Mapping&&)      = delete;

        ~Mapping()
        {
            if (Data)
            {
                UnmapViewOfFile(Data);
            }
            if (Section)
            {
                CloseHandle(Section);
            }
            if (File != INVALID_HANDLE_VALUE)
            {
                CloseHandle(File);
            }
        }
    };

    namespace
    {
        // Copies count mapped bytes. False when the disk fails under the mapping, which Windows raises
        // as EXCEPTION_IN_PAGE_ERROR rather than as an error code.
        bool CopyMapped(std::byte* to, const std::byte* from, size_t count) noexcept
        {
            __try
            {
                std::memcpy(to, from, count);
                return true;
            }
            __except (GetExceptionCode() == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER
                                                                    : EXCEPTION_CONTINUE_SEARCH)
            {
                return false;
            }
        }
    }

    // A FileReader over one entry's bytes in a mapped archive, which it keeps alive. An encrypted
    // entry is read through one decrypted chunk at a time.
    class PackArchive::EntryReader final : public FileReader
    {
    public:
        EntryReader(std::shared_ptr<const PackArchive> archive, const PackEntry& entry)
            : m_Archive(std::move(archive))
            , m_Entry(entry)
        {
        }

        std::optional<size_t> Read(std::span<std::byte> buffer) override
        {
            const uint64_t count = std::min<uint64_t>(buffer.size(), m_Entry.Size - m_Cursor);
            if (!m_Archive->m_Encrypted)
            {
                if (count != 0 &&
                    !CopyMapped(buffer.data(), m_Archive->m_Mapping->Data + m_Entry.Offset + m_Cursor,
                                static_cast<size_t>(count)))
                {
                    return std::nullopt;
                }
                m_Cursor += count;
                return static_cast<size_t>(count);
            }

            // The cursor moves only when the whole read succeeds, and nothing thrown leaves the DLL.
            try
            {
                uint64_t cursor = m_Cursor;
                uint64_t done   = 0;
                while (done < count)
                {
                    const uint64_t index = cursor / PACK_CHUNK_SIZE;
                    if (index != m_ChunkIndex)
                    {
                        m_ChunkIndex = NO_CHUNK;
                        if (!m_Archive->DecryptChunk(m_Entry, index, m_Chunk))
                        {
                            return std::nullopt;
                        }
                        m_ChunkIndex = index;
                    }
                    const uint64_t within = cursor - index * PACK_CHUNK_SIZE;
                    const uint64_t piece  = std::min<uint64_t>(count - done, m_Chunk.size() - within);
                    std::memcpy(buffer.data() + done, m_Chunk.data() + within, static_cast<size_t>(piece));
                    done   += piece;
                    cursor += piece;
                }
                m_Cursor = cursor;
                return static_cast<size_t>(count);
            }
            catch (const std::exception&)
            {
                m_ChunkIndex = NO_CHUNK;
                return std::nullopt; // out of memory
            }
        }

        bool Seek(uint64_t offset) override
        {
            if (offset > m_Entry.Size)
            {
                return false;
            }
            m_Cursor = offset;
            return true;
        }

        uint64_t Tell() const override { return m_Cursor; }
        uint64_t GetSize() const override { return m_Entry.Size; }

    private:
        static constexpr uint64_t NO_CHUNK = ~uint64_t{ 0 };

        std::shared_ptr<const PackArchive> m_Archive;
        const PackEntry&                   m_Entry; // owned by m_Archive
        uint64_t                           m_Cursor     = 0;
        uint64_t                           m_ChunkIndex = NO_CHUNK;
        std::vector<std::byte>             m_Chunk; // the decrypted chunk m_ChunkIndex
    };

    PackArchive::PackArchive(std::unique_ptr<Mapping> mapping)
        : m_Mapping(std::move(mapping))
    {
    }

    static_assert(PACK_PUBLIC_KEY_SIZE == Crypto::ECDSA_PUBLIC_SIZE);
    static_assert(PACK_SIGNING_KEY_SIZE == Crypto::ECDSA_PRIVATE_SIZE);
    static_assert(PACK_SIGNATURE_SIZE == Crypto::ECDSA_SIGNATURE_SIZE);

    PackKeys::~PackKeys()
    {
        Crypto::Wipe(Encryption);
        Crypto::Wipe(Verification);
    }

    PackSecrets::~PackSecrets()
    {
        Crypto::Wipe(Signing);
    }

    PackKeysBlob::~PackKeysBlob()
    {
        Crypto::Wipe(Bytes);
    }

    namespace
    {
        constexpr size_t BLOB_VERSION_OFFSET      = 4;
        constexpr size_t BLOB_ENCRYPTION_OFFSET   = 8;
        constexpr size_t BLOB_VERIFICATION_OFFSET = BLOB_ENCRYPTION_OFFSET + PACK_KEY_SIZE;
        static_assert(BLOB_VERIFICATION_OFFSET + PACK_PUBLIC_KEY_SIZE == PACK_KEYS_BLOB_SIZE);
    }

    PackKeysBlob SerializePackKeys(const PackKeys& keys) noexcept
    {
        PackKeysBlob blob;
        std::copy(PACK_KEYS_BLOB_MAGIC.begin(), PACK_KEYS_BLOB_MAGIC.end(), blob.Bytes.begin());
        for (size_t i = 0; i < 4; ++i)
        {
            blob.Bytes[BLOB_VERSION_OFFSET + i] = static_cast<std::byte>((PACK_KEYS_BLOB_VERSION >> (8 * i)) & 0xFF);
        }
        std::copy(keys.Encryption.begin(), keys.Encryption.end(), blob.Bytes.begin() + BLOB_ENCRYPTION_OFFSET);
        std::copy(keys.Verification.begin(), keys.Verification.end(), blob.Bytes.begin() + BLOB_VERIFICATION_OFFSET);
        return blob;
    }

    std::optional<PackKeys> ParsePackKeys(std::span<const std::byte> blob)
    {
        try // the log can throw bad_alloc, which must not leave the DLL
        {
            if (blob.size() != PACK_KEYS_BLOB_SIZE ||
                !std::equal(PACK_KEYS_BLOB_MAGIC.begin(), PACK_KEYS_BLOB_MAGIC.end(), blob.begin()))
            {
                LOGERROR("[Pack] The keys are not a key blob (" + std::to_string(blob.size()) + " bytes).");
                return std::nullopt;
            }
            uint32_t version = 0;
            for (size_t i = 0; i < 4; ++i)
            {
                version |= static_cast<uint32_t>(blob[BLOB_VERSION_OFFSET + i]) << (8 * i);
            }
            if (version != PACK_KEYS_BLOB_VERSION)
            {
                LOGERROR("[Pack] The keys are a version " + std::to_string(version) + " blob, not version " +
                         std::to_string(PACK_KEYS_BLOB_VERSION) + ".");
                return std::nullopt;
            }
        }
        catch (const std::exception&)
        {
            return std::nullopt;
        }
        PackKeys keys;
        std::copy_n(blob.begin() + BLOB_ENCRYPTION_OFFSET, PACK_KEY_SIZE, keys.Encryption.begin());
        std::copy_n(blob.begin() + BLOB_VERIFICATION_OFFSET, PACK_PUBLIC_KEY_SIZE, keys.Verification.begin());
        return keys;
    }

    std::optional<PackSecrets> GeneratePackSecrets()
    {
        try
        {
            PackSecrets                         secrets;
            std::optional<Crypto::EcdsaKeyPair> pair = Crypto::GenerateEcdsaKeyPair();
            const bool made = Crypto::RandomBytes(secrets.Keys.Encryption) && pair &&
                              pair->PublicKey.size() == PACK_PUBLIC_KEY_SIZE &&
                              pair->PrivateKey.size() == PACK_SIGNING_KEY_SIZE;
            if (made)
            {
                std::copy(pair->PublicKey.begin(), pair->PublicKey.end(), secrets.Keys.Verification.begin());
                std::copy(pair->PrivateKey.begin(), pair->PrivateKey.end(), secrets.Signing.begin());
            }
            if (pair)
            {
                Crypto::Wipe(pair->PrivateKey);
            }
            if (!made)
            {
                LOGERROR("[Pack] No archive keys could be made: the system's cryptography failed.");
                return std::nullopt;
            }
            return secrets;
        }
        catch (const std::exception& exception)
        {
            LOGERROR("[Pack] No archive keys could be made: ", exception.what(), ".");
            return std::nullopt;
        }
    }

    namespace
    {
        // Runs open, so that nothing it throws (an allocation failing) leaves the DLL.
        template<typename Open>
        std::shared_ptr<const PackArchive> Guarded(const Open& open)
        {
            try
            {
                return open();
            }
            catch (const std::exception& exception)
            {
                LOGERROR("[Pack] An archive cannot be opened: ", exception.what(), ".");
                return nullptr;
            }
        }
    }


    PackArchive::~PackArchive()
    {
        Crypto::Wipe(m_ArchiveKey);
    }

    std::shared_ptr<const PackArchive> PackArchive::Open(const std::filesystem::path& path)
    {
        return Guarded([&] { return OpenWith(path, nullptr, nullptr); });
    }

    std::shared_ptr<const PackArchive> PackArchive::Open(const std::filesystem::path& path, const PackKey& key)
    {
        return Guarded([&] { return OpenWith(path, &key, nullptr); });
    }

    std::shared_ptr<const PackArchive> PackArchive::Open(const std::filesystem::path& path, const PackKeys& keys)
    {
        return Guarded([&] { return OpenWith(path, &keys.Encryption, &keys.Verification); });
    }

    std::shared_ptr<const PackArchive> PackArchive::OpenWith(const std::filesystem::path& path, const PackKey* key,
                                                             const PackPublicKey* verification)
    {
        std::string label;
        try
        {
            label = path.string();
        }
        catch (const std::exception&)
        {
            label = "(a path outside the code page)";
        }

        std::string error;
        std::unique_ptr<Mapping> mapping = MapFile(path, error);
        if (!mapping)
        {
            LOGERROR("[Pack] ", label, " cannot be opened: ", error, ".");
            return nullptr;
        }

        const std::span<const std::byte>        bytes(mapping->Data, static_cast<size_t>(mapping->Size));
        const std::optional<PackFormat::Header> header = PackFormat::ParseHeader(bytes, error);
        if (!header)
        {
            LOGERROR("[Pack] ", label, " is not a valid archive: ", error, ".");
            return nullptr;
        }
        // The signature first, so opening with PackKeys names what matters: an archive not signed for it.
        const bool signedArchive = (header->Flags & PACK_FLAG_SIGNED) != 0;
        if (signedArchive != (verification != nullptr))
        {
            LOGERROR("[Pack] ", label,
                     signedArchive ? " is signed: open it with its PackKeys, so its signature is checked."
                                   : " is not signed, so it is refused: only an archive signed for this game opens.");
            return nullptr;
        }
        const bool encrypted = (header->Flags & PACK_FLAG_ENCRYPTED) != 0;
        if (encrypted != (key != nullptr))
        {
            LOGERROR("[Pack] ", label,
                     encrypted ? " is encrypted, and no key was given." : " is not encrypted, but a key was given.");
            return nullptr;
        }

        // One copy of the header, the table and the signature, which every check below and the decryption
        // use: the file cannot change between the signature check and what is read.
        const size_t           tableSize = static_cast<size_t>(header->TableSize);
        const size_t           trailer   = signedArchive ? PACK_SIGNATURE_SIZE : 0;
        std::vector<std::byte> frozen(PACK_HEADER_SIZE + tableSize + trailer);
        if (!CopyMapped(frozen.data(), bytes.data(), PACK_HEADER_SIZE) ||
            !CopyMapped(frozen.data() + PACK_HEADER_SIZE, bytes.data() + header->TableOffset, tableSize + trailer))
        {
            LOGERROR("[Pack] ", label, " cannot be opened: it cannot be read.");
            return nullptr;
        }
        const std::vector<std::byte> parsedHeader = PackFormat::WriteHeader(*header);
        if (!std::equal(parsedHeader.begin(), parsedHeader.end(), frozen.begin()))
        {
            LOGERROR("[Pack] ", label, " cannot be opened: it changed while it was being opened.");
            return nullptr;
        }
        const std::span<const std::byte> frozenBytes(frozen);
        const std::span<const std::byte> headerBytes = frozenBytes.first(PACK_HEADER_SIZE);
        const std::span<const std::byte> sealedTable = frozenBytes.subspan(PACK_HEADER_SIZE, tableSize);

        std::shared_ptr<PackArchive> archive(new PackArchive(std::move(mapping)));
        if (signedArchive)
        {
            // Before anything is decrypted: the header and the sealed table, which holds every chunk's tag and digest.
            if (!Crypto::EcdsaVerify(*verification, frozenBytes.first(PACK_HEADER_SIZE + tableSize),
                                     frozenBytes.last(PACK_SIGNATURE_SIZE)))
            {
                LOGERROR("[Pack] ", label,
                         " cannot be opened: its signature does not match (signed with another key, or changed).");
                return nullptr;
            }
        }
        std::optional<PackFormat::Table> table;
        if (encrypted)
        {
            std::optional<PackKey> archiveKey = PackFormat::DeriveArchiveKey(*key, header->Id);
            if (!archiveKey)
            {
                LOGERROR("[Pack] ", label, " cannot be opened: no archive key could be made.");
                return nullptr;
            }
            archive->m_Encrypted  = true;
            archive->m_ArchiveKey = *archiveKey;
            Crypto::Wipe(*archiveKey);

            // A wrong key, or a change to the header or the table, fails here.
            const std::optional<std::vector<std::byte>> plain = Crypto::AesGcmDecrypt(
                archive->m_ArchiveKey, PackFormat::TableNonce(), headerBytes, sealedTable);
            if (!plain)
            {
                LOGERROR("[Pack] ", label,
                         " cannot be opened: its table fails to authenticate (a wrong key, or a changed archive).");
                return nullptr;
            }
            table = PackFormat::ParseTable(*plain, header->TableOffset, true, signedArchive, error);
        }
        else
        {
            table = PackFormat::ParseTable(sealedTable, header->TableOffset, false, false, error);
        }
        if (!table)
        {
            LOGERROR("[Pack] ", label, " is not a valid archive: ", error, ".");
            return nullptr;
        }

        archive->m_Entries      = std::move(table->Entries);
        archive->m_ChunkTags    = std::move(table->ChunkTags);
        archive->m_ChunkDigests = std::move(table->ChunkDigests);
        archive->m_Signed       = signedArchive;
        archive->m_Index.reserve(archive->m_Entries.size());
        for (size_t i = 0; i < archive->m_Entries.size(); ++i)
        {
            const std::optional<std::string> entryKey = MakePackKey(archive->m_Entries[i].Path);
            if (!entryKey || !archive->m_Index.emplace(*entryKey, i).second)
            {
                LOGERROR("[Pack] ", label, " is not a valid archive: entry '", archive->m_Entries[i].Path,
                         "' is invalid or repeated.");
                return nullptr;
            }
        }
        return archive;
    }

    bool PackArchive::DecryptChunk(const PackEntry& entry, uint64_t index, std::vector<std::byte>& out) const
    {
        const uint64_t start  = index * PACK_CHUNK_SIZE;
        const size_t   length = static_cast<size_t>(std::min<uint64_t>(PACK_CHUNK_SIZE, entry.Size - start));
        const uint64_t chunk  = entry.FirstChunk + index;
        if (chunk >= m_ChunkTags.size() / PACK_TAG_SIZE)
        {
            return false; // ParseTable makes this impossible; kept so a later change cannot read past the tags
        }

        std::vector<std::byte> sealed(length + PACK_TAG_SIZE);
        if (!CopyMapped(sealed.data(), m_Mapping->Data + entry.Offset + start, length))
        {
            return false; // a disk error, not a changed archive
        }
        std::memcpy(sealed.data() + length, m_ChunkTags.data() + chunk * PACK_TAG_SIZE, PACK_TAG_SIZE);

        // Signed: the chunk must be the one the signed table names. Its GCM tag cannot show that, since whoever
        // holds the encryption key can change a chunk and keep its tag.
        if (m_Signed)
        {
            const std::optional<Crypto::Sha256Digest> digest = Crypto::Sha256(std::span(sealed.data(), length));
            if (!digest || chunk >= m_ChunkDigests.size() / PACK_DIGEST_SIZE ||
                std::memcmp(digest->data(), m_ChunkDigests.data() + chunk * PACK_DIGEST_SIZE, PACK_DIGEST_SIZE) != 0)
            {
                LOGERROR("[Pack] Chunk ", index, " of '", entry.Path,
                         "' does not match its signed digest: the archive was changed.");
                return false;
            }
        }

        // A changed byte, or a chunk moved from elsewhere (its nonce is its index), fails here.
        std::optional<std::vector<std::byte>> plain =
            Crypto::AesGcmDecrypt(m_ArchiveKey, PackFormat::ChunkNonce(chunk), {}, sealed);
        if (!plain)
        {
            LOGERROR("[Pack] Chunk ", index, " of '", entry.Path, "' fails to authenticate: the archive was changed.");
            return false;
        }
        out = std::move(*plain);
        return true;
    }

    const PackEntry* PackArchive::Find(std::string_view path) const
    {
        const std::optional<std::string> key = MakePackKey(path);
        if (!key)
        {
            return nullptr;
        }
        const auto found = m_Index.find(*key);
        return found != m_Index.end() ? &m_Entries[found->second] : nullptr;
    }

    const std::vector<PackEntry>& PackArchive::List() const
    {
        return m_Entries;
    }

    std::optional<std::vector<std::byte>> PackArchive::Read(std::string_view path) const
    {
        const PackEntry* entry = Find(path);
        if (!entry)
        {
            return std::nullopt;
        }
        try
        {
            std::vector<std::byte> bytes(static_cast<size_t>(entry->Size));
            if (!m_Encrypted)
            {
                if (!CopyMapped(bytes.data(), m_Mapping->Data + entry->Offset, bytes.size()))
                {
                    return std::nullopt;
                }
                return bytes;
            }
            std::vector<std::byte> chunk;
            for (uint64_t index = 0; index < PackFormat::ChunkCount(entry->Size); ++index)
            {
                if (!DecryptChunk(*entry, index, chunk))
                {
                    return std::nullopt;
                }
                std::memcpy(bytes.data() + index * PACK_CHUNK_SIZE, chunk.data(), chunk.size());
            }
            return bytes;
        }
        catch (const std::exception&)
        {
            return std::nullopt; // too large to hold
        }
    }

    std::unique_ptr<FileReader> PackArchive::OpenReader(std::string_view path) const
    {
        const PackEntry* entry = Find(path);
        if (!entry)
        {
            return nullptr;
        }
        return std::make_unique<EntryReader>(shared_from_this(), *entry);
    }

    namespace
    {
        std::string LastError()
        {
            return "Windows error " + std::to_string(GetLastError());
        }
    }

    std::unique_ptr<PackArchive::Mapping> PackArchive::MapFile(const std::filesystem::path& path, std::string& error)
    {
        auto mapping  = std::make_unique<PackArchive::Mapping>();
        mapping->File = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL | FILE_FLAG_RANDOM_ACCESS, nullptr);
        if (mapping->File == INVALID_HANDLE_VALUE)
        {
            error = LastError();
            return nullptr;
        }
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(mapping->File, &size))
        {
            error = LastError();
            return nullptr;
        }
        if (static_cast<uint64_t>(size.QuadPart) < PACK_HEADER_SIZE)
        {
            error = "it is shorter than a header";
            return nullptr;
        }
        if (static_cast<uint64_t>(size.QuadPart) > std::numeric_limits<size_t>::max())
        {
            error = "it is too large to map";
            return nullptr;
        }
        mapping->Size    = static_cast<uint64_t>(size.QuadPart);
        mapping->Section = CreateFileMappingW(mapping->File, nullptr, PAGE_READONLY, 0, 0, nullptr);
        if (!mapping->Section)
        {
            error = LastError();
            return nullptr;
        }
        mapping->Data = static_cast<const std::byte*>(MapViewOfFile(mapping->Section, FILE_MAP_READ, 0, 0, 0));
        if (!mapping->Data)
        {
            error = LastError();
            return nullptr;
        }
        return mapping;
    }
}
