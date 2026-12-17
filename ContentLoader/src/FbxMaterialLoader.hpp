#pragma once

#include "api/LoadedMaterial.hpp"

#include "FileSystem/api/FileSystemManager.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ContentLoader
{
    // path is the file on disk that virtualPath names; its images are looked for through fileSystem.
    [[nodiscard]] std::optional<std::vector<LoadedMaterial>> ReadFbxMaterials(const std::string& virtualPath,
                                                                              const std::string& path,
                                                                              const FS::FileSystemManager& fileSystem);
}
