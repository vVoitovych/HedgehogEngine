#pragma once

#include "FileSystem/api/FileReader.hpp"

#include <filesystem>
#include <fstream>
#include <memory>

namespace FS
{
    // A FileReader over a file on disk.
    class DiskFileReader final : public FileReader
    {
    public:
        // The reader for the regular file at path, or nullptr when it cannot be opened. Logs
        // nothing: the caller knows the virtual path to name.
        [[nodiscard]] static std::unique_ptr<DiskFileReader> Open(const std::filesystem::path& path);

        [[nodiscard]] std::optional<size_t> Read(std::span<std::byte> buffer) override;
        [[nodiscard]] bool                  Seek(uint64_t offset) override;
        [[nodiscard]] uint64_t              Tell() const override;
        [[nodiscard]] uint64_t              GetSize() const override;

    private:
        DiskFileReader(std::ifstream file, uint64_t size);

        static constexpr uint64_t UNKNOWN_POSITION = ~uint64_t{ 0 };

        std::ifstream m_File;
        uint64_t      m_Size      = 0;
        uint64_t      m_Cursor    = 0;
        uint64_t      m_StreamPos = 0; // where m_File's own position is, or UNKNOWN_POSITION
    };
}
