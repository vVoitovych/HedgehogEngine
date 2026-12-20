#include "FileSystem/api/PackArchive.hpp"

#include "Crypto.hpp"
#include "PackFormat.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <exception>
#include <fstream>
#include <limits>
#include <span>
#include <system_error>

namespace FS
{
    namespace
    {
        constexpr size_t MAX_PATH_BYTES = std::numeric_limits<uint16_t>::max();

        std::string Describe(const std::filesystem::path& path)
        {
            try
            {
                return path.string();
            }
            catch (const std::exception&)
            {
                return "(a path outside the code page)";
            }
        }

        struct Pending
        {
            std::string           Key;
            std::string           Path;
            std::filesystem::path Source;
        };

        bool WriteBytes(std::ofstream& out, std::span<const std::byte> bytes)
        {
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            return static_cast<bool>(out);
        }

        // The archive key chunks are sealed with, and the tags of the chunks sealed so far.
        class Sealing
        {
        public:
            Sealing() = default;
            ~Sealing() { Crypto::Wipe(Key); }
            Sealing(const Sealing&)            = delete;
            Sealing& operator=(const Sealing&) = delete;
            Sealing(Sealing&&)                 = delete;
            Sealing& operator=(Sealing&&)      = delete;

            PackKey                Key{};
            std::vector<std::byte> Tags;
            bool                   Digest = false; // signed: a SHA-256 of each sealed chunk too
            std::vector<std::byte> Digests;
        };

        // Appends source to out, its chunks sealed from firstChunk on when sealing is given; its byte count
        // in size. False when it cannot be read or a chunk cannot be sealed.
        bool CopyFile(std::ofstream& out, const std::filesystem::path& source, uint64_t firstChunk, Sealing* sealing,
                      uint64_t& size)
        {
            std::error_code error;
            if (!std::filesystem::is_regular_file(source, error))
            {
                return false;
            }
            std::ifstream in(source, std::ios::binary);
            if (!in)
            {
                return false;
            }
            std::vector<char> buffer(PACK_CHUNK_SIZE);
            size = 0;
            while (in)
            {
                in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                const std::streamsize count = in.gcount();
                if (count <= 0)
                {
                    continue;
                }
                if (sealing)
                {
                    // Each read but the last fills the buffer, so one read is one chunk: a short read anywhere
                    // else would seal two pieces under one nonce.
                    assert(size % PACK_CHUNK_SIZE == 0 && "a chunk was sealed short of the file's end");
                    const uint64_t                          index  = firstChunk + size / PACK_CHUNK_SIZE;
                    const PackFormat::Nonce                 nonce  = PackFormat::ChunkNonce(index);
                    const std::optional<std::vector<std::byte>> sealed = Crypto::AesGcmEncrypt(
                        sealing->Key, nonce, {}, std::as_bytes(std::span(buffer.data(), static_cast<size_t>(count))));
                    if (!sealed)
                    {
                        return false;
                    }
                    out.write(reinterpret_cast<const char*>(sealed->data()), count);
                    sealing->Tags.insert(sealing->Tags.end(), sealed->end() - PACK_TAG_SIZE, sealed->end());
                    if (sealing->Digest)
                    {
                        const std::optional<Crypto::Sha256Digest> digest =
                            Crypto::Sha256(std::span(sealed->data(), static_cast<size_t>(count)));
                        if (!digest)
                        {
                            return false;
                        }
                        sealing->Digests.insert(sealing->Digests.end(), digest->begin(), digest->end());
                    }
                }
                else
                {
                    out.write(buffer.data(), count);
                }
                size += static_cast<uint64_t>(count);
            }
            return in.eof() && static_cast<bool>(out);
        }
    }

    void PackWriter::Add(std::string archivePath, std::filesystem::path source)
    {
        m_Files.emplace_back(std::move(archivePath), std::move(source));
    }

