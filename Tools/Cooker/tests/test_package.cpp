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
#include <share.h>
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
            WriteGameExecutable(Binaries.Path());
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

    const auto archive = OpenPackedArchive(fixture.Out.Path());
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
    const auto archive = OpenPackedArchive(fixture.Out.Path());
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

    // The writer's temporary file (beside Game.hpak.new) cannot be made while a folder holds its name.
    const std::filesystem::path blocker = fixture.Out.Path() / (std::string(FS::PACKAGE_ARCHIVE_NAME) + ".new.tmp");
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

TEST_CASE("Package - a replaced Game.hpak or Game.exe makes both again")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());

    fixture.Out.WriteFile(FS::PACKAGE_ARCHIVE_NAME, "truncated");
    const Cooker::PackageResult archive = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(archive.Errors.empty());
    CHECK(archive.ArchiveWritten);
    CHECK(OpenPackedArchive(fixture.Out.Path()) != nullptr);

    // The plain Game.exe put back, as a copy by hand would: it carries no keys.
    std::filesystem::copy_file(fixture.Binaries.Path() / "Game.exe", fixture.Out.Path() / "Game.exe",
                               std::filesystem::copy_options::overwrite_existing);
    const Cooker::PackageResult exe = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(exe.Errors.empty());
    CHECK(exe.ArchiveWritten);
    CHECK(OpenPackedArchive(fixture.Out.Path()) != nullptr);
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
        const auto running = OpenPackedArchive(fixture.Out.Path()); // a running game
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

    const auto archive = OpenPackedArchive(fixture.Out.Path());
    REQUIRE(archive != nullptr);
    const auto model = archive->Read("Assets/Models/Crate.obj");
    REQUIRE(model.has_value());
    CHECK(std::string(reinterpret_cast<const char*>(model->data()), model->size()) == "o crate, renamed\n");
}

namespace
{
    // The package's Game.exe and Game.hpak, for comparing a package before and after a pack.
    std::string GameFiles(const PackageFixture& fixture)
    {
        return ReadBytes(fixture.Out.Path() / "Game.exe") + "|" +
               ReadBytes(fixture.Out.Path() / FS::PACKAGE_ARCHIVE_NAME);
    }

    void WriteBytes(const std::filesystem::path& path, const std::string& bytes)
    {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    }

    // The marker a swap over an earlier packed package writes before it moves anything.
    constexpr const char* SWAP_MARKER_BOTH_EXISTED = "Game.hpak 1\nGame.exe 1\nend\n";

    bool HasNoSwapLeftovers(const PackageFixture& fixture)
    {
        for (const char* name : { "Game.exe.new", "Game.exe.old", "Game.hpak.new", "Game.hpak.old" })
        {
            if (std::filesystem::exists(fixture.Out.Path() / name))
            {
                return false;
            }
        }
        return !std::filesystem::exists(Cooker::PackageStagingDir(fixture.Out.Path()) / "swap.pending");
    }

    // Maps an executable as an image while it lives, as Windows does a running one: it can be renamed,
    // not removed.
    class MappedImage
    {
    public:
        explicit MappedImage(const std::filesystem::path& path)
            : m_Module(LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_AS_IMAGE_RESOURCE))
        {
        }
        ~MappedImage() { Release(); }
        MappedImage(const MappedImage&)            = delete;
        MappedImage& operator=(const MappedImage&) = delete;

        bool IsMapped() const { return m_Module != nullptr; }
        void Release()
        {
            if (m_Module != nullptr)
            {
                FreeLibrary(m_Module);
                m_Module = nullptr;
            }
        }

    private:
        HMODULE m_Module = nullptr;
    };
}

