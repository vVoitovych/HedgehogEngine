#include "MaterialSlots.hpp"

#include "ContentLoader/api/ModelFormat.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace Editor
{
    namespace
    {
        using HedgehogEngine::MaterialTextureSlot;

        constexpr std::array<MaterialSlotInfo, HedgehogEngine::MATERIAL_TEXTURE_SLOT_COUNT> SLOTS = { {
            { MaterialTextureSlot::BaseColor, "Base colour map", "##BaseColorMap" },
            { MaterialTextureSlot::MetallicRoughness, "Metallic-roughness map", "##MetallicRoughnessMap" },
            { MaterialTextureSlot::Normal, "Normal map", "##NormalMap" },
            { MaterialTextureSlot::Occlusion, "Occlusion map", "##OcclusionMap" },
            { MaterialTextureSlot::Emissive, "Emissive map", "##EmissiveMap" },
        } };

        constexpr std::string_view ASSETS_PREFIX = "assets://";
    }

    std::span<const MaterialSlotInfo> GetMaterialSlots()
    {
        return SLOTS;
    }

    std::optional<std::string> ToMaterialTexturePath(const std::string& virtualPath)
    {
        if (!virtualPath.starts_with(ASSETS_PREFIX))
            return std::nullopt;
        std::string path = virtualPath.substr(ASSETS_PREFIX.size());
        std::replace(path.begin(), path.end(), '\\', '/');
        return path;
    }

    bool HasImportableMaterials(const std::string& path)
    {
        const ContentLoader::ModelFormat format = ContentLoader::GetModelFormat(path);
        return format == ContentLoader::ModelFormat::Gltf || format == ContentLoader::ModelFormat::Fbx;
    }

    const std::string* FindMeshMaterial(const std::vector<std::string>& materials, int32_t materialIndex)
    {
        if (materials.empty())
        {
            return nullptr;
        }
        const bool isNamed = materialIndex >= 0 && static_cast<size_t>(materialIndex) < materials.size();
        return &materials[isNamed ? static_cast<size_t>(materialIndex) : 0];
    }
}
