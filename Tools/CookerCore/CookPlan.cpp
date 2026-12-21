#include "CookPlan.hpp"
#include "TextureCompression.hpp"

#include "HedgehogEngine/api/Assets/EngineAssetDependencies.hpp"
#include "HedgehogEngine/api/Containers/MaterialData.hpp"
#include "HedgehogEngine/api/Containers/MaterialSerializer.hpp"
#include "HedgehogEngine/api/Terrain/TerrainData.hpp"
#include "HedgehogEngine/HedgehogSettings/api/ProjectSettings.hpp"

#include "EcsSerialization/api/Assets/AssetDependencyCollector.hpp"

#include "FileSystem/api/FileSystem.hpp"
#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/api/PackArchive.hpp"
#include "FileSystem/api/PathUtils.hpp"

#include "ContentLoader/api/TextureLoader.hpp"

#include "yaml-cpp/yaml.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <tuple>

namespace Cooker
{
    namespace
    {
        constexpr std::string_view ENGINE_MOUNT     = "engine://";
        constexpr std::string_view PROJECT_MOUNT    = "project://";
        constexpr std::string_view ASSETS_MOUNT     = "assets://";
        constexpr const char*      ASSETS_FOLDER    = "Assets";
        constexpr int              MANIFEST_VERSION = 1;

        constexpr std::array<std::string_view, 3> SHADER_EXTENSIONS = { ".vert", ".frag", ".comp" };
        constexpr std::array<std::string_view, 5> IMAGE_EXTENSIONS  = { ".png", ".jpg", ".jpeg", ".tga", ".bmp" };

