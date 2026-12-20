#include "doctest/doctest/doctest.h"

#include "CookPlan.hpp"
#include "Package.hpp"

#include "test_cook_fixture.hpp"

#include "FileSystem/api/PackArchive.hpp"
#include "FileSystem/api/PathUtils.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace CookTest;

namespace
{
    // The fixture project as its own engine (licences beside it), and a
    // binaries folder holding what a build leaves there: the game's files and much it must not ship.
    struct PackageFixture : FixtureProject
    {
        TempDir Binaries;

        PackageFixture()
        {
            for (const char* licence : Cooker::LICENCE_FILES)
                Project.WriteFile(licence, std::string("text of ") + licence);
            for (const char* file : Cooker::GAME_RUNTIME_FILES)
                Binaries.WriteFile(file, std::string("binary ") + file);
            for (const char* other : { "Editor.exe", "Cooker.exe", "CookerTest.exe", "Game.pdb", "Game.ilk",
                                       "HedgehogEngine.lib", "imgui.dll", "DialogueWindows.dll", "Unused.dll" })
                Binaries.WriteFile(other, "not shipped");
        }

        // Its images are placeholder text, so nothing is compressed (test_package_textures.cpp is). Loose,
        // so a test can read the package file by file; Packed() asks for the archive, the default.
        Cooker::PackageDesc Desc() const
        {
            Cooker::PackageDesc desc{ Project.Path(), Project.Path(), Out.Path(), Binaries.Path(), {}, {} };
            desc.CompressTextures = false;
            desc.Pack             = false;
            return desc;
        }
    };

    std::vector<std::string> ExpectedPackage()
    {
        std::vector<std::string> expected = EXPECTED_PACKAGE;
        expected.insert(expected.end(), Cooker::GAME_RUNTIME_FILES.begin(), Cooker::GAME_RUNTIME_FILES.end());
        expected.insert(expected.end(), Cooker::LICENCE_FILES.begin(), Cooker::LICENCE_FILES.end());
        std::sort(expected.begin(), expected.end());
        return expected;
    }
}

TEST_CASE("Package - exactly the closure, Game.exe, the runtime DLLs and the licences")
{
    PackageFixture fixture;
    const Cooker::PackageResult result = Cooker::PackageGame(fixture.Desc());
    REQUIRE(result.Errors.empty());
    CHECK(fixture.PackagedFiles() == ExpectedPackage());
    CHECK(result.Files == ExpectedPackage().size() - 1); // the manifest is written, not packaged
    CHECK(result.Copied == result.Files);

    // A second package copies nothing.
    const Cooker::PackageResult again = Cooker::PackageGame(fixture.Desc());
    REQUIRE(again.Errors.empty());
    CHECK(again.Copied == 0);
    CHECK(again.Unchanged == result.Files);

    // A rebuilt runtime DLL is copied again.
    fixture.Binaries.WriteFile("HedgehogEngine.dll", "rebuilt");
    CHECK(Cooker::PackageGame(fixture.Desc()).Copied == 1);
}

TEST_CASE("Package - a missing runtime file or licence fails naming it, copying nothing")
{
    PackageFixture fixture;
    std::filesystem::remove(fixture.Binaries.Path() / "HedgehogAudio.dll");
    std::filesystem::remove(fixture.Project.Path() / "THIRD_PARTY_NOTICES.md");

    const Cooker::PackageResult result = Cooker::PackageGame(fixture.Desc());
    REQUIRE(result.Errors.size() == 2);
    CHECK(result.Errors[0] ==
          "The runtime file " + (fixture.Binaries.Path() / "HedgehogAudio.dll").string() + " does not exist.");
    CHECK(result.Errors[1] ==
          "The licence file " + (fixture.Project.Path() / "THIRD_PARTY_NOTICES.md").string() + " does not exist.");
    CHECK(fixture.PackagedFiles().empty());
}

TEST_CASE("Package - the navigation DLL ships, and a package without it fails naming it")
{
    PackageFixture fixture;
    REQUIRE(Cooker::PackageGame(fixture.Desc()).Errors.empty());
    const std::vector<std::string> files = fixture.PackagedFiles();
    CHECK(std::find(files.begin(), files.end(), "HedgehogNavigation.dll") != files.end());

    PackageFixture missing;
    std::filesystem::remove(missing.Binaries.Path() / "HedgehogNavigation.dll");
    const Cooker::PackageResult result = Cooker::PackageGame(missing.Desc());
    REQUIRE(result.Errors.size() == 1);
    CHECK(result.Errors[0] ==
          "The runtime file " + (missing.Binaries.Path() / "HedgehogNavigation.dll").string() + " does not exist.");
}

