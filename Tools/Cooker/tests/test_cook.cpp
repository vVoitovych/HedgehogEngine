#include "doctest/doctest/doctest.h"

#include "CookPlan.hpp"

#include "test_cook_fixture.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <initializer_list>
#include <iterator>
#include <share.h>
#include <string>
#include <vector>

using namespace CookTest;

TEST_CASE("Cooker - virtual paths map onto the package layout the engine mounts")
{
    CHECK(Cooker::ToPackagePath("assets://Models/a.obj") == std::filesystem::path("Assets/Models/a.obj"));
    CHECK(Cooker::ToPackagePath("engine://Project.yaml") == std::filesystem::path("Project.yaml"));
    CHECK(Cooker::ToPackagePath("project://Project.yaml") == std::filesystem::path("Project.yaml"));
    CHECK(Cooker::ToPackagePath("project://engine_settings.yaml") == std::filesystem::path("engine_settings.yaml"));
    CHECK_FALSE(Cooker::ToPackagePath("project://../escape.yaml"));
    CHECK_FALSE(Cooker::ToPackagePath("project://"));
    CHECK(Cooker::ToPackagePath("engine://HedgehogEngine/x/../y.graph") == std::filesystem::path("HedgehogEngine/y.graph"));
    CHECK_FALSE(Cooker::ToPackagePath("shaders://a.spv"));
    CHECK_FALSE(Cooker::ToPackagePath("D:/Graphs/a.graph"));
    CHECK_FALSE(Cooker::ToPackagePath("assets://../escape.png"));
    CHECK_FALSE(Cooker::ToPackagePath("engine://"));
}

TEST_CASE("Cooker - a fixture project cooks to its closure and nothing else; a second cook copies nothing")
{
    FixtureProject fixture;
    const Cooker::CookPlan plan = Cooker::BuildCookPlan(fixture.Project.Path());
    REQUIRE(plan.Errors.empty());

    const Cooker::CookResult first = Cooker::CookPackage(plan, fixture.Out.Path());
    REQUIRE(first.Errors.empty());
    CHECK(first.Copied == EXPECTED_PACKAGE.size() - 1); // the manifest is written, not copied
    CHECK(first.Unchanged == 0);
    CHECK(fixture.PackagedFiles() == EXPECTED_PACKAGE);

    const Cooker::CookResult second = Cooker::CookPackage(Cooker::BuildCookPlan(fixture.Project.Path()), fixture.Out.Path());
    REQUIRE(second.Errors.empty());
    CHECK(second.Copied == 0);
    CHECK(second.Unchanged == EXPECTED_PACKAGE.size() - 1);
    CHECK(second.Removed == 0);

    // A changed texture is copied again; a copy deleted from the package is restored.
    fixture.Project.WriteFile("Assets/Textures/crate.png", "crate, repainted");
    std::filesystem::remove(fixture.Out.Path() / "Assets/Models/crate.obj");
    const Cooker::CookResult third = Cooker::CookPackage(Cooker::BuildCookPlan(fixture.Project.Path()), fixture.Out.Path());
    CHECK(third.Copied == 2);
    CHECK(third.Unchanged == EXPECTED_PACKAGE.size() - 3);
    CHECK(fixture.PackagedFiles() == EXPECTED_PACKAGE);
}

TEST_CASE("Cooker - an asset the project stops referencing is removed from the package")
{
    FixtureProject fixture;
    REQUIRE(Cooker::CookPackage(Cooker::BuildCookPlan(fixture.Project.Path()), fixture.Out.Path()).Errors.empty());

    fixture.Project.WriteFile("Assets/Materials/Crate.material", "Type: 0\nBaseColor: \"\"\nTransparency: 1\n");
    const Cooker::CookResult result = Cooker::CookPackage(Cooker::BuildCookPlan(fixture.Project.Path()), fixture.Out.Path());
    REQUIRE(result.Errors.empty());
    CHECK(result.Removed == 1);
    CHECK(result.Copied == 1); // the material itself changed
    CHECK_FALSE(std::filesystem::exists(fixture.Out.Path() / "Assets/Textures/crate.png"));

    // An extra scene brings its closure in.
    const Cooker::CookPlan withOther = Cooker::BuildCookPlan(fixture.Project.Path(), { "assets://Scenes/Other.yaml" });
    REQUIRE(withOther.Errors.empty());
    CHECK(std::any_of(withOther.Files.begin(), withOther.Files.end(),
                      [](const Cooker::CookFile& file) { return file.VirtualPath == "assets://Scenes/Other.yaml"; }));
}