        bool IsCompressibleImage(const std::string& path)
        {
            std::string extension = std::filesystem::path(path).extension().string();
            std::transform(extension.begin(), extension.end(), extension.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
            return std::find(IMAGE_EXTENSIONS.begin(), IMAGE_EXTENSIONS.end(), extension) != IMAGE_EXTENSIONS.end();
        }

        // One sibling per image and encoding, however often it is named.
        void AddCompressedTexture(CookPlan& plan, const FS::FileSystemManager& files, std::set<std::string>& seen,
                                  const std::string& map, ContentLoader::TextureEncoding encoding)
        {
            if (map.empty())
                return;
            const std::string source = FS::ToAssetVirtualPath(FS::MakeAssetKey(map));
            if (!IsCompressibleImage(source))
                return;
            const std::optional<std::filesystem::path> physical = files.ResolvePhysical(source);
            const std::optional<std::filesystem::path> target =
                ToPackagePath(FS::ToAssetVirtualPath(ContentLoader::MakeCompressedTexturePath(map, encoding)));
            std::error_code error;
            // A missing map is already the closure's error.
            if (!physical || !target || !std::filesystem::is_regular_file(*physical, error))
                return;
            if (seen.insert(target->generic_string()).second)
                plan.Textures.push_back({ source, *physical, encoding, *target });
        }

        // The maps the closure's materials and terrains name, each as its slot uses it.
        void AddCompressedTextures(CookPlan& plan, const std::vector<std::string>& assets, const FS::FileSystemManager& files)
        {
            using ContentLoader::TextureEncoding;
            std::set<std::string> seen;
            for (const std::string& asset : assets)
            {
                const std::filesystem::path extension = std::filesystem::path(asset).extension();
                if (extension != ".material" && extension != HedgehogEngine::TERRAIN_EXTENSION)
                    continue;
                const std::optional<std::string> text = files.ReadTextFile(asset);
                if (!text)
                    continue;
                if (extension == ".material")
                {
                    HedgehogEngine::MaterialData material;
                    if (!HedgehogEngine::MaterialSerializer::ReadText(material, *text, asset))
                        continue;
                    AddCompressedTexture(plan, files, seen, material.baseColor, TextureEncoding::Color);
                    AddCompressedTexture(plan, files, seen, material.emissiveMap, TextureEncoding::Color);
                    AddCompressedTexture(plan, files, seen, material.normalMap, TextureEncoding::Normal);
                    AddCompressedTexture(plan, files, seen, material.metallicRoughnessMap, TextureEncoding::Data);
                    AddCompressedTexture(plan, files, seen, material.occlusionMap, TextureEncoding::Data);
                }
                else if (const HedgehogEngine::TerrainReadResult terrain = HedgehogEngine::ParseTerrain(*text); terrain.Data)
                {
                    for (const HedgehogEngine::TerrainLayer& layer : terrain.Data->Layers)
                    {
                        AddCompressedTexture(plan, files, seen, layer.BaseColor, TextureEncoding::Color);
                        AddCompressedTexture(plan, files, seen, layer.NormalMap, TextureEncoding::Normal);
                    }
                }
            }
        }

        // The DDS bytes of an image encoded as encoding, or nullopt when it does not decode.
        std::optional<std::vector<std::byte>> EncodeTexture(const CompressedTextureFile& texture)
        {
            FS::FileSystemManager files;
            auto                  fs = std::make_unique<FS::FileSystem>();
            fs->RegisterPath("source://", texture.Source.parent_path());
            files.Register(std::move(fs));
            ContentLoader::TextureLoader loader;
            if (!loader.LoadFromVirtualPath("source://" + texture.Source.filename().string(), files) || !loader.GetData())
                return std::nullopt;

            const auto   width  = static_cast<uint32_t>(loader.GetWidth());
            const auto   height = static_cast<uint32_t>(loader.GetHeight());
            const auto*  rgba   = static_cast<const uint8_t*>(loader.GetData());
            const auto compressed = CompressTexture(std::span(rgba, size_t(width) * height * 4), width, height, texture.Encoding);
            if (!compressed)
                return std::nullopt;
            return ContentLoader::WriteDds(*compressed);
        }

        struct ManifestEntry
        {
            uintmax_t   Size = 0;
            std::string Hash;
        };

        // The previous cook's files by target path; empty when there is no readable manifest.
        std::map<std::string, ManifestEntry> ReadManifest(const std::filesystem::path& outDir)
        {
            std::map<std::string, ManifestEntry> entries;
            try
            {
                const YAML::Node manifest = YAML::LoadFile((outDir / MANIFEST_FILE_NAME).string());
                if (manifest["version"].as<int>() != MANIFEST_VERSION)
                    return entries;
                for (const YAML::Node& file : manifest["files"])
                    entries[file["path"].as<std::string>()] = { file["size"].as<uintmax_t>(), file["hash"].as<std::string>() };
            }
            catch (const YAML::Exception&)
            {
                entries.clear();
            }
            return entries;
        }

        bool WriteManifest(const std::filesystem::path& outDir, const std::map<std::string, ManifestEntry>& entries)
        {
            YAML::Emitter out;
            out << YAML::BeginMap << YAML::Key << "version" << YAML::Value << MANIFEST_VERSION;
            out << YAML::Key << "files" << YAML::Value << YAML::BeginSeq;
            for (const auto& [path, entry] : entries)
            {
                out << YAML::Flow << YAML::BeginMap << YAML::Key << "path" << YAML::Value << path << YAML::Key << "size"
                    << YAML::Value << entry.Size << YAML::Key << "hash" << YAML::Value << entry.Hash << YAML::EndMap;
            }
            out << YAML::EndSeq << YAML::EndMap;

            std::ofstream file(outDir / MANIFEST_FILE_NAME, std::ios::binary);
            file << out.c_str() << '\n';
            return static_cast<bool>(file);
        }
    }

    std::optional<std::filesystem::path> ToPackagePath(const std::string& virtualPath)
    {
        // A package's root is both the engine root and the project root.
        std::string_view mount;
        for (const std::string_view candidate : { ENGINE_MOUNT, PROJECT_MOUNT, ASSETS_MOUNT })
            if (virtualPath.starts_with(candidate))
                mount = candidate;
        if (mount.empty())
            return std::nullopt;

        // Folded inside its mount, so a ".." cannot reach out of it.
        const std::filesystem::path relative = std::filesystem::path(virtualPath.substr(mount.size())).lexically_normal();
        if (relative.empty() || relative.is_absolute() || relative.has_root_name() || *relative.begin() == "..")
            return std::nullopt;
        return mount == ASSETS_MOUNT ? std::filesystem::path(ASSETS_FOLDER) / relative : relative;
    }

