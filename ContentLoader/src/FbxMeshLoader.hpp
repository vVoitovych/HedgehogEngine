#pragma once

#include "api/LoadedData.hpp"

#include <optional>
#include <string>

namespace ContentLoader
{
    std::optional<LoadedMesh> LoadFbxMesh(const std::string& path);
}
