#include "FileSystem/api/PackArchive.hpp"

#include "PackFormat.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <fstream>
#include <limits>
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

        bool WriteBytes(std::ofstream& out, const std::vector<std::byte>& bytes)
        {
            out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            return static_cast<bool>(out);
        }

        // Appends source to out; its byte count in size. False when it cannot be read.
        bool CopyFile(std::ofstream& out, const std::filesystem::path& source, uint64_t& size)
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
            std::array<char, PACK_CHUNK_SIZE> buffer{};
            size = 0;
            while (in)
            {
                in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
                const std::streamsize count = in.gcount();
                if (count > 0)
                {
                    out.write(buffer.data(), count);
                    size += static_cast<uint64_t>(count);
                }
            }
            return in.eof() && static_cast<bool>(out);
        }
    }

    void PackWriter::Add(std::string archivePath, std::filesystem::path source)
    {
        m_Files.emplace_back(std::move(archivePath), std::move(source));
    }

    bool PackWriter::Write(const std::filesystem::path& target) const
    {
        const std::string label = Describe(target);

        std::vector<Pending> pending;
        pending.reserve(m_Files.size());
        for (const auto& [archivePath, source] : m_Files)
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
            bool written = WriteBytes(out, PackFormat::WriteHeader(0, 0)); // replaced once the table is known

            uint64_t offset = PACK_HEADER_SIZE;
            uint64_t chunk  = 0;
            for (const Pending& file : pending)
            {
                uint64_t size = 0;
                if (!CopyFile(out, file.Source, size))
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

            const std::vector<std::byte> table = PackFormat::WriteTable(entries);
            written = written && WriteBytes(out, table);
            out.seekp(0);
            written = written && WriteBytes(out, PackFormat::WriteHeader(offset, table.size()));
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
