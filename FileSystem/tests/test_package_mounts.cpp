#include "doctest/doctest/doctest.h"

#include "FileSystem/api/FileSystem.hpp"
#include "FileSystem/api/PackArchive.hpp"
#include "FileSystem/api/PathUtils.hpp"
#include "test_helpers.hpp"

#include <memory>
#include <string>
#include <vector>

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

    // A package archive laid out as a package folder.
    std::shared_ptr<const FS::PackArchive> PackPackage(const TempDir& dir, bool withShaders = true)
    {
        FS::PackWriter writer;
        writer.Add("Project.yaml", dir.WriteFile("src/Project.yaml", "name: Packed\n"));
        writer.Add("Graphs/game.graph", dir.WriteFile("src/game.graph", "graph"));
        writer.Add("Assets/Scenes/Main.yaml", dir.WriteFile("src/Main.yaml", "scene"));
        if (withShaders)
        {
            writer.Add(std::string(FS::SHADERS_DIRECTORY) + "/Fxaa.shader", dir.WriteFile("src/Fxaa.shader", "fxaa"));
        }
        const std::filesystem::path target = dir.Path() / (withShaders ? "Game.hpak" : "NoShaders.hpak");
        REQUIRE(writer.Write(target));
        auto archive = FS::PackArchive::Open(target);
        REQUIRE(archive);
        return archive;
    }
}

TEST_CASE("Package archive - while set, the roots are the executable's folder unless overridden")
{
    TempDir                     dir;
    const std::filesystem::path engine  = FS::GetEngineRootDirectory();
    const std::filesystem::path project = FS::GetProjectRootDirectory();
    {
        const PackageOverride package(PackPackage(dir));
        CHECK(FS::GetPackageArchive());
        CHECK(FS::GetEngineRootDirectory() == FS::GetExecutableDirectory());
        CHECK(FS::GetProjectRootDirectory() == FS::GetExecutableDirectory());

        FS::SetProjectRootDirectory(dir.Path());
        CHECK(FS::GetProjectRootDirectory() == dir.Path());
        FS::SetProjectRootDirectory({});
    }
    CHECK_FALSE(FS::GetPackageArchive());
    CHECK(FS::GetEngineRootDirectory() == engine);
    CHECK(FS::GetProjectRootDirectory() == project);
}

TEST_CASE("Package archive - MountEngineFiles and MountProjectFiles mount from it")
{
    TempDir               dir;
    const PackageOverride package(PackPackage(dir));

    FS::FileSystem files;
    REQUIRE(FS::MountEngineFiles(files));
    CHECK(files.GetMountPoints().empty()); // nothing on disk
    CHECK(files.ReadTextFile("project://Project.yaml") == "name: Packed\n");
    CHECK(files.ReadTextFile("engine://Graphs/game.graph") == "graph");
    CHECK(files.ReadTextFile("assets://Scenes/Main.yaml") == "scene");
    CHECK(files.ReadTextFile("shaders://Fxaa.shader") == "fxaa");

    FS::FileSystem project;
    REQUIRE(FS::MountProjectFiles(project));
    CHECK(project.GetAliases() == std::vector<std::string>{ FS::PROJECT_ALIAS });
    CHECK(project.ReadTextFile("project://Project.yaml") == "name: Packed\n");
}

TEST_CASE("Package archive - a root override wins over it for the mounts it names")
{
    TempDir dir;
    TempDir project;
    project.WriteFile("Project.yaml", "name: Loose\n");
    project.WriteFile("Assets/Scenes/Main.yaml", "loose scene");
    const PackageOverride package(PackPackage(dir));
    FS::SetProjectRootDirectory(project.Path());

    FS::FileSystem files;
    const bool     mounted = FS::MountEngineFiles(files);
    FS::FileSystem projectOnly;
    const bool     projectMounted = FS::MountProjectFiles(projectOnly);
    FS::SetProjectRootDirectory({});

    REQUIRE(mounted);
    CHECK(files.ReadTextFile("project://Project.yaml") == "name: Loose\n");
    CHECK(files.ReadTextFile("assets://Scenes/Main.yaml") == "loose scene");
    CHECK(files.ResolvePhysical("assets://Scenes/Main.yaml"));
    CHECK(files.ReadTextFile("engine://Graphs/game.graph") == "graph"); // still the archive's
    CHECK(files.ReadTextFile("shaders://Fxaa.shader") == "fxaa");
    CHECK(files.GetMountPoints().size() == 2);

    REQUIRE(projectMounted);
    CHECK(projectOnly.ReadTextFile("project://Project.yaml") == "name: Loose\n");
}

TEST_CASE("Package archive - a package missing the shader folder fails to mount, with a log")
{
    TempDir               dir;
    const PackageOverride package(PackPackage(dir, false));
    FS::FileSystem        files;
    CHECK_FALSE(FS::MountEngineFiles(files));
}

TEST_CASE("Package archive - with none set, MountEngineFiles mounts the dev tree's folders")
{
    REQUIRE_FALSE(FS::GetPackageArchive());
    FS::FileSystem files;
    REQUIRE(FS::MountEngineFiles(files));
    CHECK(files.GetMountPoints().size() == 4);
    CHECK(files.Exists("engine://Engine.yaml"));
    CHECK(files.IsFile("shaders://Fxaa.shader"));
}
