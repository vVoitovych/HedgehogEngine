#pragma once

#include "api/LoadedMaterial.hpp"

#include "FileSystem/api/FileSystemManager.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ContentLoader
{
    // The materials of the FBX file at virtualPath; the file and its images are read through fileSystem.
    [[nodiscard]] std::optional<std::vector<LoadedMaterial>> ReadFbxMaterials(const std::string& virtualPath,
                                                                              const FS::FileSystemManager& fileSystem);
}
