#include "PackFormat.hpp"

#include "Crypto.hpp"

#include <cstring>
#include <string>

namespace FS::PackFormat
{
    namespace
    {
        template<typename T>
        void Put(std::vector<std::byte>& out, T value)
        {
            for (size_t i = 0; i < sizeof(T); ++i)
            {
                out.push_back(static_cast<std::byte>((static_cast<uint64_t>(value) >> (8 * i)) & 0xFF));
            }
        }

        // Reads little-endian values from bytes, failing (and staying failed) at the end.
        class Cursor
        {
        public:
            explicit Cursor(std::span<const std::byte> bytes) : m_Bytes(bytes) {}

            template<typename T>
            bool Get(T& value)
            {
                if (m_Bytes.size() - m_Position < sizeof(T))
                {
                    return false;
                }
                uint64_t result = 0;
                for (size_t i = 0; i < sizeof(T); ++i)
                {
                    result |= static_cast<uint64_t>(m_Bytes[m_Position + i]) << (8 * i);
                }
                m_Position += sizeof(T);
                value = static_cast<T>(result);
                return true;
            }

            bool GetString(size_t length, std::string& value)
            {
                if (m_Bytes.size() - m_Position < length)
                {
                    return false;
                }
                value.assign(reinterpret_cast<const char*>(m_Bytes.data() + m_Position), length);
                m_Position += length;
                return true;
            }

            [[nodiscard]] bool AtEnd() const { return m_Position == m_Bytes.size(); }
            [[nodiscard]] size_t Remaining() const { return m_Bytes.size() - m_Position; }

        private:
            std::span<const std::byte> m_Bytes;
            size_t                     m_Position = 0;
        };
    }

    std::optional<std::string> FoldPath(std::string_view path)
    {
        if (path.empty() || path.front() == '/' || path.front() == '\\' || path.find(':') != std::string_view::npos)
        {
            return std::nullopt;
        }
        std::vector<std::string_view> parts;
        size_t                        start = 0;
        while (start <= path.size())
        {
            size_t end = path.find_first_of("/\\", start);
            if (end == std::string_view::npos)
            {
                end = path.size();
            }
            const std::string_view part = path.substr(start, end - start);
            if (part == "..")
            {
                if (parts.empty())
                {
                    return std::nullopt;
                }
                parts.pop_back();
            }
            else if (!part.empty() && part != ".")
            {
                parts.push_back(part);
            }
            start = end + 1;
        }
        if (parts.empty())
        {
            return std::nullopt;
        }

        std::string folded;
        for (const std::string_view part : parts)
        {
            if (!folded.empty())
            {
                folded += '/';
            }
            folded += part;
        }
        return folded;
    }

    std::vector<std::byte> WriteHeader(const Header& header)
    {
        std::vector<std::byte> out;
        out.reserve(PACK_HEADER_SIZE);
        for (const char c : PACK_MAGIC)
        {
            out.push_back(static_cast<std::byte>(c));
        }
        Put<uint32_t>(out, PACK_VERSION);
        Put<uint32_t>(out, header.Flags);
        Put<uint32_t>(out, 0); // reserved
        Put<uint64_t>(out, header.TableOffset);
        Put<uint64_t>(out, header.TableSize);
        out.insert(out.end(), header.Id.begin(), header.Id.end());
        return out;
    }

    std::optional<Header> ParseHeader(std::span<const std::byte> bytes, std::string& error)
    {
        if (bytes.size() < PACK_HEADER_SIZE)
        {
            error = "it is shorter than a header";
            return std::nullopt;
        }
        if (std::memcmp(bytes.data(), PACK_MAGIC, sizeof(PACK_MAGIC)) != 0)
        {
            error = "it does not start with HPAK";
            return std::nullopt;
        }

        Cursor   cursor(bytes.subspan(sizeof(PACK_MAGIC), PACK_HEADER_SIZE - sizeof(PACK_MAGIC)));
        Header   header;
        uint32_t version = 0, reserved = 0;
        (void)(cursor.Get(version) && cursor.Get(header.Flags) && cursor.Get(reserved) &&
               cursor.Get(header.TableOffset) && cursor.Get(header.TableSize));
        std::memcpy(header.Id.data(), bytes.data() + PACK_HEADER_SIZE - PACK_ID_SIZE, PACK_ID_SIZE);
        if (version != PACK_VERSION)
        {
            error = "it is version " + std::to_string(version) + ", not " + std::to_string(PACK_VERSION);
            return std::nullopt;
        }
        if ((header.Flags & ~(PACK_FLAG_ENCRYPTED | PACK_FLAG_SIGNED)) != 0 || reserved != 0)
        {
            error = "it sets flags this version does not know";
            return std::nullopt;
        }
        const bool signedArchive = (header.Flags & PACK_FLAG_SIGNED) != 0;
        if (signedArchive && (header.Flags & PACK_FLAG_ENCRYPTED) == 0)
        {
            error = "it is signed but not encrypted";
            return std::nullopt;
        }
        // A signed archive ends with its signature, after the table.
        const uint64_t trailer  = signedArchive ? PACK_SIGNATURE_SIZE : 0;
        const uint64_t fileSize = bytes.size();
        if (fileSize < PACK_HEADER_SIZE + trailer || header.TableOffset < PACK_HEADER_SIZE ||
            header.TableOffset > fileSize - trailer || header.TableSize != fileSize - trailer - header.TableOffset)
        {
            error = "its table does not lie between the header and the end of the file";
            return std::nullopt;
        }
        return header;
    }