TEST_CASE("Cooker - a missing referenced asset fails the cook, naming the file that references it")
{
    FixtureProject fixture;
    fixture.Project.WriteFile("Assets/Materials/Crate.material", "Type: 0\nBaseColor: Textures/gone.png\nTransparency: 1\n");
    const Cooker::CookPlan plan = Cooker::BuildCookPlan(fixture.Project.Path());
    REQUIRE(plan.Errors.size() == 1);
    CHECK(plan.Errors[0] == "assets://Textures/gone.png (referenced by assets://Materials/Crate.material) does not exist.");

    const Cooker::CookResult result = Cooker::CookPackage(plan, fixture.Out.Path());
    CHECK(result.Errors == plan.Errors);
    CHECK(fixture.PackagedFiles().empty());

    // A required engine file is an error too, and so is a project without a startup scene.
    std::filesystem::remove(fixture.Project.Path() / "Content/Models/Default/sphere.obj");
    fixture.Project.WriteFile("Project.yaml", "name: Fixture\n");
    const Cooker::CookPlan broken = Cooker::BuildCookPlan(fixture.Project.Path());
    CHECK(std::count(broken.Errors.begin(), broken.Errors.end(), "The project 'Fixture' has no startup scene.") == 1);
    CHECK(std::count(broken.Errors.begin(), broken.Errors.end(), "engine://Content/Models/Default/sphere.obj does not exist.") == 1);

    std::filesystem::remove(fixture.Project.Path() / "Project.yaml");
    CHECK(Cooker::BuildCookPlan(fixture.Project.Path()).Errors.size() == 1);
}

TEST_CASE("Cooker - a shader is stale when its .spv is missing or older than its source")
{
    TempDir dir;
    const std::filesystem::path source = dir.WriteFile("Shaders/A.vert", "#version 450\nvoid main() {}\n");
    CHECK(Cooker::IsShaderStale(source));

    const std::filesystem::path spirv = dir.WriteFile("Shaders/A.vert.spv", "spirv");
    const auto                  now   = std::filesystem::last_write_time(source);
    std::filesystem::last_write_time(spirv, now + std::chrono::seconds(5));
    CHECK_FALSE(Cooker::IsShaderStale(source));
    std::filesystem::last_write_time(spirv, now - std::chrono::seconds(5));
    CHECK(Cooker::IsShaderStale(source));

    CHECK(Cooker::HashFile(source) == Cooker::HashFile(source));
    CHECK(Cooker::HashFile(source) != Cooker::HashFile(spirv));
    CHECK_FALSE(Cooker::HashFile(dir.Path() / "missing"));
}

namespace
{
    // The fixture with the engine's own files moved out to a separate engine folder.
    struct SplitFixture : FixtureProject
    {
        TempDir Engine;

        SplitFixture()
        {
            std::filesystem::remove_all(Project.Path() / "HedgehogEngine");
            std::filesystem::remove_all(Project.Path() / "Content");
            Engine.WriteFile("Engine.yaml", "name: HedgehogEngine\n");
            WriteEngineFiles(Engine);
        }
    };

    bool IsUnder(const std::filesystem::path& path, const std::filesystem::path& root)
    {
        const std::filesystem::path relative =
            std::filesystem::weakly_canonical(path).lexically_relative(std::filesystem::weakly_canonical(root));
        return !relative.empty() && *relative.begin() != "..";
    }

    // A scene whose one mesh names a file through project://, packaged at the package root.
    std::string SceneNaming(const std::string& path)
    {
        return "Scene name: Clash\nScene:\n  - Entity: 0\n    Name: Root\n    Parent: 0\n    Children:\n"
               "      - Entity: 1\n        Name: Thing\n        Parent: 0\n        MeshComponent:\n"
               "          MeshPath: " + path + "\n        Children: []\n";
    }
}

