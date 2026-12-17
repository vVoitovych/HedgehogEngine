#include "doctest/doctest/doctest.h"

#include "Panels/ContentTypes.hpp"

using Editor::ContentType;
using Editor::GetContentType;

TEST_CASE("Content types - every model format is a mesh, in any case")
{
    for (const char* path : { "assets://Models/a.obj", "assets://Models/a.gltf", "a.glb", "a.fbx", "assets://A.FBX" })
    {
        CAPTURE(path);
        CHECK(GetContentType(path, false) == ContentType::Mesh);
    }
    CHECK(GetContentType("assets://Models/a.fbx.bak", false) == ContentType::Other);
    CHECK(GetContentType("assets://Models/car.fbx", true) == ContentType::Folder);
}

TEST_CASE("Content types - a .yaml is a scene only in a Scenes folder")
{
    CHECK(GetContentType("assets://Scenes/a.yaml", false) == ContentType::Scene);
    CHECK(GetContentType("assets://Other/a.yaml", false) == ContentType::Other);
}