    std::vector<std::byte> WriteTable(const std::vector<PackEntry>& entries, std::span<const std::byte> chunkTags,
                                      std::span<const std::byte> chunkDigests)
    {
        std::vector<std::byte> out;
        Put<uint32_t>(out, static_cast<uint32_t>(entries.size()));
        for (const PackEntry& entry : entries)
        {
            Put<uint16_t>(out, static_cast<uint16_t>(entry.Path.size()));
            for (const char c : entry.Path)
            {
                out.push_back(static_cast<std::byte>(c));
            }
            Put<uint64_t>(out, entry.Size);
            Put<uint64_t>(out, entry.Offset);
            Put<uint64_t>(out, entry.FirstChunk);
        }
        out.insert(out.end(), chunkTags.begin(), chunkTags.end());
        out.insert(out.end(), chunkDigests.begin(), chunkDigests.end());
        return out;
    }

    std::optional<Table> ParseTable(std::span<const std::byte> bytes, uint64_t tableOffset, bool withTags,
                                    bool withDigests, std::string& error)
    {
        Cursor   table(bytes);
        uint32_t count = 0;
        if (!table.Get(count))
        {
            error = "its table is cut short";
            return std::nullopt;
        }
        // Each entry takes at least 26 bytes, so a count the table cannot hold is refused up front.
        if (count > bytes.size() / 26)
        {
            error = "its table claims more entries than it holds";
            return std::nullopt;
        }

        Table result;
        result.Entries.reserve(count);
        uint64_t nextChunk = 0;
        for (uint32_t i = 0; i < count; ++i)
        {
            PackEntry entry;
            uint16_t  length = 0;
            if (!table.Get(length) || !table.GetString(length, entry.Path) || !table.Get(entry.Size) ||
                !table.Get(entry.Offset) || !table.Get(entry.FirstChunk))
            {
                error = "its table is cut short";
                return std::nullopt;
            }
            if (entry.Offset < PACK_HEADER_SIZE || entry.Offset > tableOffset ||
                entry.Size > tableOffset - entry.Offset)
            {
                error = "the data of '" + entry.Path + "' lies outside the data area";
                return std::nullopt;
            }
            if (entry.FirstChunk != nextChunk)
            {
                error = "the chunks of '" + entry.Path + "' are not numbered in order";
                return std::nullopt;
            }
            if (ChunkCount(entry.Size) > UINT64_MAX - nextChunk)
            {
                error = "its chunks cannot be counted";
                return std::nullopt;
            }
            nextChunk += ChunkCount(entry.Size);
            result.Entries.push_back(std::move(entry));
        }
        if (withTags)
        {
            // Entries may overlap, so nextChunk is not bounded by the data area: compare by division first.
            const size_t perChunk = PACK_TAG_SIZE + (withDigests ? PACK_DIGEST_SIZE : 0);
            if (nextChunk != table.Remaining() / perChunk || table.Remaining() % perChunk != 0)
            {
                error = withDigests ? "its table does not hold one tag and one digest per chunk"
                                    : "its table does not hold one tag per chunk";
                return std::nullopt;
            }
            const std::span<const std::byte> records = bytes.last(table.Remaining());
            const size_t                     tagBytes = static_cast<size_t>(nextChunk) * PACK_TAG_SIZE;
            result.ChunkTags.assign(records.begin(), records.begin() + tagBytes);
            result.ChunkDigests.assign(records.begin() + tagBytes, records.end());
        }
        else if (!table.AtEnd())
        {
            error = "its table has bytes after its last entry";
            return std::nullopt;
        }
        return result;
    }

    std::optional<PackKey> DeriveArchiveKey(const PackKey& key, const ArchiveId& id)
    {
        static constexpr std::string_view LABEL = "HPAK archive key";
        std::vector<std::byte>            message(LABEL.size() + id.size());
        std::memcpy(message.data(), LABEL.data(), LABEL.size());
        std::memcpy(message.data() + LABEL.size(), id.data(), id.size());
        std::optional<Crypto::Sha256Digest> digest = Crypto::HmacSha256(key, message);
        if (!digest)
        {
            return std::nullopt;
        }
        std::optional<PackKey> derived(std::in_place); // built in place: no unwiped copy is left behind
        static_assert(sizeof(*derived) == sizeof(*digest));
        std::memcpy(derived->data(), digest->data(), derived->size());
        Crypto::Wipe(*digest);
        return derived;
    }

    namespace
    {
        Nonce MakeNonce(uint32_t domain, uint64_t counter)
        {
            std::vector<std::byte> bytes;
            Put<uint32_t>(bytes, domain);
            Put<uint64_t>(bytes, counter);
            Nonce nonce{};
            std::memcpy(nonce.data(), bytes.data(), nonce.size());
            return nonce;
        }
    }

    Nonce ChunkNonce(uint64_t index)
    {
        return MakeNonce(0, index);
    }

    Nonce TableNonce()
    {
        return MakeNonce(1, 0);
    }
}