TEST_CASE("Cooker - a project outside the engine cooks with the engine's files from the engine folder")
{
    SplitFixture fixture;
    const Cooker::CookPlan plan = Cooker::BuildCookPlan(fixture.Project.Path(), {}, fixture.Engine.Path());
    REQUIRE(plan.Errors.empty());
    for (const Cooker::CookFile& file : plan.Files)
    {
        CAPTURE(file.VirtualPath);
        if (file.VirtualPath.starts_with("engine://"))
            CHECK(IsUnder(file.Source, fixture.Engine.Path()));
        else
            CHECK(IsUnder(file.Source, fixture.Project.Path()));
    }

    REQUIRE(Cooker::CookPackage(plan, fixture.Out.Path()).Errors.empty());
    std::vector<std::string> expected = EXPECTED_PACKAGE;
    expected.push_back("Engine.yaml"); // the engine's marker: the package is its own engine root
    std::sort(expected.begin(), expected.end());
    CHECK(fixture.PackagedFiles() == expected);

    // Without the engine folder, the project has no graphs or default content of its own.
    const Cooker::CookPlan alone = Cooker::BuildCookPlan(fixture.Project.Path());
    CHECK_FALSE(alone.Errors.empty());
}

TEST_CASE("Cooker - two different files for one package path fail the cook naming both; one file reached twice ships once")
{
    SplitFixture fixture;
    fixture.Project.WriteFile("Engine.yaml", "name: NotTheEngine\n"); // project://Engine.yaml, another file
    fixture.Project.WriteFile("Assets/Scenes/Clash.yaml", SceneNaming("project://Engine.yaml"));

    const Cooker::CookPlan plan =
        Cooker::BuildCookPlan(fixture.Project.Path(), { "assets://Scenes/Clash.yaml" }, fixture.Engine.Path());
    REQUIRE(plan.Errors.size() == 1);
    CHECK(plan.Errors[0] == "Engine.yaml is both engine://Engine.yaml and project://Engine.yaml, which are different files.");
    CHECK(Cooker::CookPackage(plan, fixture.Out.Path()).Errors == plan.Errors);
    CHECK(fixture.PackagedFiles().empty());

    // In one folder both names are the same file: packaged once, no error.
    FixtureProject together;
    together.Project.WriteFile("Engine.yaml", "name: HedgehogEngine\n");
    together.Project.WriteFile("Assets/Scenes/Clash.yaml", SceneNaming("project://Engine.yaml"));
    const Cooker::CookPlan same = Cooker::BuildCookPlan(together.Project.Path(), { "assets://Scenes/Clash.yaml" });
    REQUIRE(same.Errors.empty());
    CHECK(std::count_if(same.Files.begin(), same.Files.end(),
                        [](const Cooker::CookFile& file) { return file.Target == std::filesystem::path("Engine.yaml"); }) == 1);
}

TEST_CASE("Cooker - an asset renamed only in case stays in the package with its new bytes")
{
    FixtureProject fixture;
    REQUIRE(Cooker::CookPackage(Cooker::BuildCookPlan(fixture.Project.Path()), fixture.Out.Path()).Errors.empty());

    fixture.RenameCrateInCase("o crate, renamed\n");
    const Cooker::CookResult result = Cooker::CookPackage(Cooker::BuildCookPlan(fixture.Project.Path()), fixture.Out.Path());
    REQUIRE(result.Errors.empty());
    CHECK(result.Removed == 0);

    // The one file the cook just copied, under its new spelling.
    const std::vector<std::string> files = fixture.PackagedFiles();
    CHECK(std::count(files.begin(), files.end(), "Assets/Models/Crate.obj") == 1);
    CHECK(std::count(files.begin(), files.end(), "Assets/Models/crate.obj") == 0);
    CHECK(files.size() == EXPECTED_PACKAGE.size());
    std::ifstream model(fixture.Out.Path() / "Assets/Models/Crate.obj", std::ios::binary);
    REQUIRE(model);
    CHECK(std::string(std::istreambuf_iterator<char>(model), {}) == "o crate, renamed\n");

    std::ifstream     manifestFile(fixture.Out.Path() / Cooker::MANIFEST_FILE_NAME, std::ios::binary);
    const std::string manifest(std::istreambuf_iterator<char>(manifestFile), {});
    CHECK(manifest.find("Assets/Models/Crate.obj") != std::string::npos);
    CHECK(manifest.find("Assets/Models/crate.obj") == std::string::npos);
}

namespace
{
    Cooker::CookPlan PlanOf(const TempDir& source, std::initializer_list<const char*> names)
    {
        Cooker::CookPlan plan;
        for (const char* name : names)
        {
            plan.Files.push_back({ std::string("assets://") + name, source.Path() / name, name });
        }
        return plan;
    }

