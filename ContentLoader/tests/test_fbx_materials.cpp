#include "doctest/doctest/doctest.h"

#include "ContentLoader/api/MaterialLoader.hpp"
#include "ContentLoader/api/MeshLoader.hpp"

#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/tests/test_helpers.hpp"
#include "HedgehogScripting/tests/test_log_capture.hpp"

#include "test_fbx_builder.hpp"
#include "test_gltf_builder.hpp"

#include <exception>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

using ContentLoader::LoadedAlphaMode;
using ContentLoader::LoadedMaterial;
using namespace FbxTest;

namespace
{
    // 3ds Max's glTF material, whose values and textures ufbx finds under "3dsMax|main|".
    const std::string GLTF_MATERIAL =
        FbxBuilder::Integer("3dsMax|ClassIDa", 0x38420192) + FbxBuilder::Integer("3dsMax|ClassIDb", 0x45fe4e1b);

    struct ModelFolder
    {
        TempDir               Dir;
        FS::FileSystemManager FileSystem;

        // images are empty files, by their path under Assets.
        explicit ModelFolder(const FbxBuilder& builder, const std::vector<std::string>& images = {})
        {
            Dir.WriteFile("Models/Car/car.fbx", builder.Build());
            for (const std::string& image : images)
            {
                Dir.WriteFile(image, "image");
            }
            GltfTest::MountAssets(FileSystem, Dir.Path());
        }

        std::vector<LoadedMaterial> Load() const
        {
            const auto materials = ContentLoader::LoadMaterials("Models/Car/car.fbx", FileSystem);
            REQUIRE(materials.has_value());
            return *materials;
        }
    };

    bool IsNear(const HM::Vector4& a, const HM::Vector4& b)
    {
        return (a - b).LengthSlow() < 1e-5f;
    }

    bool IsNear(const HM::Vector3& a, const HM::Vector3& b)
    {
        return (a - b).LengthSlow() < 1e-5f;
    }

    // A box drawn with one material of the given properties.
    int64_t AddPaintedBox(FbxBuilder& builder, const std::string& properties, const std::string& shadingModel = "phong")
    {
        const int64_t node = builder.AddMeshNode("Box", builder.AddMesh(Box(HM::Vector3(1.0f, 1.0f, 1.0f))));
        return builder.AddMaterial("Paint", node, properties, shadingModel);
    }
}

TEST_CASE("FBX materials - every material in the order of MaterialIndex, a Phong one with its values and maps")
{
    FbxBuilder builder;
    builder.AddMaterial("Unused", builder.AddNode("Empty"));
    const int64_t paint = AddPaintedBox(
        builder, FbxBuilder::Color("DiffuseColor", 0.5f, 0.25f, 1.0f) + FbxBuilder::Number("DiffuseFactor", 0.5) +
                     FbxBuilder::Color("EmissiveColor", 1.0f, 0.5f, 0.0f) + FbxBuilder::Number("EmissiveFactor", 2.0) +
                     FbxBuilder::Number("ShininessExponent", 25.0));
    builder.AddTexture(paint, { "NormalMap" }, "maps\\normal.png");
    const ModelFolder folder(builder, { "Models/Car/maps/normal.png" });

    LogCapture log;
    const auto materials = folder.Load();
    const auto mesh      = ContentLoader::LoadMesh("Models/Car/car.fbx", folder.FileSystem);
    CHECK(log.Lines("[WARNING").empty());
    REQUIRE(materials.size() == 2);
    REQUIRE(mesh.has_value());
    CHECK(mesh->MaterialIndex == 1);
    CHECK(materials[0].Name == "Unused");
    const LoadedMaterial& material = materials[1];
    CHECK(material.Name == "Paint");
    CHECK(IsNear(material.BaseColorFactor, HM::Vector4(0.25f, 0.125f, 0.5f, 1.0f)));
    CHECK(IsNear(material.EmissiveFactor, HM::Vector3(2.0f, 1.0f, 0.0f)));
    CHECK(material.Metallic == 0.0f);
    CHECK(material.Roughness == doctest::Approx(0.5f)); // 1 - sqrt(25) / 10
    CHECK(material.NormalMap == "assets://Models/Car/maps/normal.png");
    CHECK(material.BaseColorMap.empty());
    CHECK(material.AlphaMode == LoadedAlphaMode::Opaque);
    CHECK_FALSE(material.DoubleSided);
}