    std::vector<std::string> ListProjectScenes(const std::filesystem::path& projectRoot)
    {
        std::vector<std::string> scenes;
        std::error_code          error;
        for (const auto& entry : std::filesystem::directory_iterator(projectRoot / ASSETS_FOLDER / "Scenes", error))
            if (entry.is_regular_file(error) && entry.path().extension() == ".yaml")
                scenes.push_back(std::string(ASSETS_MOUNT) + "Scenes/" + entry.path().filename().string());
        std::sort(scenes.begin(), scenes.end());
        return scenes;
    }

    CookPlan BuildCookPlan(const std::filesystem::path& projectRoot, const std::vector<std::string>& extraScenes,
                           const std::filesystem::path& engineRoot, bool compressTextures)
    {
        CookPlan plan;

        // The engine's own files (graphs, shaders) from the engine, the game's from the project;
        // with no engine root given the project is its own engine, as a package or the dev tree is.
        FS::FileSystemManager files;
        auto                  fs = std::make_unique<FS::FileSystem>();
        fs->RegisterPath(std::string(ENGINE_MOUNT), engineRoot.empty() ? projectRoot : engineRoot);
        fs->RegisterPath(std::string(PROJECT_MOUNT), projectRoot);
        fs->RegisterPath(std::string(ASSETS_MOUNT), projectRoot / ASSETS_FOLDER);
        files.Register(std::move(fs));

        HedgehogSettings::ProjectSettings project;
        if (!project.Load(HedgehogSettings::ProjectSettings::PATH, files))
        {
            plan.Errors.push_back((projectRoot / "Project.yaml").string() + " is missing or malformed.");
            return plan;
        }

        std::vector<std::string> scenes = extraScenes;
        if (project.GetStartupScene().empty())
            plan.Errors.push_back("The project '" + project.GetName() + "' has no startup scene.");
        else
            scenes.insert(scenes.begin(), project.GetStartupScene());

        // A file the engine does without is packaged only when the project has it.
        std::vector<std::string> runtimeAssets;
        for (const HedgehogEngine::EngineRuntimeAsset& asset : HedgehogEngine::GetEngineRuntimeAssets())
            if (asset.Required || files.Exists(asset.Path))
                runtimeAssets.push_back(asset.Path);

        EcsSerialization::AssetDependencyCollector collector;
        HedgehogEngine::RegisterEngineAssetDependencies(collector);
        const EcsSerialization::AssetDependencies closure = collector.Collect(scenes, runtimeAssets, files);
        plan.Errors.insert(plan.Errors.end(), closure.Warnings.begin(), closure.Warnings.end());

        for (const std::string& asset : closure.Assets)
        {
            const std::optional<std::filesystem::path> target   = ToPackagePath(asset);
            const std::optional<std::filesystem::path> physical = files.ResolvePhysical(asset);
            if (!target || !physical)
            {
                plan.Errors.push_back(asset + " cannot be packaged: only engine://, project:// and assets:// files can.");
                continue;
            }
            plan.Files.push_back({ asset, *physical, *target });
        }

        // A package lays engine://X and project://X both at X: two different files with one
        // target cannot both ship. One file reached by two names is packaged once.
        std::map<std::string, const CookFile*> byTarget;
        std::vector<CookFile>                  unique;
        for (const CookFile& file : plan.Files)
        {
            const std::string key   = file.Target.lexically_normal().generic_string();
            const auto        found = byTarget.find(key);
            std::error_code   error;
            if (found == byTarget.end())
                byTarget.emplace(key, &file);
            else if (!std::filesystem::equivalent(found->second->Source, file.Source, error))
                plan.Errors.push_back(key + " is both " + found->second->VirtualPath + " and " + file.VirtualPath +
                                      ", which are different files.");
        }
        for (const CookFile& file : plan.Files)
            if (byTarget.at(file.Target.lexically_normal().generic_string()) == &file)
                unique.push_back(file);
        plan.Files = std::move(unique);

        if (compressTextures)
            AddCompressedTextures(plan, closure.Assets, files);
        return plan;
    }