TEST_CASE("Package - a forbidden file in the package fails it, naming the file")
{
    PackageFixture fixture;
    fixture.Out.WriteFile("Tools/Editor.pdb", "left over");

    const Cooker::PackageResult result = Cooker::PackageGame(fixture.Desc());
    REQUIRE(result.Errors.size() == 1);
    CHECK(result.Errors[0].starts_with("The package must not contain "));
    CHECK(result.Errors[0].ends_with("Editor.pdb."));
}

TEST_CASE("Package - FindForbiddenPackageFiles finds editor, test, debug, ImGui and shader source files")
{
    TempDir out;
    for (const char* allowed : { "Game.exe", "HedgehogEngine.dll", "Assets/Scenes/a.yaml", "HedgehogEngine/x/Base.vert.spv" })
        out.WriteFile(allowed, "");
    for (const char* forbidden : { "Editor.exe", "cooker.EXE", "SpinnerTest.exe", "Game.pdb", "Game.ilk", "ECS.lib",
                                   "DialogueWindows.dll", "imgui.ini", "Shaders/Base.vert", "Shaders/Base.frag",
                                   "Shaders/Fill.comp", "Shaders/Common.glsl" })
        out.WriteFile(forbidden, "");

    const std::vector<std::filesystem::path> found = Cooker::FindForbiddenPackageFiles(out.Path());
    CHECK(found.size() == 12);
    for (const std::filesystem::path& file : found)
        CHECK(file.filename() != "Game.exe");
}

TEST_CASE("Package - AllScenes ships every scene of Assets/Scenes beside the startup scene")
{
    PackageFixture fixture;
    CHECK(Cooker::ListProjectScenes(fixture.Project.Path()) ==
          std::vector<std::string>{ "assets://Scenes/Level.yaml", "assets://Scenes/Other.yaml" });

    Cooker::PackageDesc desc = fixture.Desc();
    desc.AllScenes           = true;
    const Cooker::PackageResult result = Cooker::PackageGame(desc);
    REQUIRE(result.Errors.empty());
    std::vector<std::string> expected = ExpectedPackage();
    expected.push_back("Assets/Scenes/Other.yaml");
    std::sort(expected.begin(), expected.end());
    CHECK(fixture.PackagedFiles() == expected);

    // Without it, a scene nothing references stays out.
    CHECK(Cooker::PackageGame(fixture.Desc()).Removed == 1);
    CHECK_FALSE(std::filesystem::exists(fixture.Out.Path() / "Assets" / "Scenes" / "Other.yaml"));
}

namespace
{
    std::string ReadBytes(const std::filesystem::path& path)
    {
        std::ifstream in(path, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }

    bool IsRootFile(const std::string& name)
    {
        const auto isNamed = [&](const auto& names)
        { return std::find(names.begin(), names.end(), name) != names.end(); };
        return isNamed(Cooker::GAME_RUNTIME_FILES) || isNamed(Cooker::LICENCE_FILES) ||
               name == Cooker::MANIFEST_FILE_NAME;
    }

    // What Out holds once packed: the runtime files, the licences, the archive and the manifest.
    std::vector<std::string> ExpectedPackedPackage()
    {
        std::vector<std::string> expected = { FS::PACKAGE_ARCHIVE_NAME, Cooker::MANIFEST_FILE_NAME };
        expected.insert(expected.end(), Cooker::GAME_RUNTIME_FILES.begin(), Cooker::GAME_RUNTIME_FILES.end());
        expected.insert(expected.end(), Cooker::LICENCE_FILES.begin(), Cooker::LICENCE_FILES.end());
        std::sort(expected.begin(), expected.end());
        return expected;
    }

    Cooker::PackageDesc Packed(Cooker::PackageDesc desc)
    {
        desc.Pack = true;
        return desc;
    }
}

TEST_CASE("Package - packed over a loose package, every content file is in Game.hpak with equal bytes")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    fixture.Out.WriteFile("Assets/Notes/readme.txt", "the player's own file, which no cook wrote");