TEST_CASE("FBX materials - a PBR one, its metallic and roughness in one texture")
{
    FbxBuilder    builder;
    const int64_t paint = AddPaintedBox(builder,
                                        GLTF_MATERIAL + FbxBuilder::Color("3dsMax|main|baseColor", 0.5f, 0.25f, 1.0f) +
                                            FbxBuilder::Number("3dsMax|main|roughness", 0.3) +
                                            FbxBuilder::Number("3dsMax|main|metalness", 0.8) +
                                            FbxBuilder::Integer("3dsMax|main|DoubleSided", 1),
                                        "unknown");

    SUBCASE("values")
    {
        const LoadedMaterial material = ModelFolder(builder).Load().front();
        CHECK(IsNear(material.BaseColorFactor, HM::Vector4(0.5f, 0.25f, 1.0f, 1.0f)));
        CHECK(material.Metallic == doctest::Approx(0.8f));
        CHECK(material.Roughness == doctest::Approx(0.3f));
        CHECK(material.DoubleSided);
    }
    SUBCASE("maps stand in for the values")
    {
        builder.AddTexture(paint, { "3dsMax|main|baseColorMap" }, "albedo.png");
        builder.AddTexture(paint, { "3dsMax|main|roughnessMap", "3dsMax|main|metalnessMap" }, "mr.png");
        builder.AddTexture(paint, { "3dsMax|main|ambientOcclusionMap" }, "ao.png");
        const ModelFolder    folder(builder, { "Models/Car/albedo.png", "Models/Car/mr.png", "Models/Car/ao.png" });
        LogCapture           log;
        const LoadedMaterial material = folder.Load().front();
        CHECK(log.Lines("[WARNING").empty());
        CHECK(IsNear(material.BaseColorFactor, HM::Vector4(1.0f, 1.0f, 1.0f, 1.0f)));
        CHECK(material.BaseColorMap == "assets://Models/Car/albedo.png");
        CHECK(material.MetallicRoughnessMap == "assets://Models/Car/mr.png");
        CHECK(material.OcclusionMap == "assets://Models/Car/ao.png");
        CHECK(material.Metallic == 1.0f);
        CHECK(material.Roughness == 1.0f);
    }
    SUBCASE("separate maps are left out with a warning")
    {
        builder.AddTexture(paint, { "3dsMax|main|roughnessMap" }, "rough.png");
        builder.AddTexture(paint, { "3dsMax|main|metalnessMap" }, "metal.png");
        const ModelFolder    folder(builder, { "Models/Car/rough.png", "Models/Car/metal.png" });
        LogCapture           log;
        const LoadedMaterial material = folder.Load().front();
        CHECK(log.Lines("[WARNING").size() == 1);
        CHECK(log.Lines("metallic-roughness").size() == 1);
        CHECK(material.MetallicRoughnessMap.empty());
        CHECK(material.Metallic == doctest::Approx(0.8f));
        CHECK(material.Roughness == doctest::Approx(0.3f));
    }
}

TEST_CASE("FBX materials - a glossiness is turned into a roughness")
{
    FbxBuilder builder;
    AddPaintedBox(builder,
                  FbxBuilder::Integer("3dsMax|ClassIDa", 0xd00f1e00) + // PBR Material (Metal/Rough)
                      FbxBuilder::Integer("3dsMax|ClassIDb", 0xbe77e500) +
                      FbxBuilder::Integer("3dsMax|main|useGlossiness", 1) +
                      FbxBuilder::Number("3dsMax|main|roughness", 0.8),
                  "unknown");
    CHECK(ModelFolder(builder).Load().front().Roughness == doctest::Approx(0.2f));
}