    std::optional<std::string> HashFile(const std::filesystem::path& path)
    {
        std::ifstream file(path, std::ios::binary);
        if (!file)
            return std::nullopt;

        constexpr uint64_t FNV_OFFSET = 14695981039346656037ull;
        constexpr uint64_t FNV_PRIME  = 1099511628211ull;
        uint64_t           hash       = FNV_OFFSET;
        std::array<char, 64 * 1024> buffer{};
        while (file.read(buffer.data(), buffer.size()) || file.gcount() > 0)
        {
            for (std::streamsize i = 0; i < file.gcount(); ++i)
                hash = (hash ^ static_cast<unsigned char>(buffer[static_cast<size_t>(i)])) * FNV_PRIME;
        }

        char text[17] = {};
        std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(hash));
        return std::string(text);
    }

    CookResult CookPackage(const CookPlan& plan, const std::filesystem::path& outDir, const CookOptions& options)
    {
        CookResult result;
        if (!plan.Errors.empty())
        {
            result.Errors = plan.Errors;
            return result;
        }

        const std::map<std::string, ManifestEntry> previous = ReadManifest(outDir);
        std::map<std::string, ManifestEntry>       written;
        const auto unmanaged = [&](const std::string& path)
        { return std::find(options.Unmanaged.begin(), options.Unmanaged.end(), path) != options.Unmanaged.end(); };

        // Encoded first, in memory, so an image that does not decode leaves the package untouched.
        std::vector<std::tuple<std::string, std::filesystem::path, std::vector<std::byte>>> encoded;
        for (const CompressedTextureFile& texture : plan.Textures)
        {
            const std::string           key    = texture.Target.generic_string();
            const std::filesystem::path target = outDir / texture.Target;
            std::error_code             error;
            const uintmax_t             size = std::filesystem::file_size(texture.Source, error);
            const std::optional<std::string> sourceHash = HashFile(texture.Source);
            if (error || !sourceHash)
            {
                result.Errors.push_back(texture.VirtualPath + " cannot be read.");
                continue;
            }
            const std::string hash = *sourceHash + "-" + std::to_string(TEXTURE_ENCODER_VERSION);
            const auto        old  = previous.find(key);
            if (old != previous.end() && old->second.Size == size && old->second.Hash == hash &&
                std::filesystem::is_regular_file(target, error))
            {
                ++result.Unchanged;
            }
            else if (std::optional<std::vector<std::byte>> bytes = EncodeTexture(texture))
            {
                encoded.emplace_back(key, target, std::move(*bytes));
            }
            else
            {
                result.Errors.push_back(texture.VirtualPath + " cannot be decoded as an image to compress.");
                continue;
            }
            written[key] = { size, hash };
        }
        if (!result.Errors.empty())
            return result;
        for (const CookFile& file : plan.Files)
        {
            const std::string           key    = file.Target.generic_string();
            const std::filesystem::path target = outDir / file.Target;
            if (unmanaged(key))
            {
                continue; // the caller writes it
            }
            std::error_code             error;
            const uintmax_t             size = std::filesystem::file_size(file.Source, error);
            const std::optional<std::string> hash = HashFile(file.Source);
            if (error || !hash)
            {
                result.Errors.push_back(file.VirtualPath + " cannot be read.");
                continue;
            }

            const auto old = previous.find(key);
            if (old != previous.end() && old->second.Size == size && old->second.Hash == *hash &&
                std::filesystem::is_regular_file(target, error) && std::filesystem::file_size(target, error) == size)
            {
                ++result.Unchanged;
            }
            else
            {
                std::filesystem::create_directories(target.parent_path(), error);
                if (!std::filesystem::copy_file(file.Source, target, std::filesystem::copy_options::overwrite_existing, error))
                {
                    result.Errors.push_back(file.VirtualPath + " cannot be copied to " + target.string() + ": " + error.message());
                    continue;
                }
                ++result.Copied;
            }
            written[key] = { size, *hash };
        }

        for (const auto& [key, target, bytes] : encoded)
        {
            std::error_code error;
            std::filesystem::create_directories(target.parent_path(), error);
            std::ofstream file(target, std::ios::binary);
            file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
            if (!file)
            {
                // Neither recorded with the new hash nor left truncated, so the next cook encodes it again.
                written.erase(key);
                std::error_code removeError;
                std::filesystem::remove(target, removeError);
                result.Errors.push_back(target.string() + " cannot be written.");
            }
            else
                ++result.TexturesCompressed;
        }

        // A file that could not be written stops the removals: the package keeps what it had (a game
        // packed over a loose one keeps its loose content), and the manifest keeps listing those files,
        // so the next cook removes them.
        if (!result.Errors.empty() || !options.RemoveStale)
        {
            for (const auto& [path, entry] : previous)
            {
                if (!unmanaged(path))
                {
                    written.emplace(path, entry);
                }
            }
            if (!WriteManifest(outDir, written))
                result.Errors.push_back((outDir / MANIFEST_FILE_NAME).string() + " cannot be written.");
            return result;
        }

        // Files an earlier cook packaged that the project no longer references. A path written this
        // time under another ASCII case (an asset renamed only in case) is, in a case-insensitive
        // folder, the one file just copied over: removing it would remove that copy, so it is renamed
        // to the new spelling instead (its folders keep theirs). In a case-sensitive folder they are
        // two files, and the old one goes.
        std::map<std::string, std::string> writtenByKey;
        for (const auto& [path, entry] : written)
        {
            writtenByKey.emplace(FS::MakePackKey(path).value_or(path), path);
        }
        for (const auto& [path, entry] : previous)
        {
            if (written.contains(path) || unmanaged(path))
            {
                continue;
            }
            std::error_code error;
            const auto      same = writtenByKey.find(FS::MakePackKey(path).value_or(path));
            if (same != writtenByKey.end() &&
                std::filesystem::equivalent(outDir / path, outDir / same->second, error))
            {
                std::filesystem::rename(outDir / path, outDir / same->second, error); // the spelling only
                continue;
            }
            if (std::filesystem::remove(outDir / path, error))
            {
                ++result.Removed;
            }
            else if (error)
            {
                written.emplace(path, entry); // still there: the next cook tries again
            }
        }

        if (!WriteManifest(outDir, written))
            result.Errors.push_back((outDir / MANIFEST_FILE_NAME).string() + " cannot be written.");
        return result;
    }

