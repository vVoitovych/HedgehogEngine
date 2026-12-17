#include "doctest/doctest/doctest.h"

#include "HedgehogEngine/api/Assets/EngineAssetDependencies.hpp"
#include "HedgehogEngine/api/Assets/ModelMaterialImport.hpp"
#include "HedgehogEngine/api/Containers/Mesh.hpp"

#include "EcsSerialization/api/Assets/AssetDependencyCollector.hpp"
#include "FileSystem/api/FileSystem.hpp"
#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/tests/test_helpers.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <ranges>
#include <string>
#include <vector>

// FeatureTest's FBX samples (Assets/Models/Fbx, written by Tools/Fbx/make_fbx_samples.ps1), end to end.
using namespace HedgehogEngine;

namespace
{
    std::filesystem::path RepositoryRoot()
    {
        // tests/ -> HedgehogEngine/ -> HedgehogEngine/ -> repository root.
        return std::filesystem::path(__FILE__).parent_path().parent_path().parent_path().parent_path();
    }

    struct FeatureTestFiles
    {
        FS::FileSystemManager Files;

        FeatureTestFiles()
        {
            auto fs = std::make_unique<FS::FileSystem>();
            fs->RegisterPath("engine://", RepositoryRoot());
            fs->RegisterPath("assets://", RepositoryRoot() / "Projects/FeatureTest/Assets");
            REQUIRE(Files.Register(std::move(fs)));
        }

        Mesh Load(const std::string& path) const
        {
            Mesh mesh;
            REQUIRE(mesh.LoadData(path, Files));
            return mesh;
        }
    };

    void CheckBounds(const Mesh& mesh, const HM::Vector3& low, const HM::Vector3& high)
    {
        for (int axis = 0; axis < 3; ++axis)
        {
            CAPTURE(axis);
            const auto [first, last] =
                std::ranges::minmax(mesh.GetPositions(), {}, [axis](const HM::Vector3& p) { return p[axis]; });
            CHECK(first[axis] == doctest::Approx(low[axis]).epsilon(1e-4));
            CHECK(last[axis] == doctest::Approx(high[axis]).epsilon(1e-4));
        }
    }
}

TEST_CASE("FBX samples - the Z-up crate in centimetres is the OBJ cube's size, its top up")
{
    const FeatureTestFiles project;
    CheckBounds(project.Load("engine://Content/Models/Default/cube.obj"), HM::Vector3(-1.0f, -1.0f, -1.0f),
                HM::Vector3(1.0f, 1.0f, 1.0f));
    const Mesh crate = project.Load("Models/Fbx/Crate.fbx");
    CheckBounds(crate, HM::Vector3(-1.0f, -1.0f, -1.0f), HM::Vector3(1.0f, 1.0f, 1.0f));

    // The texture's right half is on the faces that look up or down, its left half upright on the others.
    const auto& normals   = crate.GetNormals();
    const auto& uvs       = crate.GetTexCoords();
    const auto& positions = crate.GetPositions();
    REQUIRE(!normals.empty());
    for (size_t i = 0; i < normals.size(); ++i)
    {
        CAPTURE(i);
        if (normals[i].y() > 0.5f || normals[i].y() < -0.5f)
        {
            CHECK(uvs[i].x() >= 0.5f);
        }
        else
        {
            CHECK(uvs[i].x() <= 0.5f);
            CHECK(uvs[i].y() == doctest::Approx(positions[i].y() > 0.0f ? 0.0f : 1.0f)); // v runs down the image
        }
    }
}

TEST_CASE("FBX samples - the strip has its skeleton and its clip")
{
    const FeatureTestFiles project;
    const Mesh             strip = project.Load("Models/Fbx/Strip.fbx");
    CheckBounds(strip, HM::Vector3(-0.25f, 0.0f, -0.1f), HM::Vector3(0.25f, 2.0f, 0.1f));
    REQUIRE(strip.GetSkeleton() != nullptr);
    CHECK(strip.GetSkeleton()->JointNames.size() == 2);
    CHECK(strip.GetJoints().size() == strip.GetPositions().size());
    REQUIRE(strip.GetAnimationClips().size() == 1);
    CHECK(strip.GetAnimationClips()[0].Name == "Wave");
    CHECK(strip.GetAnimationClips()[0].Duration == doctest::Approx(2.0f));
}

TEST_CASE("FBX samples - the shipped materials are what importing the models writes")
{
    const FeatureTestFiles project;
    TempDir                dir;
    FS::FileSystemManager  files;
    auto                   fs = std::make_unique<FS::FileSystem>();
    fs->RegisterPath("assets://", dir.Path());
    REQUIRE(files.Register(std::move(fs)));
    std::filesystem::create_directories(dir.Path() / "Models");
    std::filesystem::create_directory(dir.Path() / "Models/Fbx");
    for (const char* name : { "Crate.fbx", "Crate.png", "Strip.fbx" })
    {
        std::filesystem::copy_file(RepositoryRoot() / "Projects/FeatureTest/Assets/Models/Fbx" / name,
                                   dir.Path() / "Models/Fbx" / name);
    }
    const std::vector<std::pair<std::string, std::string>> models = {
        { "Models/Fbx/Crate.fbx", "assets://Models/Fbx/Crate_Wood.material" },
        { "Models/Fbx/Strip.fbx", "assets://Models/Fbx/Strip_Rubber.material" },
    };
    for (const auto& [model, material] : models)
    {
        CAPTURE(model);
        REQUIRE(ImportModelMaterials(model, files).Written == std::vector<std::string>{ material });
        std::string shipped = project.Files.ReadTextFile(material).value_or("");
        std::erase(shipped, '\r'); // the checkout's line endings
        CHECK(files.ReadTextFile(material) == shipped);
    }
}

TEST_CASE("FBX samples - a package of Fbx.yaml takes the models, their materials and the texture")
{
    const FeatureTestFiles                     project;
    EcsSerialization::AssetDependencyCollector collector;
    RegisterEngineAssetDependencies(collector);
    const auto closure = collector.CollectScene("assets://Scenes/Fbx.yaml", project.Files);
    CHECK(closure.Warnings.empty());
    for (const char* asset : { "Crate.fbx", "Strip.fbx", "Crate_Wood.material", "Strip_Rubber.material", "Crate.png" })
    {
        CAPTURE(asset);
        CHECK(std::ranges::count(closure.Assets, "assets://Models/Fbx/" + std::string(asset)) == 1);
    }
}
