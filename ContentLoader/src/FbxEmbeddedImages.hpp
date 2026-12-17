#pragma once

#include "FbxScene.hpp"
#include "api/LoadedMaterial.hpp"

#include "FileSystem/api/FileSystemManager.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ContentLoader
{
    // Where each of the scene's texture files is stored when it is embedded, without its extension, by its index:
    // <the model's folder>/<its stem>_<the image's name>. The same whether the scene was opened with its images or not.
    [[nodiscard]] std::vector<std::string> MakeEmbeddedImageStems(const std::string& virtualPath,
                                                                  const ufbx_scene&  scene);

    // The stored image of a stem, in whichever format it has; empty when there is none.
    [[nodiscard]] std::string FindStoredImage(const std::string& stem, const FS::FileSystemManager& fileSystem);

    // LoadEmbeddedImages for the FBX file at path.
    [[nodiscard]] std::optional<std::vector<LoadedEmbeddedImage>> ReadFbxEmbeddedImages(
        const std::string& virtualPath, const std::string& path, const FS::FileSystemManager& fileSystem);
}
