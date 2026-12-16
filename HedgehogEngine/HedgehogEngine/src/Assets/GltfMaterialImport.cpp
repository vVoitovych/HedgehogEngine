#include "HedgehogEngine/api/Assets/GltfMaterialImport.hpp"

#include "ContentLoader/api/ModelFormat.hpp"
#include "FileSystem/api/PathUtils.hpp"

namespace HedgehogEngine
{
    GltfMaterialImportResult ImportGltfMaterials(const std::string& gltfPath, const FS::FileSystemManager& fileSystem)
    {
        const bool               isGltf = ContentLoader::GetModelFormat(gltfPath) == ContentLoader::ModelFormat::Gltf;
        GltfMaterialImportResult result;
        if (isGltf)
        {
            result = ImportModelMaterials(gltfPath, fileSystem);
        }
        if (!isGltf || !result.Error.empty())
        {
            result.Error = FS::ToAssetVirtualPath(gltfPath) + " cannot be read as a glTF file.";
        }
        return result;
    }
}
