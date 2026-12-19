#include "FileSystem/api/PackArchive.hpp"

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

    namespace
    {
        // A FileReader over one entry's bytes in a mapped archive, which it keeps alive.
        class PackFileReader final : public FileReader
        {
        public:
            PackFileReader(std::shared_ptr<const PackArchive> archive, const std::byte* data, uint64_t size)
                : m_Archive(std::move(archive))
                , m_Data(data)
                , m_Size(size)
            {
            }

            std::optional<size_t> Read(std::span<std::byte> buffer) override
            {
                const uint64_t count = std::min<uint64_t>(buffer.size(), m_Size - m_Cursor);
                if (count != 0 && !CopyMapped(buffer.data(), m_Data + m_Cursor, static_cast<size_t>(count)))
                {
                    return std::nullopt;
                }
                m_Cursor += count;
                return static_cast<size_t>(count);
            }

            bool Seek(uint64_t offset) override
            {
                if (offset > m_Size)
                {
                    return false;
                }
                m_Cursor = offset;
                return true;
            }

            uint64_t Tell() const override { return m_Cursor; }
            uint64_t GetSize() const override { return m_Size; }

        private:
            std::shared_ptr<const PackArchive> m_Archive;
            const std::byte*                   m_Data   = nullptr;
            uint64_t                           m_Size   = 0;
            uint64_t                           m_Cursor = 0;
        };

    }

    PackArchive::PackArchive(std::unique_ptr<Mapping> mapping)
        : m_Mapping(std::move(mapping))
    {
    }

    PackArchive::~PackArchive() = default;

    std::shared_ptr<const PackArchive> PackArchive::Open(const std::filesystem::path& path)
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

        const std::span<const std::byte>    bytes(mapping->Data, static_cast<size_t>(mapping->Size));
        std::optional<std::vector<PackEntry>> entries = PackFormat::ParseArchive(bytes, error);
        if (!entries)
        {
            LOGERROR("[Pack] ", label, " is not a valid archive: ", error, ".");
            return nullptr;
        }

        std::shared_ptr<PackArchive> archive(new PackArchive(std::move(mapping)));
        archive->m_Entries = std::move(*entries);
        archive->m_Index.reserve(archive->m_Entries.size());
        for (size_t i = 0; i < archive->m_Entries.size(); ++i)
        {
            const std::optional<std::string> key = MakePackKey(archive->m_Entries[i].Path);
            if (!key || !archive->m_Index.emplace(*key, i).second)
            {
                LOGERROR("[Pack] ", label, " is not a valid archive: entry '", archive->m_Entries[i].Path,
                         "' is invalid or repeated.");
                return nullptr;
            }
        }
        return archive;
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
            if (!CopyMapped(bytes.data(), m_Mapping->Data + entry->Offset, bytes.size()))
            {
                return std::nullopt;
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
        return std::make_unique<PackFileReader>(shared_from_this(), m_Mapping->Data + entry->Offset, entry->Size);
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
