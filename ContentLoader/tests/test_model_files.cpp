#include "doctest/doctest/doctest.h"

#include "ContentLoader/api/AnimationLoader.hpp"
#include "ContentLoader/api/MaterialLoader.hpp"
#include "ContentLoader/api/MeshLoader.hpp"

#include "FileSystem/api/FileSystem.hpp"
#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/tests/test_helpers.hpp"
#include "HedgehogScripting/tests/test_log_capture.hpp"

#include "test_fbx_builder.hpp"
#include "test_gltf_builder.hpp"

#include <memory>
#include <string>
#include <vector>

// Every model format is read through the virtual file system: the file and, for glTF, its external
// buffers and images, named by a URI resolved next to the model. A mount alias other than assets://
// shows nothing is opened by a disk path the loader made up.
namespace
{
    using namespace GltfTest;

    const std::vector<float>    TRIANGLE = { 0, 0, 0, 1, 0, 0, 0, 1, 0 };
    const std::vector<uint16_t> INDICES  = { 0, 1, 2 };

    constexpr const char* TRIANGLE_OBJ = "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";

    // models:// at one temporary folder.
    struct Models
    {
        TempDir               Dir;
        FS::FileSystemManager Files;

        Models()
        {
            auto fs = std::make_unique<FS::FileSystem>();
            REQUIRE(fs->RegisterPath("models://", Dir.Path()));
            REQUIRE(Files.Register(std::move(fs)));
        }
    };

    // An indexed triangle, its JSON naming the buffer by bufferUri (empty: the GLB's own chunk).
    struct TriangleGltf
    {
        GltfBuilder Builder;
        std::string Rest;

        TriangleGltf()
        {
            const int position = Builder.AddAccessor(Builder.AddView(Bytes(TRIANGLE)), FLOAT, 3, "VEC3");
            const int indices  = Builder.AddAccessor(Builder.AddView(Bytes(INDICES)), UNSIGNED_SHORT, 3, "SCALAR");
            Rest = "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":" + std::to_string(position) +
                   "},\"indices\":" + std::to_string(indices) +
                   "}]}],\"nodes\":[{\"mesh\":0}],\"scenes\":[{\"nodes\":[0]}]";
        }

        std::string WithBuffer(const std::string& uri) const { return Builder.Body(Rest, ",\"uri\":\"" + uri + "\""); }
    };

    void CheckTriangle(const std::optional<ContentLoader::LoadedMesh>& mesh)
    {
        REQUIRE(mesh.has_value());
        CHECK(mesh->vertices.size() == 3);
        CHECK(mesh->indices.size() == 3);
    }
}

TEST_CASE("Model files - a .gltf reads its external .bin beside it, in a sibling folder and percent-encoded")
{
    Models             models;
    const TriangleGltf triangle;

    SUBCASE("beside it")
    {
        models.Dir.WriteFile("Robot/robot.gltf", triangle.WithBuffer("robot.bin"));
        models.Dir.WriteFile("Robot/robot.bin", triangle.Builder.Bin);
        CheckTriangle(ContentLoader::LoadMesh("models://Robot/robot.gltf", models.Files));
    }
    SUBCASE("in a sibling folder through ../")
    {
        models.Dir.WriteFile("Robot/robot.gltf", triangle.WithBuffer("../Shared/robot.bin"));
        models.Dir.WriteFile("Shared/robot.bin", triangle.Builder.Bin);
        CheckTriangle(ContentLoader::LoadMesh("models://Robot/robot.gltf", models.Files));
    }
    SUBCASE("percent-encoded")
    {
        models.Dir.WriteFile("Robot/robot.gltf", triangle.WithBuffer("robot%20data.bin"));
        models.Dir.WriteFile("Robot/robot data.bin", triangle.Builder.Bin);
        CheckTriangle(ContentLoader::LoadMesh("models://Robot/robot.gltf", models.Files));
    }
}

TEST_CASE("Model files - a .gltf whose .bin is missing fails with one error naming the virtual path")
{
    Models             models;
    const TriangleGltf triangle;
    models.Dir.WriteFile("Robot/robot.gltf", triangle.WithBuffer("missing.bin"));

    LogCapture log;
    CHECK_FALSE(ContentLoader::LoadMesh("models://Robot/robot.gltf", models.Files).has_value());
    const auto errors = log.Lines("[ERROR");
    REQUIRE(errors.size() == 1);
    CHECK(errors[0].find("models://Robot/robot.gltf") != std::string::npos);
}

