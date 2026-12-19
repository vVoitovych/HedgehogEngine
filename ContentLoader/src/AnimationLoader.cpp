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
        switch (GetModelFormat(virtualPath))
        {
        case ModelFormat::Gltf: return LoadGltfAnimations(virtualPath, fileSystem);
        case ModelFormat::Fbx: return LoadFbxAnimations(virtualPath, fileSystem);
        default: break;
        }
        LOGERROR("Unsupported animation file format: " + virtualPath);
        return std::nullopt;
    }
}