    bool IsShaderStale(const std::filesystem::path& source)
    {
        std::filesystem::path spirv = source;
        spirv += ".spv";
        std::error_code error;
        if (!std::filesystem::exists(spirv, error))
            return true;
        return std::filesystem::last_write_time(spirv, error) < std::filesystem::last_write_time(source, error);
    }

    std::vector<std::string> CompileStaleShaders(const std::filesystem::path& shaderDirectory,
                                                 const std::filesystem::path& glslc, size_t& compiled)
    {
        std::vector<std::string> failed;
        compiled = 0;
        std::error_code error;
        for (const auto& entry : std::filesystem::recursive_directory_iterator(shaderDirectory, error))
        {
            const std::string extension = entry.path().extension().string();
            if (!entry.is_regular_file() ||
                std::find(SHADER_EXTENSIONS.begin(), SHADER_EXTENSIONS.end(), extension) == SHADER_EXTENSIONS.end() ||
                !IsShaderStale(entry.path()))
                continue;

            // cmd.exe strips the outer quotes, keeping the quoted paths inside.
            const std::string command = "\"\"" + glslc.string() + "\" -I \"" + shaderDirectory.string() + "\" \"" +
                                        entry.path().string() + "\" -o \"" + entry.path().string() + ".spv\"\"";
            if (std::system(command.c_str()) != 0)
                failed.push_back(entry.path().string());
            else
                ++compiled;
        }
        return failed;
    }
}