TEST_CASE("FBX materials - Blender's Phong carries its metallic, roughness and alpha")
{
    FbxBuilder builder;
    builder.Creator = "Blender (stable FBX IO) - 4.2.0 - 5.12.0";
    const std::string properties =
        FbxBuilder::Number("ReflectionFactor", 0.75) + FbxBuilder::Number("ShininessExponent", 25.0);
    SUBCASE("see-through")
    {
        AddPaintedBox(builder, properties + FbxBuilder::Number("TransparencyFactor", 0.25));
        const LoadedMaterial material = ModelFolder(builder).Load().front();
        CHECK(material.Metallic == doctest::Approx(0.75f));
        CHECK(material.Roughness == doctest::Approx(0.5f));
        CHECK(material.AlphaMode == LoadedAlphaMode::Blend);
        CHECK(material.BaseColorFactor.w() == doctest::Approx(0.75f));
    }
    SUBCASE("invisible stays so")
    {
        AddPaintedBox(builder, properties + FbxBuilder::Number("TransparencyFactor", 1.0));
        const LoadedMaterial material = ModelFolder(builder).Load().front();
        CHECK(material.AlphaMode == LoadedAlphaMode::Blend);
        CHECK(material.BaseColorFactor.w() == 0.0f);
    }
    SUBCASE("alpha from the base colour's image")
    {
        const int64_t paint = AddPaintedBox(builder, properties + FbxBuilder::Number("TransparencyFactor", 0.0));
        builder.AddTexture(paint, { "DiffuseColor", "TransparencyFactor" }, "leaf.png");
        CHECK(ModelFolder(builder, { "Models/Car/leaf.png" }).Load().front().AlphaMode == LoadedAlphaMode::Mask);
    }
}

TEST_CASE("FBX materials - a bump map is not taken for a normal map")
{
    const std::string physical =
        FbxBuilder::Integer("3dsMax|ClassIDa", 0x3d6b1cec) + FbxBuilder::Integer("3dsMax|ClassIDb", 0xdeadc001);
    for (const bool isPhysical : { true, false })
    {
        CAPTURE(isPhysical);
        FbxBuilder    builder;
        const int64_t paint = isPhysical ? AddPaintedBox(builder, physical, "unknown") : AddPaintedBox(builder, "");
        builder.AddTexture(paint, { isPhysical ? "3dsMax|Parameters|bump_map" : "Bump" }, "height.png");
        const ModelFolder folder(builder, { "Models/Car/height.png" });
        LogCapture        log;
        CHECK(folder.Load().front().NormalMap.empty());
        CHECK(log.Lines("'Paint' bump map is a height").size() == 1);
    }
}

TEST_CASE("FBX materials - transparency")
{
    const auto load = [](const std::string& properties)
    {
        FbxBuilder builder;
        AddPaintedBox(builder, properties);
        return ModelFolder(builder).Load().front();
    };
    const std::string white = FbxBuilder::Color("TransparentColor", 1.0f, 1.0f, 1.0f);

    const LoadedMaterial glass = load(white + FbxBuilder::Number("TransparencyFactor", 0.75));
    CHECK(glass.AlphaMode == LoadedAlphaMode::Blend);
    CHECK(glass.BaseColorFactor.w() == doctest::Approx(0.25f));

    // Maya writes an opaque material as a black transparency with a factor of 1, others as wholly transparent.
    CHECK(load(FbxBuilder::Color("TransparentColor", 0.0f, 0.0f, 0.0f) + FbxBuilder::Number("TransparencyFactor", 1.0))
              .AlphaMode == LoadedAlphaMode::Opaque);
    CHECK(load(white + FbxBuilder::Number("TransparencyFactor", 0.0)).AlphaMode == LoadedAlphaMode::Opaque);
    CHECK(load(white + FbxBuilder::Number("TransparencyFactor", 1.0)).AlphaMode == LoadedAlphaMode::Opaque);
    CHECK(load("").AlphaMode == LoadedAlphaMode::Opaque);
}