TEST_CASE("Package - packed, the keys are in the package's Game.exe only, and the binaries' is not modified")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    const std::string    binariesExe = ReadBytes(fixture.Binaries.Path() / "Game.exe");

    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    CHECK(ReadBytes(fixture.Binaries.Path() / "Game.exe") == binariesExe);
    CHECK_FALSE(Cooker::ReadEmbeddedKeys(fixture.Binaries.Path() / "Game.exe"));
    REQUIRE(Cooker::ReadEmbeddedKeys(fixture.Out.Path() / "Game.exe"));
    CHECK(FS::PackArchive::Open(fixture.Out.Path() / FS::PACKAGE_ARCHIVE_NAME) == nullptr); // not plain
    CHECK(OpenPackedArchive(fixture.Out.Path()) != nullptr);
    CHECK(HasNoSwapLeftovers(fixture));
    CHECK(fixture.PackagedFiles() == ExpectedPackedPackage());

    // Loose again: the plain Game.exe comes back.
    REQUIRE(Cooker::PackageGame(fixture.Desc()).Errors.empty());
    CHECK(ReadBytes(fixture.Out.Path() / "Game.exe") == binariesExe);
}

TEST_CASE("Package - no key is in the staging folder, the manifests or any package file but Game.exe")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    const std::optional<FS::PackKeys> keys = Cooker::ReadEmbeddedKeys(fixture.Out.Path() / "Game.exe");
    REQUIRE(keys);
    const std::string key(reinterpret_cast<const char*>(keys->Encryption.data()), keys->Encryption.size());

    size_t checked = 0;
    for (const std::filesystem::path& root : { staging.Folder, fixture.Out.Path() })
    {
        for (const auto& entry : std::filesystem::recursive_directory_iterator(root))
        {
            if (!entry.is_regular_file() || entry.path() == fixture.Out.Path() / "Game.exe")
            {
                continue;
            }
            CAPTURE(entry.path().string());
            CHECK(ReadBytes(entry.path()).find(key) == std::string::npos);
            ++checked;
        }
    }
    CHECK(checked > EXPECTED_PACKAGE.size()); // the staging cook, its stamp and the package's files
    CHECK(ReadBytes(fixture.Out.Path() / "Game.exe").find(key) != std::string::npos);
}

TEST_CASE("Package - a changed byte in Game.hpak's table stops it opening; in its data, fails that file's read")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    const std::filesystem::path path  = fixture.Out.Path() / FS::PACKAGE_ARCHIVE_NAME;
    const std::string           bytes = ReadBytes(path);
    FS::PackEntry               first; // the entry whose data is first in the file
    {
        const auto archive = OpenPackedArchive(fixture.Out.Path());
        REQUIRE(archive != nullptr);
        const std::vector<FS::PackEntry> entries = archive->List();
        REQUIRE_FALSE(entries.empty());
        first = *std::min_element(entries.begin(), entries.end(),
                                  [](const auto& a, const auto& b) { return a.Offset < b.Offset; });
        REQUIRE(first.Size > 0);
    }

    uint64_t tableOffset = 0; // the header's u64 at byte 16, little-endian
    for (int i = 7; i >= 0; --i)
    {
        tableOffset = (tableOffset << 8) | static_cast<unsigned char>(bytes[16 + i]);
    }
    REQUIRE(tableOffset > FS::PACK_HEADER_SIZE);
    REQUIRE(tableOffset < bytes.size());

    std::string table = bytes;
    table[tableOffset + 8] ^= 0x01;
    WriteBytes(path, table);
    CHECK(OpenPackedArchive(fixture.Out.Path()) == nullptr);

    std::string data = bytes;
    data[first.Offset] ^= 0x01;
    WriteBytes(path, data);
    const auto archive = OpenPackedArchive(fixture.Out.Path());
    REQUIRE(archive != nullptr);
    CHECK_FALSE(archive->Read(first.Path).has_value());
}

TEST_CASE("Package - each pack makes new keys; a rebuilt Game.exe makes both again, an unchanged one neither")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    const std::string first = GameFiles(fixture);
    const auto        keys  = Cooker::ReadEmbeddedKeys(fixture.Out.Path() / "Game.exe");
    REQUIRE(keys);

    const Cooker::PackageResult same = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(same.Errors.empty());
    CHECK_FALSE(same.ArchiveWritten);
    CHECK(GameFiles(fixture) == first);

    // A byte of the DOS stub's message changed: still an image, as a rebuild would leave it.
    std::string exe = ReadBytes(fixture.Binaries.Path() / "Game.exe");
    exe[0x50] ^= 0x01;
    WriteBytes(fixture.Binaries.Path() / "Game.exe", exe);
    const Cooker::PackageResult rebuilt = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(rebuilt.Errors.empty());
    CHECK(rebuilt.ArchiveWritten);
    const auto again = Cooker::ReadEmbeddedKeys(fixture.Out.Path() / "Game.exe");
    REQUIRE(again);
    CHECK(again->Encryption != keys->Encryption);
    CHECK(again->Verification != keys->Verification);
    CHECK(OpenPackedArchive(fixture.Out.Path()) != nullptr);
}

