#pragma once

#include "api/LoadedMaterial.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ContentLoader
{
    // path is the file on disk that virtualPath names.
    [[nodiscard]] std::optional<std::vector<LoadedMaterial>> ReadGltfMaterials(const std::string& virtualPath,
                                                                               const std::string& path);
}