    namespace
    {
        bool WriteArchive(const std::vector<std::pair<std::string, std::filesystem::path>>& files,
                          const std::filesystem::path& target, const PackKey* key, const PackSigningKey* signing,
                          const PackPublicKey* verification, const std::string& label)
        {
            if (files.size() > UINT32_MAX)
            {
                LOGERROR("[Pack] ", label, ": more files than an archive holds.");
                return false;
            }

            std::vector<Pending> pending;
            pending.reserve(files.size());
            for (const auto& [archivePath, source] : files)
            {
                const std::optional<std::string> key = MakePackKey(archivePath);
                if (!key)
                {
                    LOGERROR("[Pack] ", label, ": '", archivePath, "' is not a path inside an archive.");
                    return false;
                }
                if (key->size() > MAX_PATH_BYTES)
                {
                    LOGERROR("[Pack] ", label, ": '", archivePath, "' is longer than ", MAX_PATH_BYTES, " bytes.");
                    return false;
                }
                pending.push_back({ *key, *PackFormat::FoldPath(archivePath), source });
            }
            std::sort(pending.begin(), pending.end(), [](const Pending& a, const Pending& b) { return a.Key < b.Key; });
            for (size_t i = 1; i < pending.size(); ++i)
            {
                if (pending[i].Key == pending[i - 1].Key)
                {
                    LOGERROR("[Pack] ", label, ": '", pending[i - 1].Path, "' and '", pending[i].Path,
                             "' name one file (case is ignored).");
                    return false;
                }
            }
            // A file is never also a folder: "a" and "a/b" cannot both be entries. Keys between them may
            // sort ("a-x", "a.txt"), so search for the folder's first key rather than look at neighbours.
            for (const Pending& file : pending)
            {
                const std::string folder = file.Key + '/';
                const auto        inside = std::lower_bound(
                    pending.begin(), pending.end(), folder,
                    [](const Pending& entry, const std::string& key) { return entry.Key < key; });
                if (inside != pending.end() && inside->Key.starts_with(folder))
                {
                    LOGERROR("[Pack] ", label, ": '", file.Path, "' is a file, so '", inside->Path,
                             "' cannot be inside it.");
                    return false;
                }
            }

            // Keys that do not belong together, or a malformed signing key, are refused before anything is
            // sealed: such an archive would be one the game refuses.
            if (signing)
            {
                const std::array<std::byte, 1>              probe{};
                const std::optional<Crypto::EcdsaSignature> signature = Crypto::EcdsaSign(*signing, probe);
                if (!signature || !Crypto::EcdsaVerify(*verification, probe, *signature))
                {
                    LOGERROR("[Pack] ", label, ": the signing key is malformed or does not match the public key.");
                    return false;
                }
            }

            PackFormat::Header header;
            std::optional<Sealing> sealing;
            if (key)
            {
                header.Flags = signing ? PACK_FLAG_ENCRYPTED | PACK_FLAG_SIGNED : PACK_FLAG_ENCRYPTED;
                std::optional<PackKey> archiveKey;
                if (Crypto::RandomBytes(header.Id))
                {
                    archiveKey = PackFormat::DeriveArchiveKey(*key, header.Id);
                }
                if (!archiveKey)
                {
                    LOGERROR("[Pack] ", label, ": no archive key could be made.");
                    return false;
                }
                sealing.emplace();
                sealing->Key    = *archiveKey;
                sealing->Digest = signing != nullptr;
                Crypto::Wipe(*archiveKey);
            }

            std::filesystem::path temporary = target;
            temporary += ".tmp";
            std::vector<PackEntry> entries;
            entries.reserve(pending.size());
            {
                std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
                if (!out)
                {
                    LOGERROR("[Pack] ", Describe(temporary), " cannot be written.");
                    return false;
                }
                bool written = WriteBytes(out, PackFormat::WriteHeader(header)); // replaced once the table is known

                uint64_t offset = PACK_HEADER_SIZE;
                uint64_t chunk  = 0;
                for (const Pending& file : pending)
                {
                    uint64_t size = 0;
                    if (!CopyFile(out, file.Source, chunk, sealing ? &*sealing : nullptr, size))
                    {
                        out.close();
                        std::error_code ignored;
                        std::filesystem::remove(temporary, ignored);
                        LOGERROR("[Pack] ", label, ": ", Describe(file.Source), " (for '", file.Path, "') cannot be read.");
                        return false;
                    }
                    entries.push_back({ file.Path, size, offset, chunk });
                    offset += size;
                    chunk  += PackFormat::ChunkCount(size);
                }

                const std::span<const std::byte> tags = sealing ? std::span<const std::byte>(sealing->Tags)
                                                                : std::span<const std::byte>();
                const std::span<const std::byte> digests = sealing ? std::span<const std::byte>(sealing->Digests)
                                                                   : std::span<const std::byte>();
                std::vector<std::byte>           table = PackFormat::WriteTable(entries, tags, digests);
                header.TableOffset                    = offset;
                header.TableSize                      = table.size() + (sealing ? PACK_TAG_SIZE : 0);
                const std::vector<std::byte> headerBytes = PackFormat::WriteHeader(header);
                if (sealing)
                {
                    // The header is the table's associated data, so neither can change without the other failing.
                    std::optional<std::vector<std::byte>> sealed =
                        Crypto::AesGcmEncrypt(sealing->Key, PackFormat::TableNonce(), headerBytes, table);
                    written = written && sealed.has_value();
                    table   = sealed ? std::move(*sealed) : std::vector<std::byte>();
                }
                written = written && WriteBytes(out, table);
                if (signing && written)
                {
                    // The header and the sealed table, as Open checks them; the table holds every chunk's tag and
                    // digest. The keys were checked above, so a failure here is the system's, reported below.
                    std::vector<std::byte> signedBytes = headerBytes;
                    signedBytes.insert(signedBytes.end(), table.begin(), table.end());
                    const std::optional<Crypto::EcdsaSignature> signature = Crypto::EcdsaSign(*signing, signedBytes);
                    written = signature.has_value() && WriteBytes(out, *signature);
                }
                out.seekp(0);
                written = written && WriteBytes(out, headerBytes);
                out.close();
                if (!written || !out)
                {
                    std::error_code ignored;
                    std::filesystem::remove(temporary, ignored);
                    LOGERROR("[Pack] ", Describe(temporary), " cannot be written.");
                    return false;
                }
            }

            std::error_code error;
            std::filesystem::rename(temporary, target, error);
            if (error)
            {
                std::error_code ignored;
                std::filesystem::remove(temporary, ignored);
                LOGERROR("[Pack] ", label, " cannot be replaced: ", error.message(), ".");
                return false;
            }
            return true;
        }
    }

    bool PackWriter::Write(const std::filesystem::path& target) const
    {
        return WriteWith(target, nullptr, nullptr, nullptr);
    }

    bool PackWriter::Write(const std::filesystem::path& target, const PackKey& key) const
    {
        return WriteWith(target, &key, nullptr, nullptr);
    }

    bool PackWriter::Write(const std::filesystem::path& target, const PackSecrets& secrets) const
    {
        return WriteWith(target, &secrets.Keys.Encryption, &secrets.Signing, &secrets.Keys.Verification);
    }

    bool PackWriter::WriteWith(const std::filesystem::path& target, const PackKey* key, const PackSigningKey* signing,
                               const PackPublicKey* verification) const
    {
        const std::string label = Describe(target);
        try
        {
            return WriteArchive(m_Files, target, key, signing, verification, label);
        }
        catch (const std::exception& exception)
        {
            std::error_code ignored;
            std::filesystem::path temporary = target;
            temporary += ".tmp";
            std::filesystem::remove(temporary, ignored);
            LOGERROR("[Pack] ", label, " cannot be written: ", exception.what(), ".");
            return false;
        }
    }
}