    // A loose package first: its content is what the archive must hold.
    REQUIRE(Cooker::PackageGame(fixture.Desc()).Errors.empty());
    std::vector<std::pair<std::string, std::string>> content;
    for (const std::string& file : fixture.PackagedFiles())
        if (!IsRootFile(file) && file != "Assets/Notes/readme.txt")
            content.emplace_back(file, ReadBytes(fixture.Out.Path() / file));
    REQUIRE(content.size() == EXPECTED_PACKAGE.size() - 1); // the manifest

    // Packed over it: the loose content goes, a file no cook wrote stays and fails the package.
    const Cooker::PackageResult packed = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(packed.Errors.size() == 1);
    CHECK(packed.Errors[0].find("readme.txt") != std::string::npos);
    CHECK(ReadBytes(fixture.Out.Path() / "Assets/Notes/readme.txt") == "the player's own file, which no cook wrote");
    std::filesystem::remove_all(fixture.Out.Path() / "Assets");

    const Cooker::PackageResult again = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(again.Errors.empty());
    CHECK(fixture.PackagedFiles() == ExpectedPackedPackage());

    const auto archive = FS::PackArchive::Open(fixture.Out.Path() / FS::PACKAGE_ARCHIVE_NAME);
    REQUIRE(archive != nullptr);
    CHECK(archive->List().size() == content.size());
    for (const auto& [file, bytes] : content)
    {
        CAPTURE(file);
        const auto read = archive->Read(file);
        REQUIRE(read.has_value());
        CHECK(std::string(reinterpret_cast<const char*>(read->data()), read->size()) == bytes);
    }
}

TEST_CASE("Package - a repack with nothing changed leaves Game.hpak alone; one changed file rewrites it")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    const auto           archivePath = fixture.Out.Path() / FS::PACKAGE_ARCHIVE_NAME;

    const Cooker::PackageResult first = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(first.Errors.empty());
    CHECK(first.ArchiveWritten);
    CHECK(fixture.PackagedFiles() == ExpectedPackedPackage());
    const auto writtenAt = std::filesystem::last_write_time(archivePath);
    const auto bytes     = ReadBytes(archivePath);

    const Cooker::PackageResult same = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(same.Errors.empty());
    CHECK_FALSE(same.ArchiveWritten);
    CHECK(same.Copied == 0);
    CHECK(std::filesystem::last_write_time(archivePath) == writtenAt);

    fixture.Project.WriteFile("Assets/Models/crate.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    const Cooker::PackageResult changed = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(changed.Errors.empty());
    CHECK(changed.ArchiveWritten);
    CHECK(changed.Copied == 1);
    CHECK(ReadBytes(archivePath) != bytes);
    const auto archive = FS::PackArchive::Open(archivePath);
    REQUIRE(archive != nullptr);
    const auto model = archive->Read("Assets/Models/crate.obj");
    REQUIRE(model.has_value());
    CHECK(std::string(reinterpret_cast<const char*>(model->data()), model->size()) ==
          "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
}

TEST_CASE("Package - a loose package over a packed one removes Game.hpak")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());

    const Cooker::PackageResult loose = Cooker::PackageGame(fixture.Desc());
    REQUIRE(loose.Errors.empty());
    CHECK(fixture.PackagedFiles() == ExpectedPackage());
}

TEST_CASE("Package - the staging folder is named after the package folder, never inside it")
{
    const std::filesystem::path expected = std::filesystem::absolute("Build/Game.cook").lexically_normal();
    CHECK(Cooker::PackageStagingDir("Build/Game") == expected);
    CHECK(Cooker::PackageStagingDir("Build/Game/") == expected);
    CHECK(Cooker::PackageStagingDir("Build/Game/.") == expected);
    CHECK(Cooker::PackageStagingDir("C:\\").empty());
}

TEST_CASE("Package - packed, a plan error fails naming it and touches nothing")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(fixture.Desc()).Errors.empty());
    const std::vector<std::string> loose = fixture.PackagedFiles();
    std::filesystem::remove(fixture.Binaries.Path() / "HedgehogPhysics.dll");

    const Cooker::PackageResult result = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(result.Errors.size() == 1);
    CHECK(result.Errors[0].find("HedgehogPhysics.dll") != std::string::npos);
    CHECK(fixture.PackagedFiles() == loose);
    CHECK_FALSE(std::filesystem::exists(staging.Folder));
}