TEST_CASE("Package - an archive from an earlier pack, as big as the current one, is made again")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    const std::string earlier = ReadBytes(fixture.Out.Path() / FS::PACKAGE_ARCHIVE_NAME);

    // New keys for the same content: a rebuilt Game.exe.
    std::string exe = ReadBytes(fixture.Binaries.Path() / "Game.exe");
    exe[0x50] ^= 0x01;
    WriteBytes(fixture.Binaries.Path() / "Game.exe", exe);
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    REQUIRE(ReadBytes(fixture.Out.Path() / FS::PACKAGE_ARCHIVE_NAME).size() == earlier.size());

    WriteBytes(fixture.Out.Path() / FS::PACKAGE_ARCHIVE_NAME, earlier); // restored from a backup
    REQUIRE(OpenPackedArchive(fixture.Out.Path()) == nullptr);
    const Cooker::PackageResult again = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(again.Errors.empty());
    CHECK(again.ArchiveWritten);
    CHECK(OpenPackedArchive(fixture.Out.Path()) != nullptr);
}

TEST_CASE("Package - a pack that fails to make or swap in the pair keeps the previous packed package")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    const std::string before = GameFiles(fixture);
    fixture.Project.WriteFile("Assets/Models/crate.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");

    SUBCASE("the keyed copy cannot be written")
    {
        const std::filesystem::path blocker = fixture.Out.Path() / "Game.exe.new" / "x";
        std::filesystem::create_directories(blocker);
        const Cooker::PackageResult failed = Cooker::PackageGame(Packed(fixture.Desc()));
        CHECK_FALSE(failed.Errors.empty());
        CHECK_FALSE(failed.ArchiveWritten);
        std::filesystem::remove_all(blocker.parent_path());
    }
    SUBCASE("the game is running: its Game.hpak is open")
    {
        const auto held = OpenPackedArchive(fixture.Out.Path());
        REQUIRE(held != nullptr);
        const Cooker::PackageResult failed = Cooker::PackageGame(Packed(fixture.Desc()));
        REQUIRE(failed.Errors.size() == 1);
        CHECK(failed.Errors[0].find(FS::PACKAGE_ARCHIVE_NAME) != std::string::npos);
        CHECK_FALSE(failed.ArchiveWritten);
    }
    SUBCASE("another program holds Game.exe, so the archive already swapped in goes back")
    {
        std::ifstream held(fixture.Out.Path() / "Game.exe", std::ios::binary); // no FILE_SHARE_DELETE
        REQUIRE(held.is_open());
        const Cooker::PackageResult failed = Cooker::PackageGame(Packed(fixture.Desc()));
        REQUIRE(failed.Errors.size() == 1);
        CHECK(failed.Errors[0].find("Game.exe") != std::string::npos);
        CHECK_FALSE(failed.ArchiveWritten);
    }
    CHECK(GameFiles(fixture) == before);
    CHECK(HasNoSwapLeftovers(fixture));
    CHECK(OpenPackedArchive(fixture.Out.Path()) != nullptr);

    // And the next pack, with nothing in the way, makes both.
    const Cooker::PackageResult again = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(again.Errors.empty());
    CHECK(again.ArchiveWritten);
    CHECK(GameFiles(fixture) != before);
}

