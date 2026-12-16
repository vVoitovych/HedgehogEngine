#include "api/AnimationLoader.hpp"

#include "FbxAnimationLoader.hpp"
#include "GltfAnimationLoader.hpp"
#include "api/ModelFormat.hpp"

#include "FileSystem/api/PathUtils.hpp"
#include "Logger/api/Logger.hpp"

namespace ContentLoader
{
    std::optional<std::vector<LoadedAnimationClip>> LoadAnimations(const std::string&           fileName,
                                                                   const FS::FileSystemManager& fileSystem)
    {
        const std::string virtualPath = FS::ToAssetVirtualPath(fileName);
        const auto        physPath    = fileSystem.ResolvePhysical(virtualPath);
        if (!physPath)
        {
            LOGERROR("Cannot resolve animation path: " + virtualPath);
            return std::nullopt;
        }
        const std::string path = physPath->string();
        switch (GetModelFormat(path))
        {
        case ModelFormat::Gltf: return LoadGltfAnimations(path);
        case ModelFormat::Fbx: return LoadFbxAnimations(path);
        default: break;
        }
        LOGERROR("Unsupported animation file format: " + virtualPath);
        return std::nullopt;
    }
}
