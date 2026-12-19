#include "PackFormat.hpp"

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

    std::vector<std::byte> WriteHeader(uint64_t tableOffset, uint64_t tableSize)
    {
        std::vector<std::byte> out;
        out.reserve(PACK_HEADER_SIZE);
        for (const char c : PACK_MAGIC)
        {
            out.push_back(static_cast<std::byte>(c));
        }
        Put<uint32_t>(out, PACK_VERSION);
        Put<uint32_t>(out, 0); // flags
        Put<uint32_t>(out, 0); // reserved
        Put<uint64_t>(out, tableOffset);
        Put<uint64_t>(out, tableSize);
        return out;
    }

    std::vector<std::byte> WriteTable(const std::vector<PackEntry>& entries)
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
        return out;
    }

    std::optional<std::vector<PackEntry>> ParseArchive(std::span<const std::byte> bytes, std::string& error)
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

        Cursor   header(bytes.subspan(sizeof(PACK_MAGIC), PACK_HEADER_SIZE - sizeof(PACK_MAGIC)));
        uint32_t version = 0, flags = 0, reserved = 0;
        uint64_t tableOffset = 0, tableSize = 0;
        (void)(header.Get(version) && header.Get(flags) && header.Get(reserved) && header.Get(tableOffset) &&
               header.Get(tableSize));
        if (version != PACK_VERSION)
        {
            error = "it is version " + std::to_string(version) + ", not " + std::to_string(PACK_VERSION);
            return std::nullopt;
        }
        if (flags != 0 || reserved != 0)
        {
            error = "it sets flags this version does not know";
            return std::nullopt;
        }
        const uint64_t fileSize = bytes.size();
        if (tableOffset < PACK_HEADER_SIZE || tableOffset > fileSize || tableSize != fileSize - tableOffset)
        {
            error = "its table does not lie between the header and the end of the file";
            return std::nullopt;
        }

        Cursor   table(bytes.subspan(static_cast<size_t>(tableOffset)));
        uint32_t count = 0;
        if (!table.Get(count))
        {
            error = "its table is cut short";
            return std::nullopt;
        }
        // Each entry takes at least 26 bytes, so a count the table cannot hold is refused up front.
        if (count > tableSize / 26)
        {
            error = "its table claims more entries than it holds";
            return std::nullopt;
        }

        std::vector<PackEntry> entries;
        entries.reserve(count);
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
            nextChunk += ChunkCount(entry.Size);
            entries.push_back(std::move(entry));
        }
        if (!table.AtEnd())
        {
            error = "its table has bytes after its last entry";
            return std::nullopt;
        }
        return entries;
    }
}
