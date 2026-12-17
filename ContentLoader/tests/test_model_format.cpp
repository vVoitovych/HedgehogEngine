#include "doctest/doctest/doctest.h"

#include "ContentLoader/api/MeshLoader.hpp"
#include "ContentLoader/api/ModelFormat.hpp"

#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/tests/test_helpers.hpp"

#include "test_gltf_builder.hpp"

#include <string>
#include <vector>

using ContentLoader::GetModelFormat;
using ContentLoader::ModelFormat;
using namespace GltfTest;

TEST_CASE("Model format - every extension names its format, in any case")
{
    for (const char* path : { "a.obj", "assets://Models/Car.OBJ", "Models\\car.Obj" })
    {
        CAPTURE(path);
        CHECK(GetModelFormat(path) == ModelFormat::Obj);
    }
    for (const char* path : { "a.gltf", "A.GLTF", "a.b.Gltf", "a.glb", "CAR.GLB", "car.gLb" })
    {
        CAPTURE(path);
        CHECK(GetModelFormat(path) == ModelFormat::Gltf);
    }
    for (const char* path : { "a.fbx", "Soldier.FBX", "engine://Content/a.Fbx" })
    {
        CAPTURE(path);
        CHECK(GetModelFormat(path) == ModelFormat::Fbx);
    }
}

TEST_CASE("Model format - anything else is no model")
{
    for (const char* path : { "", "fbx", "afbx", "a.png", "a.fbx.material", "a.fbx/readme", "a.fbx ", "a." })
    {
        CAPTURE(path);
        CHECK(GetModelFormat(path) == ModelFormat::None);
    }
}

TEST_CASE("Model format - a mesh loads whatever the case of its extension")
{
    TempDir dir;
    dir.WriteFile("TRIANGLE.OBJ", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    GltfBuilder builder;
    const int   position =
        builder.AddAccessor(builder.AddView(Bytes(std::vector<float>{ 0, 0, 0, 1, 0, 0, 0, 1, 0 })), FLOAT, 3, "VEC3");
    const std::string scene = "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":" + std::to_string(position) +
                              "}}]}],\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}]";
    dir.WriteFile("TRIANGLE.GLB", builder.Glb(scene));
    dir.WriteFile("TRIANGLE.Gltf", builder.Gltf(scene));
    FS::FileSystemManager fileSystem;
    MountAssets(fileSystem, dir.Path());

    for (const char* name : { "TRIANGLE.OBJ", "TRIANGLE.GLB", "TRIANGLE.Gltf" })
    {
        CAPTURE(name);
        const auto mesh = ContentLoader::LoadMesh(name, fileSystem);
        REQUIRE(mesh.has_value());
        CHECK(mesh->vertices.size() == 3);
        CHECK(mesh->indices.size() == 3);
    }
}
