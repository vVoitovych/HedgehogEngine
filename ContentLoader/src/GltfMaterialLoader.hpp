#pragma once

#include "api/LoadedMaterial.hpp"

#include "FileSystem/api/FileSystemManager.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ContentLoader
{
    // The materials of the glTF file at virtualPath, read through fileSystem.
    [[nodiscard]] std::optional<std::vector<LoadedMaterial>> ReadGltfMaterials(const std::string& virtualPath,
                                                                               const FS::FileSystemManager& fileSystem);
}
