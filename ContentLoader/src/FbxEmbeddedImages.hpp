#pragma once

#include "FbxScene.hpp"
#include "api/LoadedMaterial.hpp"

#include <array>
#include <string>
#include <string_view>
#include <vector>

namespace ContentLoader
{
    // The formats an embedded image may have, which the engine's textures can.
    constexpr std::array<std::string_view, 4> EMBEDDED_IMAGE_EXTENSIONS = { ".png", ".jpg", ".tga", ".bmp" };

    // Where each of the scene's texture files is stored when it is embedded, without its extension, by its index:
    // <the model's folder>/<its stem>_<the image's name>. The same whether the scene was opened with its images or not.
    [[nodiscard]] std::vector<std::string> MakeEmbeddedImageStems(const std::string& virtualPath,
                                                                  const ufbx_scene&  scene);

    // LoadEmbeddedImages for the FBX file at path.
    [[nodiscard]] std::vector<LoadedEmbeddedImage> ReadFbxEmbeddedImages(const std::string& virtualPath,
                                                                         const std::string& path);
}
