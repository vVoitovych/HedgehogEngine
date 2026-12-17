#pragma once

#include "ufbx.h"

#include <memory>
#include <string>

namespace ContentLoader
{
    struct FbxSceneDeleter
    {
        void operator()(ufbx_scene* scene) const { ufbx_free_scene(scene); }
    };
    using FbxScene = std::unique_ptr<ufbx_scene, FbxSceneDeleter>;

    // Whether the images embedded in a file are read with it (ufbx_texture_file::content).
    enum class FbxImages
    {
        Skip,
        Read
    };

    // Opens an FBX file (binary or ASCII) converted to the engine's space: right-handed, Y-up, metres.
    // Unit scale is baked into the geometry and the translations, never left as a node's scale. Every
    // mesh has normals. Null after logging one error when the file cannot be read or parsed.
    [[nodiscard]] FbxScene LoadFbxScene(const std::string& path, FbxImages images = FbxImages::Skip);
}