TEST_CASE("Package - a failed archive write keeps the loose package, and the next pack writes the archive")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(fixture.Desc()).Errors.empty());
    const std::vector<std::string> loose = fixture.PackagedFiles();

    // The writer's temporary file cannot be made while a folder holds its name.
    const std::filesystem::path blocker = fixture.Out.Path() / (std::string(FS::PACKAGE_ARCHIVE_NAME) + ".tmp");
    std::filesystem::create_directories(blocker / "x");
    const Cooker::PackageResult failed = Cooker::PackageGame(Packed(fixture.Desc()));
    CHECK_FALSE(failed.Errors.empty());
    CHECK_FALSE(failed.ArchiveWritten);
    CHECK(fixture.PackagedFiles() == loose); // the game still plays loose

    // Nothing changed in the staging cook since, yet the archive is written.
    std::filesystem::remove_all(blocker);
    const Cooker::PackageResult again = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(again.Errors.empty());
    CHECK(again.ArchiveWritten);
    CHECK(fixture.PackagedFiles() == ExpectedPackedPackage());
}

TEST_CASE("Package - a replaced Game.hpak is written again")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    const std::string bytes = ReadBytes(fixture.Out.Path() / FS::PACKAGE_ARCHIVE_NAME);

    fixture.Out.WriteFile(FS::PACKAGE_ARCHIVE_NAME, "truncated");
    const Cooker::PackageResult again = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(again.Errors.empty());
    CHECK(again.ArchiveWritten);
    CHECK(ReadBytes(fixture.Out.Path() / FS::PACKAGE_ARCHIVE_NAME) == bytes);
}

TEST_CASE("Package - a failed loose package over a packed one keeps Game.hpak")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    std::filesystem::remove(fixture.Project.Path() / "LICENSE.txt");

    CHECK_FALSE(Cooker::PackageGame(fixture.Desc()).Errors.empty());
    CHECK(fixture.PackagedFiles() == ExpectedPackedPackage());
}

TEST_CASE("Package - packing removes only the folders the loose content emptied, and allows Game.exe's Logs")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(fixture.Desc()).Errors.empty());
    std::filesystem::create_directories(fixture.Out.Path() / "Screenshots");
    fixture.Out.WriteFile("Logs/Game_2026-12-20_10-00-00.txt", "a crashed run");

    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    CHECK(std::filesystem::is_directory(fixture.Out.Path() / "Screenshots"));
    CHECK_FALSE(std::filesystem::exists(fixture.Out.Path() / "Assets"));
    CHECK_FALSE(std::filesystem::exists(fixture.Out.Path() / "Content"));
    CHECK(std::filesystem::exists(fixture.Out.Path() / "Logs/Game_2026-12-20_10-00-00.txt"));
}

TEST_CASE("Package - a loose package fails while the old Game.hpak is open, naming it")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    {
        const auto running = FS::PackArchive::Open(fixture.Out.Path() / FS::PACKAGE_ARCHIVE_NAME); // a running game
        REQUIRE(running != nullptr);
        const Cooker::PackageResult loose = Cooker::PackageGame(fixture.Desc());
        REQUIRE(loose.Errors.size() == 1);
        CHECK(loose.Errors[0].find("Game.hpak cannot be removed") != std::string::npos);
    }
    REQUIRE(Cooker::PackageGame(fixture.Desc()).Errors.empty());
    CHECK(fixture.PackagedFiles() == ExpectedPackage());
}

TEST_CASE("Package - packing is the default")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    CHECK(Cooker::PackageDesc{}.Pack);

    Cooker::PackageDesc desc{ fixture.Project.Path(), fixture.Project.Path(), fixture.Out.Path(),
                              fixture.Binaries.Path(), {}, {} };
    desc.CompressTextures = false;
    REQUIRE(Cooker::PackageGame(desc).Errors.empty());
    CHECK(fixture.PackagedFiles() == ExpectedPackedPackage());
}

TEST_CASE("Package - an asset renamed only in case is packed with its new bytes in one run")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());

    fixture.RenameCrateInCase("o crate, renamed\n");
    const Cooker::PackageResult renamed = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(renamed.Errors.empty());
    CHECK(renamed.ArchiveWritten);
    CHECK(fixture.PackagedFiles() == ExpectedPackedPackage());

    const auto archive = FS::PackArchive::Open(fixture.Out.Path() / FS::PACKAGE_ARCHIVE_NAME);
    REQUIRE(archive != nullptr);
    const auto model = archive->Read("Assets/Models/Crate.obj");
    REQUIRE(model.has_value());
    CHECK(std::string(reinterpret_cast<const char*>(model->data()), model->size()) == "o crate, renamed\n");
}
