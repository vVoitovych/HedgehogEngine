#include "FbxEmbeddedImages.hpp"

#include "MaterialPath.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace ContentLoader
{
    namespace
    {
        constexpr size_t MAX_NAME_LENGTH = 128;

        // The formats an embedded image may have, which the engine's textures can.
        constexpr std::array<std::string_view, 4> EXTENSIONS = { ".png", ".jpg", ".tga", ".bmp" };

        // Textures of different names can show one content, which ufbx holds once and each gets a copy of. This bounds
        // the copies, so that a small malformed file cannot exhaust the machine's memory.
        constexpr size_t MAX_REPEATED_BYTES = size_t{ 256 } << 20;

        std::string_view StoredNameOf(const ufbx_texture_file& file)
        {
            const ufbx_string& stored =
                file.relative_filename.length > 0 ? file.relative_filename : file.absolute_filename;
            const std::string_view path(stored.data, stored.length);
            return path.substr(path.find_last_of("/\\:") + 1);
        }

        bool IsLetterOrDigit(char c)
        {
            return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
        }

        std::string ToLower(std::string text)
        {
            std::ranges::transform(text, text.begin(),
                                   [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
            return text;
        }

        // The stored name without its extension, as a file name of its own: it can name no folder.
        std::string ToSafeName(std::string_view name)
        {
            std::string safe(name.substr(0, std::min(name.find_last_of('.'), MAX_NAME_LENGTH)));
            std::ranges::replace_if(safe, [](char c) { return !IsLetterOrDigit(c) && c != '_' && c != '-'; }, '_');
            return safe.empty() ? "image" : safe;
        }

        bool StartsWith(std::span<const std::byte> bytes, std::initializer_list<unsigned char> start)
        {
            return bytes.size() >= start.size() &&
                   std::equal(start.begin(), start.end(), bytes.begin(),
                              [](unsigned char a, std::byte b) { return a == std::to_integer<unsigned char>(b); });
        }

        // A TGA starts with no mark of its own, so it has to be named one and its header to make sense.
        bool IsTga(std::span<const std::byte> bytes, std::string_view name)
        {
            constexpr size_t HEADER_SIZE = 18;
            if (bytes.size() < HEADER_SIZE || !ToLower(std::string(name)).ends_with(".tga"))
            {
                return false;
            }
            const auto at     = [bytes](size_t index) { return std::to_integer<int>(bytes[index]); };
            const int  type   = at(2) & ~8; // 8 marks run-length encoding
            const int  width  = at(12) | at(13) << 8;
            const int  height = at(14) | at(15) << 8;
            return at(1) <= 1 && type >= 1 && type <= 3 && width > 0 && height > 0;
        }

        // The extension of the content's format, whatever the name's; empty for one the engine does not read.
        std::string_view ExtensionOf(std::span<const std::byte> bytes, std::string_view name)
        {
            if (StartsWith(bytes, { 0x89, 'P', 'N', 'G' }))
            {
                return ".png";
            }
            if (StartsWith(bytes, { 0xFF, 0xD8, 0xFF }))
            {
                return ".jpg";
            }
            if (StartsWith(bytes, { 'B', 'M' }))
            {
                return ".bmp";
            }
            return IsTga(bytes, name) ? ".tga" : "";
        }
    }

    std::vector<std::string> MakeEmbeddedImageStems(const std::string& virtualPath, const ufbx_scene& scene)
    {
        const size_t      slash = virtualPath.find_last_of("/\\");
        const size_t      dot   = virtualPath.find_last_of('.');
        const std::string model = virtualPath.substr(
            0, dot != std::string::npos && (slash == std::string::npos || dot > slash) ? dot : std::string::npos);

        // Every file counts, embedded or not, since a scene opened without its images cannot tell. Names that differ
        // only by case or extension are numbered too: Windows, or a content of another format, could make them one.
        std::vector<std::string>             names(scene.texture_files.count);
        std::unordered_set<std::string>      taken;
        std::unordered_map<std::string, int> nextNumbers; // of each name, so that many equal ones are not recounted
        for (const ufbx_texture_file& file : scene.texture_files)
        {
            const std::string name   = ToSafeName(StoredNameOf(file));
            std::string       unique = name;
            int&              number = nextNumbers.try_emplace(ToLower(name), 2).first->second;
            while (!taken.insert(ToLower(unique)).second)
            {
                unique = name + "_" + std::to_string(number++);
            }
            names[file.index] = model + "_" + unique;
        }
        return names;
    }

    std::string FindStoredImage(const std::string& stem, const FS::FileSystemManager& fileSystem)
    {
        for (const std::string_view extension : EXTENSIONS)
        {
            std::string path = stem + std::string(extension);
            if (IsFile(path, fileSystem))
            {
                return path;
            }
        }
        return {};
    }

    std::optional<std::vector<LoadedEmbeddedImage>> ReadFbxEmbeddedImages(const std::string&           virtualPath,
                                                                          const std::string&           path,
                                                                          const FS::FileSystemManager& fileSystem)
    {
        const FbxScene scene = LoadFbxScene(path, FbxImages::Read);
        if (!scene)
        {
            return std::nullopt;
        }
        std::vector<LoadedEmbeddedImage> images;
        const std::vector<std::string>   stems = MakeEmbeddedImageStems(virtualPath, *scene);
        std::unordered_set<const void*>  contents;
        size_t                           repeatedBytes = 0;
        for (const ufbx_texture_file& file : scene->texture_files)
        {
            if (file.content.size == 0)
            {
                continue;
            }
            const std::span<const std::byte> bytes(static_cast<const std::byte*>(file.content.data), file.content.size);
            const std::string_view           name      = StoredNameOf(file);
            const std::string_view           extension = ExtensionOf(bytes, name);
            if (extension.empty())
            {
                LOGWARNING("[Material] " + virtualPath + ": the embedded image '" + std::string(name) +
                           "' is not a PNG, JPEG, TGA or BMP; it is skipped.");
                continue;
            }
            if (!contents.insert(file.content.data).second)
            {
                repeatedBytes += bytes.size();
                if (repeatedBytes > MAX_REPEATED_BYTES)
                {
                    LOGWARNING("[Material] " + virtualPath +
                               ": repeats its embedded images too often; the rest are skipped.");
                    break;
                }
            }
            std::string stored = FindStoredImage(stems[file.index], fileSystem);
            images.push_back({ stored.empty() ? stems[file.index] + std::string(extension) : std::move(stored),
                               { bytes.begin(), bytes.end() } });
        }
        return images;
    }
}
