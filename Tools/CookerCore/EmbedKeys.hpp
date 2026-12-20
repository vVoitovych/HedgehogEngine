#pragma once

// Puts a packed game's archive keys into its copy of Game.exe, and reads them back.
//
// The keys go in as the language-neutral RCDATA resource FS::PACK_KEYS_RESOURCE_NAME holding
// FS::SerializePackKeys's blob, which Game/EmbeddedKeys.hpp reads at start.

#include "FileSystem/api/PackArchive.hpp"

#include <filesystem>
#include <optional>
#include <string>

namespace Cooker
{
    // Writes keys into the executable at exe (UpdateResourceW: its other resources, such as its icon,
    // are kept; a key resource already there is replaced). Empty on success, else why it failed. Never
    // call it on the binaries folder's Game.exe: only on the package's copy.
    [[nodiscard]] std::string EmbedKeys(const std::filesystem::path& exe, const FS::PackKeys& keys);

    // The keys the executable at exe carries, or nullopt when it cannot be loaded as an image, carries
    // none, or carries a blob that is not one (FS::ParsePackKeys logs that).
    [[nodiscard]] std::optional<FS::PackKeys> ReadEmbeddedKeys(const std::filesystem::path& exe);
}