TEST_CASE("Package - packed over a loose package, a failed runtime copy keeps the loose content and no archive")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(fixture.Desc()).Errors.empty());
    const std::vector<std::string> loose = fixture.PackagedFiles();

    // A changed DLL whose package copy cannot be overwritten, as when the loose game has it loaded.
    fixture.Binaries.WriteFile("HedgehogEngine.dll", "binary HedgehogEngine.dll, rebuilt");
    std::ifstream locked((fixture.Out.Path() / "HedgehogEngine.dll").wstring().c_str(), std::ios::binary, _SH_DENYRW);
    REQUIRE(locked.is_open());
    const Cooker::PackageResult failed = Cooker::PackageGame(Packed(fixture.Desc()));
    locked.close();
    REQUIRE_FALSE(failed.Errors.empty());
    CHECK(failed.Errors[0].find("HedgehogEngine.dll") != std::string::npos);
    CHECK_FALSE(failed.ArchiveWritten);
    CHECK(fixture.PackagedFiles() == loose); // every content file still there, and no Game.hpak
    CHECK(HasNoSwapLeftovers(fixture));

    const Cooker::PackageResult again = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(again.Errors.empty());
    CHECK(fixture.PackagedFiles() == ExpectedPackedPackage());
}

TEST_CASE("Package - an interrupted swap is undone whole by the next run, even one that fails")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    const std::string           before  = GameFiles(fixture);
    const std::filesystem::path out     = fixture.Out.Path();
    const std::filesystem::path pending = staging.Folder / "swap.pending";

    SUBCASE("stopped after the archive went in, before Game.exe")
    {
        std::filesystem::rename(out / "Game.hpak", out / "Game.hpak.old");
        fixture.Out.WriteFile("Game.hpak", "the new archive");
        std::filesystem::rename(out / "Game.exe", out / "Game.exe.old");
        fixture.Out.WriteFile("Game.exe.new", "the new Game.exe");
    }
    SUBCASE("stopped before Game.exe was moved aside")
    {
        std::filesystem::rename(out / "Game.hpak", out / "Game.hpak.old");
        fixture.Out.WriteFile("Game.hpak", "the new archive");
        fixture.Out.WriteFile("Game.exe.new", "the new Game.exe");
    }
    SUBCASE("stopped before anything moved")
    {
        fixture.Out.WriteFile("Game.hpak.new", "the new archive");
        fixture.Out.WriteFile("Game.exe.new", "the new Game.exe");
    }
    SUBCASE("stopped after both went in, before the marker was removed")
    {
        std::filesystem::rename(out / "Game.hpak", out / "Game.hpak.old");
        fixture.Out.WriteFile("Game.hpak", "the new archive");
        std::filesystem::rename(out / "Game.exe", out / "Game.exe.old");
        fixture.Out.WriteFile("Game.exe", "the new Game.exe");
    }
    SUBCASE("a recovery already put the pair back, and its marker stayed")
    {
    }
    WriteBytes(pending, SWAP_MARKER_BOTH_EXISTED);

    // A run that then fails before making a pair of its own (the writer's temporary file is blocked).
    fixture.Project.WriteFile("Assets/Models/crate.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");
    const std::filesystem::path blocker = out / (std::string(FS::PACKAGE_ARCHIVE_NAME) + ".new.tmp");
    std::filesystem::create_directories(blocker / "x");
    const Cooker::PackageResult failed = Cooker::PackageGame(Packed(fixture.Desc()));
    std::filesystem::remove_all(blocker);
    CHECK_FALSE(failed.Errors.empty());
    CHECK(GameFiles(fixture) == before);
    CHECK(HasNoSwapLeftovers(fixture));
    CHECK(OpenPackedArchive(out) != nullptr);
}

TEST_CASE("Package - a finished swap's .old files are removed by the next run, and one that cannot be is a warning")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    fixture.Project.WriteFile("Assets/Models/crate.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");

    MappedImage running(fixture.Out.Path() / "Game.exe");
    REQUIRE(running.IsMapped());
    const Cooker::PackageResult packed = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(packed.Errors.empty());
    CHECK(packed.ArchiveWritten);
    REQUIRE(packed.Warnings.size() == 1);
    CHECK(packed.Warnings[0].find("Game.exe.old") != std::string::npos);
    CHECK(OpenPackedArchive(fixture.Out.Path()) != nullptr);

    running.Release();
    const Cooker::PackageResult next = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(next.Errors.empty());
    CHECK(next.Warnings.empty());
    CHECK(HasNoSwapLeftovers(fixture));
    CHECK(fixture.PackagedFiles() == ExpectedPackedPackage());
}

