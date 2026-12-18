#pragma once

#include "api/LoadedData.hpp"

#include "FileSystem/api/FileSystemManager.hpp"

#include <optional>
#include <string>

namespace ContentLoader
{
    std::optional<LoadedMesh> LoadGltfMesh(const std::string& path, const FS::FileSystemManager& fileSystem);
}
