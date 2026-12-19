#include "doctest/doctest/doctest.h"

#include "FileSystem/api/FileSystem.hpp"
#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/api/PackArchive.hpp"
#include "test_helpers.hpp"

#include <array>
#include <memory>
#include <span>
#include <string>
#include <vector>

using FS::DirectoryEntry;
using FS::FileSystem;
using FS::FileSystemManager;
using FS::PackArchive;

namespace
{
    // size bytes that differ from one position to the next, so a misplaced read shows.
    std::string Pattern(size_t size)
    {
        std::string bytes(size, '\0');
        for (size_t i = 0; i < size; ++i)
        {
            bytes[i] = static_cast<char>((i * 131 + (i >> 16)) & 0xFF);
        }
        return bytes;
    }

    const std::string THEME = Pattern(70000); // more than one 64 KiB chunk

    std::string ToString(const std::vector<std::byte>& bytes)
    {
        return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }

    // The two ways an archive is written, for tests that must pass both.
    struct Plain
    {
        static constexpr bool ENCRYPTED = false;
    };
    struct Encrypted
    {
        static constexpr bool ENCRYPTED = true;
    };

    FS::PackKey TestKey()
    {
        FS::PackKey key{};
        key.fill(std::byte{ 0x5A });
        return key;
    }

    // Writes writer to target, encrypted with TestKey() when asked, and opens it the same way.
    std::shared_ptr<const PackArchive> WriteAndOpen(const FS::PackWriter& writer, const std::filesystem::path& target,
                                                    bool encrypted)
    {
        REQUIRE(encrypted ? writer.Write(target, TestKey()) : writer.Write(target));
        return encrypted ? PackArchive::Open(target, TestKey()) : PackArchive::Open(target);
    }

    // One folder of content and the archive packed from it, each mountable on its own.
    struct MountFixture
    {
        TempDir                            Content;
        TempDir                            Output;
        std::shared_ptr<const PackArchive> Archive;

        // The archive is encrypted with a fixed key when encrypted is set.
        explicit MountFixture(bool encrypted = false)
        {
            const std::array<std::pair<const char*, std::string>, 4> files = { {
                { "readme.txt", "hello" },
                { "Scenes/Main.yaml", "scene: main" },
                { "Scenes/Levels/One.yaml", "level: one" },
                { "Audio/Theme.ogg", THEME },
            } };
            FS::PackWriter writer;
            for (const auto& [path, content] : files)
            {
                writer.Add(path, Content.WriteFile(path, content));
            }
            const std::filesystem::path target = Output.Path() / "Game.hpak";
            Archive = WriteAndOpen(writer, target, encrypted);
            REQUIRE(Archive);
        }

        std::unique_ptr<FileSystemManager> MountFolder(const std::string& alias = "assets://") const
        {
            auto fileSystem = std::make_unique<FileSystem>();
            REQUIRE(fileSystem->RegisterPath(alias, Content.Path()));
            auto files = std::make_unique<FileSystemManager>();
            REQUIRE(files->Register(std::move(fileSystem)));
            return files;
        }

        std::unique_ptr<FileSystemManager> MountArchive(const std::string& alias = "assets://",
                                                        const std::string& prefix = {}) const
        {
            auto fileSystem = std::make_unique<FileSystem>();
            REQUIRE(fileSystem->RegisterArchive(alias, Archive, prefix));
            auto files = std::make_unique<FileSystemManager>();
            REQUIRE(files->Register(std::move(fileSystem)));
            return files;
        }
    };

