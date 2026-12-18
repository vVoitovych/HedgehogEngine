#include "api/MaterialLoader.hpp"

#include "FbxEmbeddedImages.hpp"
#include "FbxMaterialLoader.hpp"
#include "GltfMaterialLoader.hpp"
#include "api/ModelFormat.hpp"

#include "FileSystem/api/PathUtils.hpp"
#include "Logger/api/Logger.hpp"

namespace ContentLoader
{
    std::optional<std::vector<LoadedMaterial>> LoadMaterials(const std::string&           fileName,
                                                             const FS::FileSystemManager& fileSystem)
    {
        const std::string virtualPath = FS::ToAssetVirtualPath(fileName);
        switch (GetModelFormat(virtualPath))
        {
        case ModelFormat::Gltf: return ReadGltfMaterials(virtualPath, fileSystem);
        case ModelFormat::Fbx: return ReadFbxMaterials(virtualPath, fileSystem);
        default: break;
        }
        LOGERROR("Unsupported material file format: " + virtualPath);
        return std::nullopt;
    }

    std::optional<std::vector<LoadedEmbeddedImage>> LoadEmbeddedImages(const std::string&           fileName,
                                                                       const FS::FileSystemManager& fileSystem)
    {
        const std::string virtualPath = FS::ToAssetVirtualPath(fileName);
        if (GetModelFormat(virtualPath) != ModelFormat::Fbx)
        {
            return std::vector<LoadedEmbeddedImage>{};
        }
        return ReadFbxEmbeddedImages(virtualPath, fileSystem);
    }
}
