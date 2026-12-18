#pragma once

#include "api/LoadedData.hpp"

#include "FileSystem/api/FileSystemManager.hpp"

#include <optional>
#include <string>

namespace ContentLoader
{
    [[nodiscard]] std::optional<LoadedMesh> LoadFbxMesh(const std::string& path, const FS::FileSystemManager& fileSystem);
}
