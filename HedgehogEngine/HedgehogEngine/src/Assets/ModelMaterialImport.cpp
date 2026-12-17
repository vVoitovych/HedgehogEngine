#include "HedgehogEngine/api/Assets/ModelMaterialImport.hpp"

#include "HedgehogEngine/api/Containers/MaterialData.hpp"
#include "HedgehogEngine/api/Containers/MaterialSerializer.hpp"

#include "ContentLoader/api/MaterialLoader.hpp"
#include "FileSystem/api/PathUtils.hpp"
#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <optional>
#include <string_view>
#include <system_error>
#include <unordered_set>

namespace HedgehogEngine
{
    namespace
    {
        constexpr std::string_view ASSETS_PREFIX      = "assets://";
        constexpr std::string_view MATERIAL_EXTENSION = ".material";
        constexpr size_t           MAX_NAME_LENGTH    = 128;

        // A map path as the shipped materials name theirs: under assets:// without the prefix.
        std::string ToMaterialMapPath(const std::string& path)
        {
            return path.starts_with(ASSETS_PREFIX) ? path.substr(ASSETS_PREFIX.size()) : path;
        }

        // Windows tells no files apart by case.
        std::string ToFileKey(std::string path)
        {
            std::transform(path.begin(), path.end(), path.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return path;
        }

        // Each material's path, no two of them one file. Every path a name asks for is kept for the first material
        // asking, so a numbered one never takes the file of a material really called that.
        std::vector<std::string> MakeMaterialPaths(const std::string&                                modelPath,
                                                   const std::vector<ContentLoader::LoadedMaterial>& materials)
        {
            std::vector<std::string>        paths;
            std::unordered_set<std::string> taken;
            std::vector<size_t>             repeated;
            paths.reserve(materials.size());
            for (const ContentLoader::LoadedMaterial& material : materials)
            {
                paths.push_back(MakeImportedMaterialPath(modelPath, material.Name));
                if (!taken.insert(ToFileKey(paths.back())).second)
                {
                    repeated.push_back(paths.size() - 1);
                }
            }
            for (const size_t index : repeated)
            {
                const std::string stem = paths[index].substr(0, paths[index].size() - MATERIAL_EXTENSION.size());
                int               number = 2;
                do
                {
                    paths[index] = stem + "_" + std::to_string(number++) + std::string(MATERIAL_EXTENSION);
                } while (!taken.insert(ToFileKey(paths[index])).second);
            }
            return paths;
        }

        // Puts the images inside the model where its materials look for them; one already there is kept. False, after
        // logging, when the model cannot be read.
        bool StoreEmbeddedImages(const std::string& modelPath, const FS::FileSystemManager& fileSystem)
        {
            const auto images = ContentLoader::LoadEmbeddedImages(modelPath, fileSystem);
            if (!images)
            {
                return false;
            }
            for (const ContentLoader::LoadedEmbeddedImage& image : *images)
            {
                if (fileSystem.Exists(image.Path))
                {
                    continue;
                }
                if (fileSystem.WriteFile(image.Path, image.Bytes))
                {
                    LOGINFO("[Material] Stored " + image.Path + " from " + modelPath + ".");
                }
                else
                {
                    LOGERROR("[Material] " + image.Path + " cannot be written.");
                    // What was written of it would pass for the image now and on every later import.
                    if (const auto path = fileSystem.ResolvePhysical(image.Path))
                    {
                        std::error_code error;
                        std::filesystem::remove(*path, error);
                    }
                }
            }
            return true;
        }
    }

    std::string MakeImportedMaterialPath(const std::string& modelPath, const std::string& materialName)
    {
        std::string path = FS::ToAssetVirtualPath(modelPath);
        std::replace(path.begin(), path.end(), '\\', '/');
        const size_t      slash  = path.find_last_of('/');
        const size_t      dot    = path.find_last_of('.');
        const size_t      stem   = slash == std::string::npos ? 0 : slash + 1;
        const std::string folder = path.substr(0, stem);
        const std::string name =
            path.substr(stem, dot == std::string::npos || dot < stem ? std::string::npos : dot - stem);

        std::string sanitised = materialName.substr(0, MAX_NAME_LENGTH);
        for (char& c : sanitised)
        {
            const auto u = static_cast<unsigned char>(c);
            if (!std::isalnum(u) && c != '_' && c != '-')
            {
                c = '_';
            }
        }
        return folder + name + "_" + sanitised + std::string(MATERIAL_EXTENSION);
    }

    MaterialData MakeMaterialData(const ContentLoader::LoadedMaterial& material)
    {
        MaterialData data;
        switch (material.AlphaMode)
        {
        case ContentLoader::LoadedAlphaMode::Mask: data.type = MaterialType::Cutoff; break;
        case ContentLoader::LoadedAlphaMode::Blend: data.type = MaterialType::Transparent; break;
        default: data.type = MaterialType::Opaque; break;
        }
        // glTF allows any cutoff from 0; a material's lies in [0, 1].
        data.alphaCutoff = std::isfinite(material.AlphaCutoff) ? std::clamp(material.AlphaCutoff, 0.0f, 1.0f) : 0.5f;
        data.doubleSided          = material.DoubleSided;
        data.baseColor            = ToMaterialMapPath(material.BaseColorMap);
        data.baseColorFactor      = material.BaseColorFactor;
        data.metallic             = material.Metallic;
        data.roughness            = material.Roughness;
        data.metallicRoughnessMap = ToMaterialMapPath(material.MetallicRoughnessMap);
        data.normalMap            = ToMaterialMapPath(material.NormalMap);
        data.normalScale          = material.NormalScale;
        data.occlusionMap         = ToMaterialMapPath(material.OcclusionMap);
        data.occlusionStrength    = material.OcclusionStrength;
        data.emissiveMap          = ToMaterialMapPath(material.EmissiveMap);
        data.emissiveFactor       = material.EmissiveFactor;
        return data;
    }

    ModelMaterialImportResult ImportModelMaterials(const std::string& modelPath, const FS::FileSystemManager& fileSystem)
    {
        ModelMaterialImportResult result;
        std::string               virtualPath = FS::ToAssetVirtualPath(modelPath);
        std::replace(virtualPath.begin(), virtualPath.end(), '\\', '/');
        // The images first, so that the materials find them.
        const auto materials = StoreEmbeddedImages(virtualPath, fileSystem)
                                   ? ContentLoader::LoadMaterials(virtualPath, fileSystem)
                                   : std::nullopt;
        if (!materials)
        {
            result.Error = virtualPath + " cannot be read for its materials.";
            return result;
        }

        result.Paths = MakeMaterialPaths(virtualPath, *materials);
        for (size_t i = 0; i < materials->size(); ++i)
        {
            const std::string& path = result.Paths[i];
            if (fileSystem.Exists(path))
            {
                continue; // imported before, perhaps edited since: never overwritten
            }
            if (fileSystem.WriteTextFile(path, MaterialSerializer::WriteText(MakeMaterialData((*materials)[i]))))
            {
                LOGINFO("[Material] Imported " + path + " from " + virtualPath + ".");
                result.Written.push_back(path);
            }
            else
            {
                LOGERROR("[Material] " + path + " cannot be written.");
            }
        }
        return result;
    }
}
