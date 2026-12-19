#pragma once

#include "FileSystem/api/PackArchive.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The byte layout of a .hpak archive (api/PackArchive.hpp), shared by the writer and the reader.
namespace FS::PackFormat
{
    // path with backslashes to slashes and repeated slashes, "." and ".." folded, case kept; nullopt
    // for an empty or rooted path, one with a drive or mount (":"), or one whose ".." leaves the root.
    // MakePackKey lowers this.
    [[nodiscard]] std::optional<std::string> FoldPath(std::string_view path);

    // The 32-byte header for a table at tableOffset of tableSize bytes.
    [[nodiscard]] std::vector<std::byte> WriteHeader(uint64_t tableOffset, uint64_t tableSize);

    // The table for entries, in their order.
    [[nodiscard]] std::vector<std::byte> WriteTable(const std::vector<PackEntry>& entries);

    // The entries of a whole archive's bytes, or nullopt with why in error. Checks the magic, the
    // version and flags, that the table lies after the header and inside the file, that it is read
    // to its exact end, and that each entry's data lies between the header and the table and its
    // first chunk follows the one before.
    [[nodiscard]] std::optional<std::vector<PackEntry>> ParseArchive(std::span<const std::byte> bytes,
                                                                     std::string&                error);

    // The chunks a file of size bytes is read in.
    [[nodiscard]] constexpr uint64_t ChunkCount(uint64_t size)
    {
        return (size + PACK_CHUNK_SIZE - 1) / PACK_CHUNK_SIZE;
    }
}