    std::string ReadText(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
}

TEST_CASE("Cooker - a cook with a failed copy removes nothing, and its manifest keeps what stayed")
{
    TempDir source;
    TempDir out;
    for (const char* name : { "a.txt", "b.txt", "c.txt" })
    {
        source.WriteFile(name, name);
    }
    REQUIRE(Cooker::CookPackage(PlanOf(source, { "a.txt", "b.txt" }), out.Path()).Errors.empty());

    // b.txt is dropped and c.txt added, but a folder holds c.txt's name.
    std::filesystem::create_directories(out.Path() / "c.txt" / "x");
    const Cooker::CookResult failed = Cooker::CookPackage(PlanOf(source, { "a.txt", "c.txt" }), out.Path());
    CHECK_FALSE(failed.Errors.empty());
    CHECK(failed.Removed == 0);
    CHECK(std::filesystem::exists(out.Path() / "b.txt"));
    CHECK(ReadText(out.Path() / Cooker::MANIFEST_FILE_NAME).find("b.txt") != std::string::npos);

    // With nothing in the way, the next cook removes it.
    std::filesystem::remove_all(out.Path() / "c.txt");
    const Cooker::CookResult again = Cooker::CookPackage(PlanOf(source, { "a.txt", "c.txt" }), out.Path());
    REQUIRE(again.Errors.empty());
    CHECK(again.Removed == 1);
    CHECK_FALSE(std::filesystem::exists(out.Path() / "b.txt"));
}

TEST_CASE("Cooker - RemoveStale off copies and keeps stale entries for the next cook; Unmanaged is never touched")
{
    TempDir source;
    TempDir out;
    for (const char* name : { "a.txt", "b.txt", "Game.exe" })
    {
        source.WriteFile(name, name);
    }
    REQUIRE(Cooker::CookPackage(PlanOf(source, { "a.txt", "b.txt", "Game.exe" }), out.Path()).Errors.empty());
    out.WriteFile("Game.exe", "the packager's own");

    Cooker::CookOptions deferred;
    deferred.RemoveStale = false;
    deferred.Unmanaged   = { "Game.exe" };
    const Cooker::CookResult copied = Cooker::CookPackage(PlanOf(source, { "a.txt" }), out.Path(), deferred);
    REQUIRE(copied.Errors.empty());
    CHECK(copied.Removed == 0);
    CHECK(std::filesystem::exists(out.Path() / "b.txt"));
    CHECK(ReadText(out.Path() / Cooker::MANIFEST_FILE_NAME).find("Game.exe") == std::string::npos);

    Cooker::CookOptions removing;
    removing.Unmanaged             = { "Game.exe" };
    const Cooker::CookResult swept = Cooker::CookPackage(PlanOf(source, { "a.txt" }), out.Path(), removing);
    REQUIRE(swept.Errors.empty());
    CHECK(swept.Removed == 1);
    CHECK_FALSE(std::filesystem::exists(out.Path() / "b.txt"));
    CHECK(ReadText(out.Path() / "Game.exe") == "the packager's own");
}

TEST_CASE("Cooker - a stale file that cannot be removed stays listed, and the next cook removes it")
{
    TempDir source;
    TempDir out;
    for (const char* name : { "a.txt", "b.txt" })
    {
        source.WriteFile(name, name);
    }
    REQUIRE(Cooker::CookPackage(PlanOf(source, { "a.txt", "b.txt" }), out.Path()).Errors.empty());

    {
        std::ifstream held((out.Path() / "b.txt").wstring().c_str(), std::ios::binary, _SH_DENYRW);
        REQUIRE(held.is_open());
        const Cooker::CookResult kept = Cooker::CookPackage(PlanOf(source, { "a.txt" }), out.Path());
        CHECK(kept.Removed == 0);
        CHECK(ReadText(out.Path() / Cooker::MANIFEST_FILE_NAME).find("b.txt") != std::string::npos);
    }
    const Cooker::CookResult again = Cooker::CookPackage(PlanOf(source, { "a.txt" }), out.Path());
    REQUIRE(again.Errors.empty());
    CHECK(again.Removed == 1);
    CHECK_FALSE(std::filesystem::exists(out.Path() / "b.txt"));
}
