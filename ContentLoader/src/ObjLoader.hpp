#pragma once

#include "api/LoadedData.hpp"

#include "FileSystem/api/FileSystemManager.hpp"

#include <optional>
#include <string>

namespace ContentLoader
{
    std::optional<LoadedMesh> LoadObj(const std::string& path, const FS::FileSystemManager& fileSystem);
}
