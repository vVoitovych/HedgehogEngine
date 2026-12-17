#include "doctest/doctest/doctest.h"

#include "HedgehogEngine/api/Assets/GltfMaterialImport.hpp"
#include "HedgehogEngine/api/Assets/ModelMaterialImport.hpp"
#include "HedgehogEngine/api/Containers/MaterialData.hpp"
#include "HedgehogEngine/api/Containers/MaterialSerializer.hpp"

#include "ContentLoader/tests/test_fbx_builder.hpp"
#include "FileSystem/api/FileSystem.hpp"
#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/tests/test_helpers.hpp"
#include "Logger/api/Logger.hpp"

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

using namespace HedgehogEngine;
using FbxTest::FbxBuilder;

namespace
{
    std::string CarFbx(const std::vector<std::string>& materials)
    {
        FbxBuilder    builder;
        const int64_t node = builder.AddMeshNode("Body", builder.AddMesh(FbxTest::Box(HM::Vector3(1.0f, 1.0f, 1.0f))));
        for (size_t i = 0; i < materials.size(); ++i)
        {
            // The shade tells which material a file came from.
            const double shade = static_cast<double>(i + 1) / 10.0;
            builder.AddTexture(builder.AddMaterial(materials[i], node,
                                                   FbxBuilder::Color("EmissiveColor", 1.0f, 1.0f, 1.0f) +
                                                       FbxBuilder::Number("EmissiveFactor", shade)),
                               { "DiffuseColor" }, "paint.png");
        }
        return builder.Build();
    }

    // A temp assets:// holding Models/Car/car.fbx, a node with the given materials.
    struct CarProject
    {
        TempDir               Dir;
        FS::FileSystemManager FileSystem;

        explicit CarProject(const std::vector<std::string>& materials)
        {
            Dir.WriteFile("Models/Car/car.fbx", CarFbx(materials));
            Dir.WriteFile("Models/Car/paint.png", "image");
            auto fs = std::make_unique<FS::FileSystem>();
            fs->RegisterPath("assets://", Dir.Path());
            REQUIRE(FileSystem.Register(std::move(fs)));
        }

        MaterialData Read(const std::string& path) const
        {
            MaterialData data;
            MaterialSerializer::Deserialize(data, path, FileSystem);
            return data;
        }
    };
}

TEST_CASE("Model material import - an FBX's materials are written beside it once, and edits are kept")
{
    const CarProject               project({ "Paint", "Window: glass" });
    const std::vector<std::string> expected = { "assets://Models/Car/car_Paint.material",
                                                "assets://Models/Car/car_Window__glass.material" };

    const ModelMaterialImportResult first = ImportModelMaterials("Models\\Car\\car.fbx", project.FileSystem);
    CHECK(first.Error.empty());
    CHECK(first.Paths == expected);
    CHECK(first.Written == expected);
    const MaterialData paint = project.Read(expected[0]);
    CHECK(paint.baseColor == "Models/Car/paint.png");
    CHECK(paint.metallic == 0.0f);
    CHECK(paint.emissiveFactor.x() == doctest::Approx(0.1f));

    project.Dir.WriteFile("Models/Car/car_Paint.material", "Type: 0\nRoughness: 0.125\n");
    const ModelMaterialImportResult again = ImportModelMaterials("assets://Models/Car/car.fbx", project.FileSystem);
    CHECK(again.Error.empty());
    CHECK(again.Paths == expected);
    CHECK(again.Written.empty());
    CHECK(project.Read(expected[0]).roughness == 0.125f);
}

TEST_CASE("Model material import - materials whose files would be one get a file each, the same every time")
{
    // Windows gives "paint" and "Paint" one file too, and the last one is really called Paint_2.
    const CarProject project({ "Paint", "a b", "paint", "a.b", "Paint", "Paint_2" });
    const ModelMaterialImportResult first = ImportModelMaterials("Models/Car/car.fbx", project.FileSystem);
    const std::string               stem  = "assets://Models/Car/car_";
    CHECK(first.Paths == std::vector<std::string>{ stem + "Paint.material", stem + "a_b.material",
                                                   stem + "paint_3.material", stem + "a_b_2.material",
                                                   stem + "Paint_4.material", stem + "Paint_2.material" });
    CHECK(first.Written == first.Paths);
    for (size_t i = 0; i < first.Paths.size(); ++i)
    {
        CAPTURE(first.Paths[i]);
        CHECK(project.Read(first.Paths[i]).emissiveFactor.x() == doctest::Approx(static_cast<double>(i + 1) / 10.0));
    }

    const ModelMaterialImportResult again = ImportModelMaterials("Models/Car/car.fbx", project.FileSystem);
    CHECK(again.Paths == first.Paths);
    CHECK(again.Written.empty());
}

TEST_CASE("Model material import - a name longer than a file's is cut")
{
    const CarProject project({ std::string(5000, 'x') + "1", std::string(5000, 'x') + "2" });
    const ModelMaterialImportResult result = ImportModelMaterials("Models/Car/car.fbx", project.FileSystem);
    const std::string               stem   = "assets://Models/Car/car_" + std::string(128, 'x');
    CHECK(result.Written == std::vector<std::string>{ stem + ".material", stem + "_2.material" });
}

