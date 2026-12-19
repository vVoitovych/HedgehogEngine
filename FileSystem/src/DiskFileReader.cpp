#include "DiskFileReader.hpp"

#include <algorithm>
#include <system_error>

namespace FS
{
    std::unique_ptr<DiskFileReader> DiskFileReader::Open(const std::filesystem::path& path)
    {
        std::error_code error;
        if (!std::filesystem::is_regular_file(path, error))
        {
            return nullptr;
        }
        const uintmax_t size = std::filesystem::file_size(path, error);
        if (error)
        {
            return nullptr;
        }
        std::ifstream file(path, std::ios::binary);
        if (!file.is_open())
        {
            return nullptr;
        }
        return std::unique_ptr<DiskFileReader>(new DiskFileReader(std::move(file), static_cast<uint64_t>(size)));
    }

    DiskFileReader::DiskFileReader(std::ifstream file, uint64_t size)
        : m_File(std::move(file))
        , m_Size(size)
    {
    }

    std::optional<size_t> DiskFileReader::Read(std::span<std::byte> buffer)
    {
        const uint64_t remaining = m_Size - m_Cursor;
        const size_t   wanted    = static_cast<size_t>(std::min<uint64_t>(buffer.size(), remaining));
        if (wanted == 0)
        {
            return size_t{ 0 };
        }

        // Seeking discards the stream's buffer, so it happens only when the stream is not
        // already at the cursor: after a Seek or a failed read. Decoders read in small pieces.
        if (m_StreamPos != m_Cursor)
        {
            m_File.clear();
            if (!m_File.seekg(static_cast<std::streamoff>(m_Cursor)))
            {
                m_StreamPos = UNKNOWN_POSITION;
                return std::nullopt;
            }
            m_StreamPos = m_Cursor;
        }

        m_File.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(wanted));
        const std::streamsize got = m_File.gcount();
        // Short of what the size fixed at open promises: the file shrank or the read failed.
        // An error rather than a short read, so a caller never takes it for the end.
        if (got != static_cast<std::streamsize>(wanted))
        {
            m_StreamPos = UNKNOWN_POSITION;
            return std::nullopt;
        }
        m_Cursor += wanted;
        m_StreamPos = m_Cursor;
        return wanted;
    }

    bool DiskFileReader::Seek(uint64_t offset)
    {
        if (offset > m_Size)
        {
            return false;
        }
        m_Cursor = offset;
        return true;
    }

    uint64_t DiskFileReader::Tell() const
    {
        return m_Cursor;
    }

    uint64_t DiskFileReader::GetSize() const
    {
        return m_Size;
    }
}
