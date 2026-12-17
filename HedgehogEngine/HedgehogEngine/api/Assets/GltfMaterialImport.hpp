#pragma once

#include "HedgehogEngine/api/Assets/ModelMaterialImport.hpp"
#include "HedgehogEngine/api/HedgehogEngineApi.hpp"

#include "FileSystem/api/FileSystemManager.hpp"

#include <string>

namespace HedgehogEngine
{
    using GltfMaterialImportResult = ModelMaterialImportResult;

    // ImportModelMaterials for a .gltf or .glb file alone; kept until its callers use that one (HE-539).
    HEDGEHOG_ENGINE_API GltfMaterialImportResult ImportGltfMaterials(const std::string&           gltfPath,
                                                                    const FS::FileSystemManager& fileSystem);
}