TEST_CASE("FBX materials - the base colour's alpha cuts out, another opacity texture is left out")
{
    for (const bool shared : { true, false })
    {
        CAPTURE(shared);
        FbxBuilder    builder;
        const int64_t paint = AddPaintedBox(builder, "");
        if (shared)
        {
            builder.AddTexture(paint, { "DiffuseColor", "TransparentColor" }, "leaf.png");
        }
        else
        {
            builder.AddTexture(paint, { "DiffuseColor" }, "leaf.png");
            builder.AddTexture(paint, { "TransparentColor" }, "holes.png");
        }
        const ModelFolder    folder(builder, { "Models/Car/leaf.png", "Models/Car/holes.png" });
        LogCapture           log;
        const LoadedMaterial material = folder.Load().front();
        CHECK(material.BaseColorMap == "assets://Models/Car/leaf.png");
        CHECK(material.AlphaMode == (shared ? LoadedAlphaMode::Mask : LoadedAlphaMode::Opaque));
        CHECK(material.AlphaCutoff == 0.5f);
        CHECK(log.Lines("[WARNING").size() == (shared ? 0 : 1));
    }
}

TEST_CASE("FBX materials - a transparency texture with a factor of 0 is off")
{
    FbxBuilder    builder;
    const int64_t paint = AddPaintedBox(builder, FbxBuilder::Number("TransparencyFactor", 0.0));
    builder.AddTexture(paint, { "DiffuseColor", "TransparentColor" }, "gloss_in_alpha.png");
    const LoadedMaterial material = ModelFolder(builder, { "Models/Car/gloss_in_alpha.png" }).Load().front();
    CHECK(material.AlphaMode == LoadedAlphaMode::Opaque);
    CHECK_FALSE(material.BaseColorMap.empty());
}

TEST_CASE("FBX materials - image names outside ASCII")
{
    // UTF-8 for 'trad' with an umlaut, and 'derevo' in Cyrillic: which of them the system's code page has varies.
    for (const std::string& utf8 : { std::string("tr\xC3\xA4"
                                                 "d.png"),
                                     std::string("\xD0\xB4\xD0\xB5\xD1\x80\xD0\xB5\xD0\xB2\xD0\xBE.png") })
    {
        CAPTURE(utf8);
        FbxBuilder builder;
        builder.AddTexture(AddPaintedBox(builder, ""), { "DiffuseColor" }, utf8);
        const ModelFolder           folder(builder);
        const std::filesystem::path name(std::u8string(utf8.begin(), utf8.end()));
        std::ofstream(folder.Dir.Path() / "Models/Car" / name) << "image";

        std::string narrow;
        try
        {
            narrow = name.string();
        }
        catch (const std::exception&)
        {
        }
        LogCapture        log;
        const std::string map = folder.Load().front().BaseColorMap;
        CHECK(map == (narrow.empty() ? "" : "assets://Models/Car/" + narrow));
        CHECK(log.Lines("[WARNING").size() == (narrow.empty() ? 1 : 0));
    }
}

TEST_CASE("FBX materials - a name that cannot be an image's is left out with a warning")
{
    for (const std::string& name :
         { std::string("."), std::string("..\\"), std::string("textures\\"), std::string(40000, 'x') + ".png",
           std::string("what?<>|*.png"), std::string("assets://Models/Car"), std::string() })
    {
        CAPTURE(name.substr(0, 40));
        FbxBuilder builder;
        builder.AddTexture(AddPaintedBox(builder, ""), { "DiffuseColor" }, name);
        const ModelFolder folder(builder, { "Models/Car/textures/other.png" });
        LogCapture        log;
        CHECK(folder.Load().front().BaseColorMap.empty());
        CHECK(log.Lines("[WARNING").size() == 1);
    }
}

TEST_CASE("FBX materials - an image is looked for next to the file and in textures folders")
{
    struct Case
    {
        std::string Relative;
        std::string Absolute;
        std::string OnDisk;
    };
    const std::string       artist = "C:\\Users\\artist\\tex\\wood.png";
    const std::vector<Case> cases  = {
        { artist, artist, "Models/Car/wood.png" },
        { "", artist, "Models/Car/wood.png" },
        { "..\\shared\\wood.png", artist, "Models/shared/wood.png" },
        { "..\\..\\..\\tex\\wood.png", artist, "Models/Car/textures/wood.png" },
        { artist, "", "Models/textures/wood.png" },
        { "/home/artist/wood.png", "", "Models/Car/wood.png" },
    };
    for (const Case& expected : cases)
    {
        CAPTURE(expected.Relative);
        FbxBuilder builder;
        builder.AddTexture(AddPaintedBox(builder, ""), { "DiffuseColor" }, expected.Relative, expected.Absolute);
        const ModelFolder folder(builder, { expected.OnDisk });
        LogCapture        log;
        CHECK(folder.Load().front().BaseColorMap == "assets://" + expected.OnDisk);
        CHECK(log.Lines("[WARNING").empty());
    }
}

