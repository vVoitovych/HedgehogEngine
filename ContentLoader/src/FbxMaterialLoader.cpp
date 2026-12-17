#include "FbxMaterialLoader.hpp"

#include "FbxEmbeddedImages.hpp"
#include "FbxScene.hpp"
#include "MaterialPath.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <exception>
#include <filesystem>
#include <string_view>
#include <system_error>

namespace ContentLoader
{
    namespace
    {
        std::string ToString(const ufbx_string& text)
        {
            return std::string(text.data, text.length);
        }

        HM::Vector3 ToColor(const ufbx_material_map& map)
        {
            return HM::Vector3(static_cast<float>(map.value_vec3.x), static_cast<float>(map.value_vec3.y),
                               static_cast<float>(map.value_vec3.z));
        }

        float ToFactor(const ufbx_material_map& map, float fallback)
        {
            return map.has_value ? static_cast<float>(map.value_real) : fallback;
        }

        const ufbx_texture* TextureOf(const ufbx_material_map& map)
        {
            return map.texture_enabled ? map.texture : nullptr;
        }

        // A texture may be layers or a shader around its image files: the first is used. Null for none.
        const ufbx_texture* ImageOf(const ufbx_texture* texture)
        {
            return texture != nullptr && texture->file_textures.count > 0 ? texture->file_textures.data[0] : nullptr;
        }

        bool IsSameImage(const ufbx_texture* a, const ufbx_texture* b)
        {
            const ufbx_texture* const first  = ImageOf(a);
            const ufbx_texture* const second = ImageOf(b);
            return first != nullptr && second != nullptr &&
                   (first == second ||
                    (first->has_file && second->has_file && first->file_index == second->file_index));
        }

        // FBX text is UTF-8, the engine's paths are in the system's code page. Empty when it has no such letters, or
        // the text is not UTF-8: converting then throws, and a file's content must not.
        std::string ToEnginePath(const ufbx_string& utf8)
        {
            try
            {
                return std::filesystem::path(std::u8string(utf8.data, utf8.data + utf8.length)).string();
            }
            catch (const std::exception&)
            {
                return {};
            }
        }

        std::string FileNameOf(const std::string& path)
        {
            return path.substr(path.find_last_of("/\\:") + 1);
        }

        bool IsAbsolute(const std::string& path)
        {
            return path.starts_with('/') || path.starts_with('\\') || path.find(':') != std::string::npos;
        }

        // Reads one material's maps, with one warning for each it has to leave out.
        class MapReader
        {
        public:
            MapReader(const std::string& virtualPath, const std::string& material,
                      const std::vector<std::string>& embeddedStems, const FS::FileSystemManager& fileSystem)
                : m_VirtualPath(virtualPath),
                  m_Material(material),
                  m_EmbeddedStems(embeddedStems),
                  m_FileSystem(fileSystem)
            {
            }

            // The virtual path of a texture's image, or empty when it has none on disk.
            std::string Read(const ufbx_texture* texture, const char* slot) const
            {
                if (texture == nullptr)
                {
                    return {};
                }
                const ufbx_texture* const image = ImageOf(texture);
                if (image == nullptr || (image->relative_filename.length == 0 && image->absolute_filename.length == 0))
                {
                    Warn(slot, "has no image file; it is skipped.");
                    return {};
                }
                for (const std::string& candidate :
                     Candidates(ToEnginePath(image->relative_filename), ToEnginePath(image->absolute_filename)))
                {
                    std::string path = ResolveNextTo(m_VirtualPath, candidate);
                    if (IsFile(path))
                    {
                        return path;
                    }
                }
                // One embedded in the file is where LoadEmbeddedImages' caller stored it, in whichever format it has.
                if (image->has_file && image->file_index < m_EmbeddedStems.size())
                {
                    for (const std::string_view extension : EMBEDDED_IMAGE_EXTENSIONS)
                    {
                        std::string path = m_EmbeddedStems[image->file_index] + std::string(extension);
                        if (IsFile(path))
                        {
                            return path;
                        }
                    }
                }
                Warn(slot, "image '" +
                               ToString(image->relative_filename.length > 0 ? image->relative_filename
                                                                            : image->absolute_filename) +
                               "' is not next to the file nor in a textures folder (one embedded in the file "
                               "has to be stored first); it is skipped.");
                return {};
            }

            void Warn(const char* slot, const std::string& message) const
            {
                // One string, since the Logger puts a space between its arguments.
                LOGWARNING("[Material] " + m_VirtualPath + ": material '" + m_Material + "' " + slot + " " + message);
            }