TEST_CASE("Package - a first pack interrupted mid-swap leaves nothing of it once the next run, loose, recovers")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    std::filesystem::create_directories(staging.Folder);
    WriteBytes(staging.Folder / "swap.pending", "Game.hpak 0\nGame.exe 0\nend\n");
    fixture.Out.WriteFile("Game.hpak", "the new archive, swapped in where there was none");
    fixture.Out.WriteFile("Game.exe.new", "the new Game.exe");

    const Cooker::PackageResult loose = Cooker::PackageGame(fixture.Desc());
    REQUIRE(loose.Errors.empty());
    CHECK(fixture.PackagedFiles() == ExpectedPackage()); // no Game.hpak, no .new
    CHECK(HasNoSwapLeftovers(fixture));
}

TEST_CASE("Package - a swap does not start while an earlier .old is held, and the package is left as it was")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    const std::string before = GameFiles(fixture);

    // A Game.exe.old a finished swap could not remove, still mapped (still running).
    std::filesystem::copy_file(fixture.Out.Path() / "Game.exe", fixture.Out.Path() / "Game.exe.old");
    MappedImage running(fixture.Out.Path() / "Game.exe.old");
    REQUIRE(running.IsMapped());
    fixture.Project.WriteFile("Assets/Models/crate.obj", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n");

    const Cooker::PackageResult refused = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(refused.Errors.size() == 1);
    CHECK(refused.Errors[0].find("Game.exe.old") != std::string::npos);
    CHECK(refused.Warnings.size() == 1); // it could not be removed either
    CHECK_FALSE(refused.ArchiveWritten);
    CHECK(GameFiles(fixture) == before);
    CHECK(OpenPackedArchive(fixture.Out.Path()) != nullptr);

    running.Release();
    const Cooker::PackageResult again = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(again.Errors.empty());
    CHECK(again.ArchiveWritten);
    CHECK(HasNoSwapLeftovers(fixture));
}

TEST_CASE("Package - packed over a loose package, a failed swap keeps the loose content and its Game.exe")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(fixture.Desc()).Errors.empty());
    const std::vector<std::string> loose = fixture.PackagedFiles();
    const std::string              exe   = ReadBytes(fixture.Out.Path() / "Game.exe");

    {
        std::ifstream held(fixture.Out.Path() / "Game.exe", std::ios::binary); // no FILE_SHARE_DELETE
        REQUIRE(held.is_open());
        const Cooker::PackageResult failed = Cooker::PackageGame(Packed(fixture.Desc()));
        REQUIRE_FALSE(failed.Errors.empty());
        CHECK(failed.Errors[0].find("Game.exe") != std::string::npos);
        CHECK_FALSE(failed.ArchiveWritten);
    }
    CHECK(fixture.PackagedFiles() == loose);
    CHECK(ReadBytes(fixture.Out.Path() / "Game.exe") == exe);
    CHECK(HasNoSwapLeftovers(fixture));

    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    CHECK(fixture.PackagedFiles() == ExpectedPackedPackage());
    CHECK(OpenPackedArchive(fixture.Out.Path()) != nullptr);
}

TEST_CASE("Package - a journal that cannot be read beside an .old stops the pack, touching nothing")
{
    PackageFixture       fixture;
    const StagingCleanup staging{ Cooker::PackageStagingDir(fixture.Out.Path()) };
    REQUIRE(Cooker::PackageGame(Packed(fixture.Desc())).Errors.empty());
    const std::filesystem::path out = fixture.Out.Path();

    // As a power cut could leave it: the renames kept, the journal's contents lost.
    std::filesystem::rename(out / "Game.hpak", out / "Game.hpak.old");
    fixture.Out.WriteFile("Game.hpak", "the new archive");
    WriteBytes(staging.Folder / "swap.pending", std::string(16, '\0'));
    const std::string state = ReadBytes(out / "Game.hpak") + ReadBytes(out / "Game.hpak.old");

    const Cooker::PackageResult stopped = Cooker::PackageGame(Packed(fixture.Desc()));
    REQUIRE(stopped.Errors.size() == 1);
    CHECK(stopped.Errors[0].find("swap.pending") != std::string::npos);
    CHECK(ReadBytes(out / "Game.hpak") + ReadBytes(out / "Game.hpak.old") == state);
}