TEST_CASE("FBX materials - a missing image is left out with one warning, even where an absolute path has it")
{
    TempDir elsewhere;
    elsewhere.WriteFile("wood.png", "image");
    const std::string absolute = (elsewhere.Path() / "wood.png").string();

    FbxBuilder    builder;
    const int64_t paint = AddPaintedBox(builder, FbxBuilder::Color("EmissiveColor", 0.0f, 0.0f, 0.0f));
    builder.AddTexture(paint, { "DiffuseColor" }, absolute, absolute);
    const ModelFolder folder(builder);
    {
        LogCapture log;
        CHECK(folder.Load().front().BaseColorMap.empty());
        CHECK(log.Lines("[WARNING").size() == 1);
        CHECK(log.Lines("material 'Paint' base colour").size() == 1);
        CHECK(log.Lines("wood.png").size() == 1);
    }

    // A glow whose image is missing does not light the whole surface.
    builder.AddTexture(paint, { "EmissiveColor" }, "glow.png");
    CHECK(IsNear(ModelFolder(builder).Load().front().EmissiveFactor, HM::Vector3(0.0f, 0.0f, 0.0f)));
}

TEST_CASE("LoadMaterials - reads glTF as LoadGltfMaterials does, and refuses an OBJ")
{
    // tests/ -> ContentLoader/ -> repository root.
    const std::filesystem::path assets =
        std::filesystem::path(__FILE__).parent_path().parent_path().parent_path() / "Projects/FeatureTest/Assets";
    FS::FileSystemManager fileSystem;
    GltfTest::MountAssets(fileSystem, assets);
    const std::string helmet = "Models/DamagedHelmet/DamagedHelmet.gltf";
    const auto        any    = ContentLoader::LoadMaterials(helmet, fileSystem);
    const auto        gltf   = ContentLoader::LoadGltfMaterials(helmet, fileSystem);
    REQUIRE(any.has_value());
    REQUIRE(gltf.has_value());
    REQUIRE(any->size() == 1);
    REQUIRE(gltf->size() == 1);
    const LoadedMaterial& a = any->front();
    const LoadedMaterial& b = gltf->front();
    CHECK(a.Name == b.Name);
    CHECK(IsNear(a.BaseColorFactor, b.BaseColorFactor));
    CHECK(IsNear(a.EmissiveFactor, b.EmissiveFactor));
    CHECK(a.Metallic == b.Metallic);
    CHECK(a.Roughness == b.Roughness);
    CHECK(a.NormalScale == b.NormalScale);
    CHECK(a.OcclusionStrength == b.OcclusionStrength);
    CHECK(a.AlphaMode == b.AlphaMode);
    CHECK(a.AlphaCutoff == b.AlphaCutoff);
    CHECK(a.DoubleSided == b.DoubleSided);
    CHECK(a.BaseColorMap == b.BaseColorMap);
    CHECK(a.MetallicRoughnessMap == b.MetallicRoughnessMap);
    CHECK(a.NormalMap == b.NormalMap);
    CHECK(a.OcclusionMap == b.OcclusionMap);
    CHECK(a.EmissiveMap == b.EmissiveMap);

    TempDir dir;
    dir.WriteFile("mesh.obj", "v 0 0 0\n");
    FS::FileSystemManager temporary;
    GltfTest::MountAssets(temporary, dir.Path());
    for (const char* name : { "mesh.obj", "missing.fbx" })
    {
        CAPTURE(name);
        LogCapture log;
        CHECK_FALSE(ContentLoader::LoadMaterials(name, temporary).has_value());
        CHECK(log.Lines("[ERROR").size() == 1);
    }
}