        private:
            // Not FileSystemManager::Exists, which takes a folder too and throws for a name too long to be a file's.
            // Resolving a path throws when it is not text of the system's code page, as one in a double-byte code page
            // is once a byte of a letter was taken for a slash.
            bool IsFile(const std::string& virtualPath) const
            {
                try
                {
                    const auto      path = m_FileSystem.ResolvePhysical(virtualPath);
                    std::error_code error;
                    return path.has_value() && std::filesystem::is_regular_file(*path, error);
                }
                catch (const std::exception&)
                {
                    return false;
                }
            }

            // Where an image may be, best first. FBX files keep the paths of the artist's machine, so an absolute one
            // only gives a file name.
            static std::vector<std::string> Candidates(const std::string& relative, const std::string& absolute)
            {
                std::vector<std::string> candidates;
                if (!relative.empty() && !IsAbsolute(relative))
                {
                    candidates.push_back(relative);
                }
                for (const std::string& stored : { relative, absolute })
                {
                    const std::string name = FileNameOf(stored);
                    if (!name.empty())
                    {
                        candidates.insert(candidates.end(), { name, "textures/" + name, "../textures/" + name });
                    }
                }
                return candidates;
            }

            const std::string&              m_VirtualPath;
            const std::string&              m_Material;
            const std::vector<std::string>& m_EmbeddedStems;
            const FS::FileSystemManager&    m_FileSystem;
        };

        // A connected texture stands in for the colour, as in the programs that write FBX: what they leave in the
        // colour then is not meant to tint it. The factor counts either way.
        HM::Vector3 ColorOf(const ufbx_material_map& color, const ufbx_material_map& factor,
                            const HM::Vector3& fallback)
        {
            const HM::Vector3 base = TextureOf(color) != nullptr ? HM::Vector3(1.0f, 1.0f, 1.0f)
                                     : color.has_value           ? ToColor(color)
                                                                 : fallback;
            return base * ToFactor(factor, 1.0f);
        }

        // Whether the file itself gives a property 0. Values equal to the file's template are left out of it, so one
        // that only the template gives says nothing about the material.
        bool IsWrittenZero(const ufbx_material& source, std::string_view name)
        {
            return std::ranges::any_of(source.props.props, [name](const ufbx_prop& prop)
                                       { return ToString(prop.name) == name && prop.value_real == 0.0; });
        }

        struct Opacity
        {
            float               Value   = 1.0f;
            const ufbx_texture* Texture = nullptr;
        };

        // ufbx gives a Phong or Lambert material no opacity, only FBX's own transparency: a colour times a factor.
        Opacity OpacityOf(const ufbx_material& source)
        {
            const ufbx_material_map& opacity = source.pbr.opacity;
            if (opacity.has_value || TextureOf(opacity) != nullptr)
            {
                return { ToFactor(opacity, 1.0f), TextureOf(opacity) };
            }
            const ufbx_material_map& color  = source.fbx.transparency_color;
            const ufbx_material_map& factor = source.fbx.transparency_factor;
            if (source.features.pbr.enabled)
            {
                return {};
            }
            const ufbx_texture* const texture = TextureOf(color) != nullptr ? TextureOf(color) : TextureOf(factor);
            if (texture != nullptr)
            {
                const bool isOff = TextureOf(factor) == nullptr && IsWrittenZero(source, "TransparencyFactor");
                return { 1.0f, isOff ? nullptr : texture };
            }
            const HM::Vector3 tint  = color.has_value ? ToColor(color) : HM::Vector3(1.0f, 1.0f, 1.0f);
            const float       value = 1.0f - (tint.x() + tint.y() + tint.z()) / 3.0f * ToFactor(factor, 0.0f);
            // Some exporters write an opaque material as wholly transparent, and one that is would not be drawn.
            return { value > 0.0f ? value : 1.0f, nullptr };
        }

        void ReadOpacity(const ufbx_material& source, const MapReader& maps, LoadedMaterial& material)
        {
            const Opacity opacity = OpacityOf(source);
            if (opacity.Texture != nullptr)
            {
                if (IsSameImage(opacity.Texture, TextureOf(source.pbr.base_color)))
                {
                    material.AlphaMode = LoadedAlphaMode::Mask;
                }
                else
                {
                    maps.Warn("opacity", "has a texture of its own; only the base colour's alpha can be used.");
                }
                return;
            }
            if (opacity.Value < 1.0f)
            {
                material.AlphaMode           = LoadedAlphaMode::Blend;
                material.BaseColorFactor.w() = std::max(opacity.Value, 0.0f);
            }
        }

