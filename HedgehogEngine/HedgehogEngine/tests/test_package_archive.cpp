#include "doctest/doctest/doctest.h"

#include "HedgehogEngine/api/EngineContext.hpp"
#include "HedgehogEngine/api/Containers/MaterialData.hpp"
#include "HedgehogEngine/api/Containers/MaterialSerializer.hpp"
#include "HedgehogEngine/api/Prefab/PrefabManager.hpp"
#include "HedgehogEngine/api/Scene/SceneManager.hpp"
#include "HedgehogEngine/HedgehogSettings/api/ProjectSettings.hpp"

#include "HedgehogAnimation/api/AnimatorControllerFile.hpp"

#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/api/PackArchive.hpp"
#include "FileSystem/api/PathUtils.hpp"
#include "FileSystem/tests/test_helpers.hpp"

#include <filesystem>
#include <memory>
#include <string>

namespace
{
    // Makes archive the package for one test, then clears it.
    struct PackageOverride
    {
        explicit PackageOverride(std::shared_ptr<const FS::PackArchive> archive)
        {
            FS::SetPackageArchive(std::move(archive));
        }
        ~PackageOverride() { FS::SetPackageArchive(nullptr); }
        PackageOverride(const PackageOverride&)            = delete;
        PackageOverride& operator=(const PackageOverride&) = delete;
    };

    // A package archive of FeatureTest's own files, laid out as a package folder: the project's files
    // and the engine's at the root.
    std::shared_ptr<const FS::PackArchive> PackFeatureTest(const TempDir& output)
    {
        const std::filesystem::path engine  = FS::GetEngineRootDirectory();
        const std::filesystem::path project = engine / FS::DEFAULT_PROJECT_DIRECTORY;

        FS::PackWriter writer;
        writer.Add("Project.yaml", project / "Project.yaml");
        for (const char* asset : { "Scenes/Prefabs.yaml", "Prefabs/LampPost.prefab",
                                   "Materials/Pbr/Dielectric_R000.material", "Animations/TwoBoneStrip.animctrl" })
        {
            writer.Add(std::string("Assets/") + asset, project / "Assets" / asset);
        }
        writer.Add(std::string(FS::SHADERS_DIRECTORY) + "/ToneMap.shader",
                   engine / FS::SHADERS_DIRECTORY / "ToneMap.shader");

        const std::filesystem::path target = output.Path() / FS::PACKAGE_ARCHIVE_NAME;
        REQUIRE(writer.Write(target));
        auto archive = FS::PackArchive::Open(target);
        REQUIRE(archive);
        return archive;
    }
}

TEST_CASE("Package archive - the engine reads a scene, a material, a prefab and a controller from it alone")
{
    TempDir               output;
    const PackageOverride package(PackFeatureTest(output));

    HedgehogEngine::EngineContext context;
    const FS::FileSystemManager&  files = context.GetFileSystem();

    // Every mount is the archive's: nothing resolves to disk.
    for (const char* path : { "project://Project.yaml", "assets://Scenes/Prefabs.yaml", "shaders://ToneMap.shader",
                              "engine://Project.yaml" })
    {
        CAPTURE(path);
        CHECK(files.IsFile(path));
        CHECK_FALSE(files.ResolvePhysical(path));
    }
    CHECK(files.ListDirectory("assets://") == std::vector<FS::DirectoryEntry>{
        { "Animations", true }, { "Materials", true }, { "Prefabs", true }, { "Scenes", true } });

    HedgehogSettings::ProjectSettings project;
    REQUIRE(project.Load(HedgehogSettings::ProjectSettings::PATH, files));
    CHECK(project.GetName() == "FeatureTest");

    // The scene loads by virtual path, and its prefab instance with it.
    REQUIRE(context.GetSceneManager().LoadScene("assets://Scenes/Prefabs.yaml"));
    CHECK(context.GetSceneManager().GetScenePath() == "assets://Scenes/Prefabs.yaml");

    const ECS::Entity lamp = context.GetPrefabs().Instantiate("assets://Prefabs/LampPost.prefab");
    CHECK(lamp != ECS::INVALID_ENTITY);

    HedgehogEngine::MaterialData material;
    HedgehogEngine::MaterialSerializer::Deserialize(material, "assets://Materials/Pbr/Dielectric_R000.material", files);
    CHECK(material.roughness == doctest::Approx(0.0f)); // the file's, not the default 0.5

    const std::optional<std::string> controllerText = files.ReadTextFile("assets://Animations/TwoBoneStrip.animctrl");
    REQUIRE(controllerText);
    const HedgehogAnimation::AnimatorControllerParseResult controller =
        HedgehogAnimation::ParseAnimatorController(*controllerText);
    CHECK_MESSAGE(controller.Controller.has_value(), controller.Error);

    // The package needs no files on disk to find its roots: they are the executable's folder.
    CHECK(FS::GetEngineRootDirectory() == FS::GetExecutableDirectory());
    CHECK(FS::GetProjectRootDirectory() == FS::GetExecutableDirectory());
}

TEST_CASE("Package archive - with none set, the roots and mounts are the dev tree's")
{
    REQUIRE_FALSE(FS::GetPackageArchive());
    HedgehogEngine::EngineContext context;
    const FS::FileSystemManager&  files = context.GetFileSystem();
    CHECK(files.ResolvePhysical("engine://Engine.yaml"));
    CHECK(files.ResolvePhysical("assets://Scenes/Default.yaml"));
    CHECK(FS::GetEngineRootDirectory() != FS::GetExecutableDirectory());
}
