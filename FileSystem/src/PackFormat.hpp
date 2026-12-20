#pragma once

#include "FileSystem/api/PackArchive.hpp"

#include <array>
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
    using ArchiveId = std::array<std::byte, PACK_ID_SIZE>;
    using Nonce     = std::array<std::byte, 12>;

    // path with backslashes to slashes and repeated slashes, "." and ".." folded, case kept; nullopt
    // for an empty or rooted path, one with a drive or mount (":"), or one whose ".." leaves the root.
    // MakePackKey lowers this.
    [[nodiscard]] std::optional<std::string> FoldPath(std::string_view path);

    struct Header
    {
        uint32_t  Flags       = 0;
        uint64_t  TableOffset = 0;
        uint64_t  TableSize   = 0;
        ArchiveId Id{};
    };

    // The PACK_HEADER_SIZE-byte header.
    [[nodiscard]] std::vector<std::byte> WriteHeader(const Header& header);

    // The header of a whole archive's bytes, or nullopt with why in error. Checks the magic, the
    // version, that no unknown flag is set (and PACK_FLAG_SIGNED only with PACK_FLAG_ENCRYPTED), and that
    // the table lies after the header and ends the file, or is followed only by the signature when signed.
    [[nodiscard]] std::optional<Header> ParseHeader(std::span<const std::byte> bytes, std::string& error);

    // The (plain) table for entries, in their order, then chunkTags as they are.
    [[nodiscard]] std::vector<std::byte> WriteTable(const std::vector<PackEntry>& entries,
                                                    std::span<const std::byte>    chunkTags,
                                                    std::span<const std::byte>    chunkDigests = {});

    struct Table
    {
        std::vector<PackEntry> Entries;
        std::vector<std::byte> ChunkTags; // PACK_TAG_SIZE per chunk when the archive is encrypted
        std::vector<std::byte> ChunkDigests; // PACK_DIGEST_SIZE per chunk when the archive is signed
    };

    // The entries of a plain table that sits at tableOffset, or nullopt with why in error. Checks that
    // it is read to its exact end (after one tag per chunk when withTags, then one digest per chunk when
    // withDigests), and that each entry's data lies between the header and the table and its first
    // chunk follows the one before.
    [[nodiscard]] std::optional<Table> ParseTable(std::span<const std::byte> table, uint64_t tableOffset,
                                                  bool withTags, bool withDigests, std::string& error);

    // The archive's own key, HMAC-SHA256(key, "HPAK archive key" + id); nullopt if CNG fails.
    [[nodiscard]] std::optional<PackKey> DeriveArchiveKey(const PackKey& key, const ArchiveId& id);

    // The nonce of chunk index (u32 0, u64 index) and of the table (u32 1, u64 0).
    [[nodiscard]] Nonce ChunkNonce(uint64_t index);
    [[nodiscard]] Nonce TableNonce();

    // The chunks a file of size bytes is read in.
    [[nodiscard]] constexpr uint64_t ChunkCount(uint64_t size)
    {
        return (size + PACK_CHUNK_SIZE - 1) / PACK_CHUNK_SIZE;
    }
}