    // The checks a folder mount and an archive mount of the same content must both pass.
    void CheckMountedContent(const FileSystemManager& files)
    {
        // Reads, whatever the spelling.
        CHECK(files.ReadTextFile("assets://readme.txt") == "hello");
        CHECK(files.ReadTextFile("assets://Scenes/Main.yaml") == "scene: main");
        CHECK(files.ReadTextFile("assets://Scenes\\Levels\\One.yaml") == "level: one");
        CHECK(files.ReadTextFile("assets://Scenes/./Levels/../Main.yaml") == "scene: main");
        CHECK(files.ReadTextFile("assets://scenes/MAIN.yaml") == "scene: main");
        const auto theme = files.ReadFile("assets://Audio/Theme.ogg");
        REQUIRE(theme);
        CHECK(ToString(*theme) == THEME);
        CHECK_FALSE(files.ReadFile("assets://missing.txt"));
        CHECK_FALSE(files.ReadFile("assets://Scenes"));

        // Exists covers files and folders, the mount's root included.
        CHECK(files.Exists("assets://readme.txt"));
        CHECK(files.Exists("assets://Scenes/Levels/One.yaml"));
        CHECK(files.Exists("assets://Scenes"));
        CHECK(files.Exists("assets://Scenes/Levels"));
        CHECK(files.Exists("assets://"));
        CHECK_FALSE(files.Exists("assets://missing.txt"));
        CHECK_FALSE(files.Exists("assets://Scenes/missing"));

        // IsFile only files.
        CHECK(files.IsFile("assets://Audio/Theme.ogg"));
        CHECK_FALSE(files.IsFile("assets://Audio"));
        CHECK_FALSE(files.IsFile("assets://"));
        CHECK_FALSE(files.IsFile("assets://missing.txt"));

        // Listings: folders first, then files, by name, with their case kept.
        const std::vector<DirectoryEntry> root = { { "Audio", true }, { "Scenes", true }, { "readme.txt", false } };
        CHECK(files.ListDirectory("assets://") == root);
        CHECK(files.ListDirectory("assets://Scenes/..") == root);
        CHECK(files.ListDirectory("assets://Scenes/Levels/../../") == root);
        CHECK(files.Exists("assets://Scenes/.."));
        const std::vector<DirectoryEntry> scenes = { { "Levels", true }, { "Main.yaml", false } };
        CHECK(files.ListDirectory("assets://Scenes") == scenes);
        CHECK(files.ListDirectory("assets://Scenes/Levels/..") == scenes);
        CHECK(files.ListDirectory("assets://Scenes/") == scenes);
        const std::vector<DirectoryEntry> levels = { { "One.yaml", false } };
        CHECK(files.ListDirectory("assets://Scenes/Levels") == levels);
        CHECK_FALSE(files.ListDirectory("assets://missing"));
        CHECK_FALSE(files.ListDirectory("assets://readme.txt"));

        // A reader over a file larger than a chunk, read across the chunk boundary.
        const std::unique_ptr<FS::FileReader> reader = files.OpenFile("assets://Audio/Theme.ogg");
        REQUIRE(reader);
        CHECK(reader->GetSize() == THEME.size());
        REQUIRE(reader->Seek(65530));
        std::vector<std::byte> piece(20);
        CHECK(reader->Read(piece) == piece.size());
        CHECK(ToString(piece) == THEME.substr(65530, 20));
        REQUIRE(reader->Seek(THEME.size()));
        CHECK(reader->Read(piece) == size_t{ 0 });
        CHECK_FALSE(files.OpenFile("assets://missing.txt"));
    }
}

TEST_CASE("A folder and its archive answer the same reads, queries, listings and readers")
{
    MountFixture fixture;
    SUBCASE("folder")
    {
        CheckMountedContent(*fixture.MountFolder());
    }
    SUBCASE("archive")
    {
        CheckMountedContent(*fixture.MountArchive());
    }
    SUBCASE("encrypted archive")
    {
        const MountFixture encrypted(true);
        CheckMountedContent(*encrypted.MountArchive());
    }
}

