#pragma once

#include <algorithm>
#include <array>
#include <string_view>

namespace ContentLoader
{
    // The model files the loaders tell apart. Which of them a loader reads is its own contract.
    enum class ModelFormat
    {
        None, // not a model file
        Obj,
        Gltf, // .gltf and .glb
        Fbx
    };

    // The format path's extension names, in any case ("Car.GLB" is Gltf); the file is not opened.
    [[nodiscard]] inline ModelFormat GetModelFormat(std::string_view path)
    {
        struct ExtensionFormat
        {
            std::string_view Extension;
            ModelFormat      Format;
        };
        constexpr std::array EXTENSIONS = {
            ExtensionFormat{ ".obj", ModelFormat::Obj },
            ExtensionFormat{ ".gltf", ModelFormat::Gltf },
            ExtensionFormat{ ".glb", ModelFormat::Gltf },
            ExtensionFormat{ ".fbx", ModelFormat::Fbx },
        };
        // The extensions are lower-case ASCII, so only A-Z needs folding, whatever the locale.
        const auto sameLetter = [](char letter, char lower)
        { return (letter >= 'A' && letter <= 'Z' ? static_cast<char>(letter - 'A' + 'a') : letter) == lower; };

        for (const ExtensionFormat& entry : EXTENSIONS)
        {
            if (path.size() >= entry.Extension.size() &&
                std::ranges::equal(path.substr(path.size() - entry.Extension.size()), entry.Extension, sameLetter))
            {
                return entry.Format;
            }
        }
        return ModelFormat::None;
    }
}