        void ReadNormal(const ufbx_material& source, const MapReader& maps, LoadedMaterial& material)
        {
            // These two have one slot for either: a normal map sits in it inside a Normal Bump node, a height bare.
            const bool                sharesSlot = source.shader_type == UFBX_SHADER_3DS_MAX_PHYSICAL_MATERIAL ||
                                                   source.shader_type == UFBX_SHADER_OPENPBR_MATERIAL;
            const ufbx_texture* const normal     = TextureOf(source.pbr.normal_map);
            const bool                isHeight =
                normal != nullptr ? sharesSlot && normal->shader == nullptr : TextureOf(source.fbx.bump) != nullptr;
            if (isHeight)
            {
                maps.Warn("bump", "map is a height, not a normal map; it is skipped.");
                return;
            }
            material.NormalMap = maps.Read(normal, "normal");
        }

        void ReadMetallicRoughness(const ufbx_material& source, const MapReader& maps, LoadedMaterial& material)
        {
            const ufbx_material_pbr_maps& pbr = source.pbr;
            // ufbx moves a glossiness to a map of its own, and leaves its inverse in the roughness.
            const bool hasRoughness = pbr.roughness.has_value || pbr.glossiness.has_value;
            material.Roughness =
                hasRoughness ? std::clamp(static_cast<float>(pbr.roughness.value_real), 0.0f, 1.0f) : 1.0f;
            material.Metallic = std::clamp(ToFactor(pbr.metalness, 0.0f), 0.0f, 1.0f);

            const ufbx_texture* const roughness = TextureOf(pbr.roughness);
            const ufbx_texture* const metalness = TextureOf(pbr.metalness);
            if (IsSameImage(roughness, metalness))
            {
                material.MetallicRoughnessMap = maps.Read(roughness, "metallic-roughness");
                if (!material.MetallicRoughnessMap.empty())
                {
                    material.Roughness = 1.0f;
                    material.Metallic  = 1.0f;
                }
            }
            else if (roughness != nullptr || metalness != nullptr || TextureOf(pbr.glossiness) != nullptr)
            {
                maps.Warn("metallic-roughness", "is not one texture with both; its values are used.");
            }
        }

        LoadedMaterial ReadMaterial(const ufbx_material& source, const std::string& name,
                                    const std::string& virtualPath, const std::vector<std::string>& embeddedStems,
                                    const FS::FileSystemManager& fileSystem)
        {
            const ufbx_material_pbr_maps& pbr = source.pbr;
            const MapReader               maps(virtualPath, name, embeddedStems, fileSystem);

            LoadedMaterial material;
            material.Name            = name;
            const HM::Vector3 color  = ColorOf(pbr.base_color, pbr.base_factor, HM::Vector3(1.0f, 1.0f, 1.0f));
            material.BaseColorFactor = HM::Vector4(color.x(), color.y(), color.z(), 1.0f);
            material.BaseColorMap    = maps.Read(TextureOf(pbr.base_color), "base colour");
            material.EmissiveFactor  = ColorOf(pbr.emission_color, pbr.emission_factor, HM::Vector3(0.0f, 0.0f, 0.0f));
            material.EmissiveMap     = maps.Read(TextureOf(pbr.emission_color), "emissive");
            // Without its map the white that let the map through would glow.
            if (TextureOf(pbr.emission_color) != nullptr && material.EmissiveMap.empty())
            {
                material.EmissiveFactor = HM::Vector3(0.0f, 0.0f, 0.0f);
            }
            ReadMetallicRoughness(source, maps, material);
            ReadOpacity(source, maps, material);
            ReadNormal(source, maps, material);
            material.OcclusionMap = maps.Read(TextureOf(pbr.ambient_occlusion), "occlusion");
            material.DoubleSided  = source.features.double_sided.enabled;
            return material;
        }
    }

    std::optional<std::vector<LoadedMaterial>> ReadFbxMaterials(const std::string& virtualPath, const std::string& path,
                                                                const FS::FileSystemManager& fileSystem)
    {
        const FbxScene scene = LoadFbxScene(path);
        if (!scene)
        {
            return std::nullopt;
        }
        const std::vector<std::string> embeddedStems = MakeEmbeddedImageStems(virtualPath, *scene);
        std::vector<LoadedMaterial>    materials;
        materials.reserve(scene->materials.count);
        for (size_t i = 0; i < scene->materials.count; ++i)
        {
            const ufbx_material& source = *scene->materials.data[i];
            const std::string name = source.name.length > 0 ? ToString(source.name) : "Material " + std::to_string(i);
            materials.push_back(ReadMaterial(source, name, virtualPath, embeddedStems, fileSystem));
        }
        return materials;
    }
}