TEST_CASE_TEMPLATE("An archive mount is read-only and has no disk paths or write times", Mode, Plain, Encrypted)
{
    MountFixture fixture(Mode::ENCRYPTED);
    const auto   files = fixture.MountArchive();

    CHECK_FALSE(files->WriteTextFile("assets://readme.txt", "changed"));
    CHECK_FALSE(files->WriteTextFile("assets://new.txt", "new"));
    CHECK_FALSE(files->WriteFile("assets://new.bin", {}));
    CHECK(files->ReadTextFile("assets://readme.txt") == "hello");
    CHECK_FALSE(files->Exists("assets://new.txt"));

    CHECK_FALSE(files->GetWriteTime("assets://readme.txt"));
    CHECK_FALSE(files->GetWriteTime("assets://Scenes"));
    CHECK_FALSE(files->ResolvePhysical("assets://readme.txt"));
    CHECK_FALSE(files->ToVirtualPath(fixture.Content.Path() / "readme.txt"));

    const FileSystem& fileSystem = *files->GetFileSystems().front();
    CHECK(fileSystem.GetMountPoints().empty());
    CHECK(fileSystem.GetAliases() == std::vector<std::string>{ "assets://" });
}

TEST_CASE_TEMPLATE("An archive mounted from a folder inside it", Mode, Plain, Encrypted)
{
    MountFixture fixture(Mode::ENCRYPTED);
    const auto   files = fixture.MountArchive("scenes://", "Scenes");

    CHECK(files->ReadTextFile("scenes://Main.yaml") == "scene: main");
    CHECK(files->ReadTextFile("scenes://levels/one.yaml") == "level: one");
    const std::vector<DirectoryEntry> root = { { "Levels", true }, { "Main.yaml", false } };
    CHECK(files->ListDirectory("scenes://") == root);

    SUBCASE("a path whose .. leaves the mount is not found")
    {
        CHECK_FALSE(files->Exists("scenes://../readme.txt"));
        CHECK_FALSE(files->IsFile("scenes://../readme.txt"));
        CHECK_FALSE(files->ReadFile("scenes://../readme.txt"));
        CHECK_FALSE(files->OpenFile("scenes://Levels/../../readme.txt"));
        CHECK_FALSE(files->ListDirectory("scenes://.."));
    }
    SUBCASE("the prefix is folded like any path")
    {
        FileSystem fileSystem;
        CHECK(fileSystem.RegisterArchive("a://", fixture.Archive, "scenes\\levels\\"));
        CHECK(fileSystem.ReadTextFile("a://One.yaml") == "level: one");
        CHECK(fileSystem.RegisterArchive("b://", fixture.Archive, "./"));
        CHECK(fileSystem.ReadTextFile("b://readme.txt") == "hello");
    }
}

TEST_CASE_TEMPLATE("An empty archive mounts at its root as an empty folder", Mode, Plain, Encrypted)
{
    TempDir                                  output;
    const std::shared_ptr<const PackArchive> archive =
        WriteAndOpen(FS::PackWriter{}, output.Path() / "Empty.hpak", Mode::ENCRYPTED);
    REQUIRE(archive);

    FileSystem fileSystem;
    REQUIRE(fileSystem.RegisterArchive("assets://", archive));
    CHECK(fileSystem.Exists("assets://"));
    CHECK(fileSystem.ListDirectory("assets://") == std::vector<DirectoryEntry>{});
    CHECK_FALSE(fileSystem.Exists("assets://anything"));
    CHECK_FALSE(fileSystem.RegisterArchive("other://", archive, "Scenes"));
}

TEST_CASE_TEMPLATE("Archive folders whose names differ only in case are one folder", Mode, Plain, Encrypted)
{
    TempDir content;
    TempDir output;
    FS::PackWriter writer;
    writer.Add("Scenes/A.yaml", content.WriteFile("a.txt", "a"));
    writer.Add("scenes/B.yaml", content.WriteFile("b.txt", "b"));
    FileSystem fileSystem;
    const auto archive = WriteAndOpen(writer, output.Path() / "Case.hpak", Mode::ENCRYPTED);
    REQUIRE(fileSystem.RegisterArchive("assets://", archive));
    // Named as the entry that sorts first by key spells it.
    CHECK(fileSystem.ListDirectory("assets://") == std::vector<DirectoryEntry>{ { "Scenes", true } });
    const std::vector<DirectoryEntry> scenes = { { "A.yaml", false }, { "B.yaml", false } };
    CHECK(fileSystem.ListDirectory("assets://SCENES") == scenes);
    CHECK(fileSystem.ReadTextFile("assets://scenes/a.yaml") == "a");
    CHECK(fileSystem.ReadTextFile("assets://Scenes/B.yaml") == "b");
}

