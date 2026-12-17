#pragma once

#include "HedgehogEngine/api/Containers/MaterialData.hpp"
#include "HedgehogEngine/api/HedgehogEngineApi.hpp"

#include "ContentLoader/api/LoadedMaterial.hpp"
#include "FileSystem/api/FileSystemManager.hpp"

#include <string>
#include <vector>

namespace HedgehogEngine
{
    // What ImportModelMaterials did: Paths holds one .material virtual path per material of the file,
    // in the file's order (so LoadedMesh::MaterialIndex indexes it), Written the ones this import
    // created, and Error why nothing was imported (empty on success).
    struct ModelMaterialImportResult
    {
        std::vector<std::string> Paths;
        std::vector<std::string> Written;
        std::string              Error;
    };

    // The .material a model's material imports to: <the model's folder>/<its stem>_<the material's name>.material,
    // the name's characters other than A-Z, a-z, 0-9, '_' and '-' made '_' and the name cut to 128 characters.
    [[nodiscard]] HEDGEHOG_ENGINE_API std::string MakeImportedMaterialPath(const std::string& modelPath,
                                                                           const std::string& materialName);

    // A model's material as the engine's: its factors, its maps (named under assets:// without the
    // prefix, as the shipped materials name theirs), its alpha mode and its sidedness.
    [[nodiscard]] HEDGEHOG_ENGINE_API MaterialData MakeMaterialData(const ContentLoader::LoadedMaterial& material);

    // Writes one .material per material of a model file (under assets:// unless it names a mount; the formats
    // ContentLoader's LoadMaterials reads) beside it, at MakeImportedMaterialPath. Materials whose paths are equal but
    // for case get a file each: the first keeps the path, the others add _2, _3 and so on, the same on every import
    // while the model's materials and their order stay as they are. A file that exists already is left untouched, so a
    // material edited after its import keeps its edits; importing again writes nothing, and two models of one stem in
    // one folder share the files of equal names. A model that does not load gives its reason in Error; a file that
    // cannot be written is logged and left out of Written. Images embedded in the model (LoadEmbeddedImages) are
    // written beside it first, under the same rule, so the materials name them; they are logged, not listed.
    [[nodiscard]] HEDGEHOG_ENGINE_API ModelMaterialImportResult ImportModelMaterials(const std::string& modelPath,
                                                                                     const FS::FileSystemManager& fileSystem);
}
