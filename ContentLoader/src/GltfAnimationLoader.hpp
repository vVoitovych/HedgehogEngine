#pragma once

#include "api/LoadedAnimation.hpp"

#include "FileSystem/api/FileSystemManager.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ContentLoader
{
    [[nodiscard]] std::optional<std::vector<LoadedAnimationClip>> LoadGltfAnimations(const std::string& path,
                                                                                 const FS::FileSystemManager& fileSystem);
}