TEST_CASE_TEMPLATE("RegisterArchive refuses bad aliases, archives and prefixes", Mode, Plain, Encrypted)
{
    MountFixture fixture(Mode::ENCRYPTED);
    FileSystem   fileSystem;

    CHECK_FALSE(fileSystem.RegisterArchive("assets", fixture.Archive));
    CHECK_FALSE(fileSystem.RegisterArchive("assets://", nullptr));
    CHECK_FALSE(fileSystem.RegisterArchive("assets://", fixture.Archive, "Missing"));
    CHECK_FALSE(fileSystem.RegisterArchive("assets://", fixture.Archive, "readme.txt"));
    CHECK_FALSE(fileSystem.RegisterArchive("assets://", fixture.Archive, "../Scenes"));
    CHECK_FALSE(fileSystem.RegisterArchive("assets://", fixture.Archive, "C:/Scenes"));
    CHECK(fileSystem.GetAliases().empty());
}

TEST_CASE("Folder and archive mounts never share an alias")
{
    MountFixture fixture;

    SUBCASE("in one FileSystem, either way round")
    {
        FileSystem folderFirst;
        REQUIRE(folderFirst.RegisterPath("assets://", fixture.Content.Path()));
        CHECK_FALSE(folderFirst.RegisterArchive("assets://", fixture.Archive));
        CHECK(folderFirst.GetAliases() == std::vector<std::string>{ "assets://" });

        FileSystem archiveFirst;
        REQUIRE(archiveFirst.RegisterArchive("assets://", fixture.Archive));
        CHECK_FALSE(archiveFirst.RegisterPath("assets://", fixture.Content.Path()));
        CHECK_FALSE(archiveFirst.RegisterArchive("assets://", fixture.Archive));
        CHECK(archiveFirst.GetMountPoints().empty());
    }
    SUBCASE("across a FileSystemManager, either way round")
    {
        const auto folderFirst = fixture.MountFolder();
        auto       archive     = std::make_unique<FileSystem>();
        REQUIRE(archive->RegisterArchive("assets://", fixture.Archive));
        CHECK_FALSE(folderFirst->Register(std::move(archive)));
        CHECK(folderFirst->GetFileSystems().size() == 1);

        const auto archiveFirst = fixture.MountArchive();
        auto       folder       = std::make_unique<FileSystem>();
        REQUIRE(folder->RegisterPath("assets://", fixture.Content.Path()));
        CHECK_FALSE(archiveFirst->Register(std::move(folder)));
        CHECK(archiveFirst->GetFileSystems().size() == 1);
    }
    SUBCASE("a FileSystem mounting both kinds under different aliases registers and unregisters")
    {
        auto fileSystem = std::make_unique<FileSystem>();
        REQUIRE(fileSystem->RegisterPath("project://", fixture.Content.Path()));
        REQUIRE(fileSystem->RegisterArchive("assets://", fixture.Archive));
        CHECK(fileSystem->GetAliases() == std::vector<std::string>{ "assets://", "project://" });

        FileSystemManager files;
        REQUIRE(files.Register(std::move(fileSystem)));
        CHECK(files.ReadTextFile("project://readme.txt") == "hello");
        CHECK(files.ReadTextFile("assets://readme.txt") == "hello");
        CHECK(files.Unregister("assets://") != nullptr);
        CHECK_FALSE(files.Exists("project://readme.txt"));
    }
}