TEST_CASE("Model material import - a material whose path is too long for Windows is logged and left out")
{
    // The model's own path fits, its material's does not.
    const CarProject  project({ "Paint" });
    const std::string folder = "Models/" + std::string(120, 'd') + "/";
    project.Dir.WriteFile(folder + "car.fbx", CarFbx({ std::string(128, 'x'), "Paint" }));
    const ModelMaterialImportResult result = ImportModelMaterials(folder + "car.fbx", project.FileSystem);
    CHECK(result.Error.empty());
    CHECK(result.Paths.size() == 2);
    CHECK(result.Written == std::vector<std::string>{ "assets://" + folder + "car_Paint.material" });
}

TEST_CASE("Model material import - materials that shared a file before keep it for the first")
{
    const CarProject project({ "Paint", "paint" });
    project.Dir.WriteFile("Models/Car/car_Paint.material", "Type: 0\nRoughness: 0.125\n");
    const ModelMaterialImportResult result = ImportModelMaterials("Models/Car/car.fbx", project.FileSystem);
    CHECK(result.Written == std::vector<std::string>{ "assets://Models/Car/car_paint_2.material" });
    CHECK(project.Read("assets://Models/Car/car_Paint.material").roughness == 0.125f);
}

TEST_CASE("Model material import - an embedded image is written once, and the material names it")
{
    using namespace std::string_literals;
    const std::string png = "\x89PNG\r\n\x1A\n and the rest"s;
    const CarProject  project({ "Paint" });
    FbxBuilder        builder;
    const int64_t node = builder.AddMeshNode("Body", builder.AddMesh(FbxTest::Box(HM::Vector3(1.0f, 1.0f, 1.0f))));
    builder.AddTexture(builder.AddMaterial("Skin", node), { "DiffuseColor" }, "skin.png", "", png);
    project.Dir.WriteFile("Models/Hero/hero.fbx", builder.Build());

    const ModelMaterialImportResult first = ImportModelMaterials("Models\\Hero\\hero.fbx", project.FileSystem);
    CHECK(first.Written == std::vector<std::string>{ "assets://Models/Hero/hero_Skin.material" });
    CHECK(project.FileSystem.ReadTextFile("assets://Models/Hero/hero_skin.png") == png);
    CHECK(project.Read("assets://Models/Hero/hero_Skin.material").baseColor == "Models/Hero/hero_skin.png");

    // An image painted over since is kept.
    project.Dir.WriteFile("Models/Hero/hero_skin.png", "mine");
    CHECK(ImportModelMaterials("Models/Hero/hero.fbx", project.FileSystem).Written.empty());
    CHECK(project.FileSystem.ReadTextFile("assets://Models/Hero/hero_skin.png") == "mine"s);
}

TEST_CASE("Model material import - an embedded image that cannot be written is logged and the rest goes on")
{
    const CarProject  project({ "Paint" });
    const std::string folder = "Models/" + std::string(120, 'd') + "/";
    FbxBuilder        builder;
    const int64_t node = builder.AddMeshNode("Body", builder.AddMesh(FbxTest::Box(HM::Vector3(1.0f, 1.0f, 1.0f))));
    builder.AddTexture(builder.AddMaterial("Skin", node), { "DiffuseColor" }, std::string(128, 'x') + ".png", "",
                       "\x89PNG and the rest");
    builder.AddTexture(builder.AddMaterial("Hair", node), { "DiffuseColor" }, "hair.png", "", "\x89PNG and the rest");
    project.Dir.WriteFile(folder + "hero.fbx", builder.Build());

    int       errors = 0;
    const int sink   = EngineLogger::Logger::Instance().AddSink(
        [&errors](EngineLogger::LogLevel, const std::string& line)
        { errors += line.find("xxx.png cannot be written") != std::string::npos ? 1 : 0; });
    const ModelMaterialImportResult result = ImportModelMaterials(folder + "hero.fbx", project.FileSystem);
    EngineLogger::Logger::Instance().RemoveSink(sink);
    CHECK(errors == 1);
    REQUIRE(result.Written == std::vector<std::string>{ "assets://" + folder + "hero_Skin.material",
                                                        "assets://" + folder + "hero_Hair.material" });
    CHECK(project.Read(result.Written[0]).baseColor.empty());
    CHECK(project.Read(result.Written[1]).baseColor == folder + "hero_hair.png");
}

TEST_CASE("Model material import - a file without readable materials says so")
{
    const CarProject project({ "Paint" });
    project.Dir.WriteFile("Models/mesh.obj", "v 0 0 0\n");
    for (const char* path : { "Models/missing.fbx", "Models/mesh.obj" })
    {
        CAPTURE(path);
        const ModelMaterialImportResult result = ImportModelMaterials(path, project.FileSystem);
        CHECK(result.Paths.empty());
        CHECK(result.Error == "assets://" + std::string(path) + " cannot be read for its materials.");
    }
    // The glTF call stays one for glTF.
    CHECK(ImportGltfMaterials("Models/Car/car.fbx", project.FileSystem).Error ==
          "assets://Models/Car/car.fbx cannot be read as a glTF file.");
    CHECK_FALSE(std::filesystem::exists(project.Dir.Path() / "Models/Car/car_Paint.material"));
}