TEST_CASE("Model files - a .glb, an OBJ and an FBX load through a mount")
{
    Models models;

    SUBCASE(".glb")
    {
        const TriangleGltf triangle;
        models.Dir.WriteFile("robot.glb", triangle.Builder.Glb(triangle.Rest));
        CheckTriangle(ContentLoader::LoadMesh("models://robot.glb", models.Files));
    }
    SUBCASE("OBJ")
    {
        models.Dir.WriteFile("triangle.obj", TRIANGLE_OBJ);
        CheckTriangle(ContentLoader::LoadMesh("models://triangle.obj", models.Files));
    }
    SUBCASE("FBX")
    {
        FbxTest::FbxBuilder builder;
        builder.AddMeshNode("Box", builder.AddMesh(FbxTest::Box(HM::Vector3(1.0f, 1.0f, 1.0f))));
        models.Dir.WriteFile("box.fbx", builder.Build());
        const auto mesh = ContentLoader::LoadMesh("models://box.fbx", models.Files);
        REQUIRE(mesh.has_value());
        CHECK(mesh->indices.size() == 36);
        CHECK(ContentLoader::LoadMaterials("models://box.fbx", models.Files).has_value());
        CHECK(ContentLoader::LoadAnimations("models://box.fbx", models.Files).has_value());
    }
}

TEST_CASE("Model files - a missing model of each format fails with one error naming the virtual path")
{
    Models models;
    for (const std::string path : { "models://none.gltf", "models://none.glb", "models://none.obj", "models://none.fbx" })
    {
        CAPTURE(path);
        LogCapture log;
        CHECK_FALSE(ContentLoader::LoadMesh(path, models.Files).has_value());
        const auto errors = log.Lines("[ERROR");
        REQUIRE(errors.size() == 1);
        CHECK(errors[0].find(path) != std::string::npos);
    }
}

TEST_CASE("Model files - a .gltf's external image is read through the mount")
{
    Models       models;
    TriangleGltf triangle;
    // A 2x1 binary PPM, which tinygltf's image decoder (stb_image) reads.
    std::string ppm = "P6\n2 1\n255\n";
    for (const unsigned char byte : { 255, 0, 0, 0, 0, 255 })
    {
        ppm.push_back(static_cast<char>(byte));
    }
    triangle.Rest += ",\"images\":[{\"uri\":\"../Textures/red%20blue.ppm\"}],\"textures\":[{\"source\":0}],"
                     "\"materials\":[{\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0}}}]";
    models.Dir.WriteFile("Robot/robot.gltf", triangle.WithBuffer("robot.bin"));
    models.Dir.WriteFile("Robot/robot.bin", triangle.Builder.Bin);

    SUBCASE("present")
    {
        models.Dir.WriteFile("Textures/red blue.ppm", ppm);
        LogCapture log;
        CheckTriangle(ContentLoader::LoadMesh("models://Robot/robot.gltf", models.Files));
        CHECK(log.Lines("[ERROR").empty());
        const auto materials = ContentLoader::LoadMaterials("models://Robot/robot.gltf", models.Files);
        REQUIRE(materials.has_value());
        REQUIRE(materials->size() == 1);
        CHECK((*materials)[0].BaseColorMap == "models://Textures/red blue.ppm");
    }
    SUBCASE("present but not an image: the load fails, naming the model")
    {
        models.Dir.WriteFile("Textures/red blue.ppm", "not an image");
        LogCapture log;
        CHECK_FALSE(ContentLoader::LoadMesh("models://Robot/robot.gltf", models.Files).has_value());
        const auto errors = log.Lines("[ERROR");
        REQUIRE(errors.size() == 1);
        CHECK(errors[0].find("models://Robot/robot.gltf") != std::string::npos);
    }
}

TEST_CASE("Model files - a URI climbing past the mount's root stays in the mount")
{
    Models             models;
    const TriangleGltf triangle;
    models.Dir.WriteFile("robot.gltf", triangle.WithBuffer("../../robot.bin"));
    models.Dir.WriteFile("robot.bin", triangle.Builder.Bin);
    // "../../" from models://robot.gltf folds to models://robot.bin: no URI reaches outside its mount.
    CheckTriangle(ContentLoader::LoadMesh("models://robot.gltf", models.Files));
}
