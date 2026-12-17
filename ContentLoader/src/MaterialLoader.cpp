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
        const auto        physPath    = fileSystem.ResolvePhysical(virtualPath);
        if (!physPath)
        {
            LOGERROR("Cannot resolve material path: " + virtualPath);
            return std::nullopt;
        }
        switch (GetModelFormat(virtualPath))
        {
        case ModelFormat::Gltf: return ReadGltfMaterials(virtualPath, physPath->string());
        case ModelFormat::Fbx: return ReadFbxMaterials(virtualPath, physPath->string(), fileSystem);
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
        const auto physPath = fileSystem.ResolvePhysical(virtualPath);
        if (!physPath)
        {
            LOGERROR("Cannot resolve model path: " + virtualPath);
            return std::nullopt;
        }
        return ReadFbxEmbeddedImages(virtualPath, physPath->string(), fileSystem);
    }

    std::optional<std::vector<LoadedMaterial>> LoadGltfMaterials(const std::string&           fileName,
                                                                 const FS::FileSystemManager& fileSystem)
    {
        if (GetModelFormat(fileName) == ModelFormat::Fbx)
        {
            LOGERROR("Not a glTF file: " + FS::ToAssetVirtualPath(fileName));
            return std::nullopt;
        }
        return LoadMaterials(fileName, fileSystem);
    }
}
