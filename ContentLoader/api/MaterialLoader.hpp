#pragma once

#include "ContentLoaderApi.hpp"
#include "LoadedMaterial.hpp"

#include "FileSystem/api/FileSystemManager.hpp"

#include <optional>
#include <string>
#include <vector>

namespace ContentLoader
{
    // The materials of a glTF or FBX file (under assets:// unless fileName names a mount), in the file's order, so
    // LoadedMesh::MaterialIndex indexes them. A map's image is named by its virtual path ("Models/Helmet/albedo.jpg"
    // for "Models/Helmet/Helmet.gltf"); one that cannot be used is left empty with one warning naming the material
    // and slot. Returns std::nullopt (after logging) when the path cannot be resolved, the format is unsupported
    // (OBJ is), or the file fails to parse.
    //
    // glTF: an image is named next to the file, whether it exists or not. One embedded in the file (a data: URI or a
    // buffer view) cannot be used. A map reading texture coordinates other than the first is kept with a warning.
    //
    // FBX: an image is looked for at its relative path, then by its bare name next to the file, in textures/ there
    // and in textures/ one folder up, and last where an image of LoadEmbeddedImages belongs; an absolute path in the
    // file is never opened. A Phong material is read as metallic 0 with a roughness from its shininess (Blender's
    // carry their own metallic), a Lambert one with a roughness of 1; either is opaque when written as wholly
    // transparent. A texture stands in for the value it is connected to; which UV set it reads is ignored. Left out
    // with a warning: metallic and roughness in separate textures, an opacity texture that is not the base colour's,
    // and a bump (height) map.
    [[nodiscard]] CONTENT_LOADER_API std::optional<std::vector<LoadedMaterial>>
        LoadMaterials(const std::string& fileName, const FS::FileSystemManager& fileSystem);

    // The images embedded in an FBX file, one for each image name its textures have, with the path to write it to,
    // where LoadMaterials then finds it: <the model's folder>/<its stem>_<the image's name>, the extension from its
    // content, or that of the one already stored there. Characters of the name other than A-Z, a-z, 0-9, '_' and '-'
    // become '_', and equal names are numbered, so a file cannot name a place outside the model's folder. Two models
    // can give one path (car.fbx with door_wood.png, car_door.fbx with wood.png). An image that is not a PNG, JPEG,
    // TGA or BMP is left out with a warning. Empty for a file without any, and for glTF and OBJ; nullopt, after
    // logging, for an FBX that cannot be read.
    [[nodiscard]] CONTENT_LOADER_API std::optional<std::vector<LoadedEmbeddedImage>>
        LoadEmbeddedImages(const std::string& fileName, const FS::FileSystemManager& fileSystem);

    // LoadMaterials for a .gltf or .glb file alone.
    CONTENT_LOADER_API std::optional<std::vector<LoadedMaterial>> LoadGltfMaterials(const std::string& fileName,
                                                                                   const FS::FileSystemManager& fileSystem);
}
