#include "doctest/doctest/doctest.h"

#include "EmbeddedKeys.hpp"
#include "GameContent.hpp"

#include "test_helpers.hpp"

#include "FileSystem/api/PackArchive.hpp"
#include "FileSystem/api/PathUtils.hpp"

#include <algorithm>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace
{
    FS::PackSecrets MakeSecrets()
    {
        std::optional<FS::PackSecrets> secrets = FS::GeneratePackSecrets();
        REQUIRE(secrets);
        return *secrets;
    }

    Game::EmbeddedKeys Keyed(const FS::PackKeys& keys)
    {
        return { Game::EmbeddedKeys::State::Present, keys };
    }

    // A folder holding what a game folder may: a Game.hpak written one of the ways an archive is.
    struct GameFolder
    {
        TempDir               Sources;
        TempDir               Folder;
        std::filesystem::path Archive = Folder.Path() / FS::PACKAGE_ARCHIVE_NAME;

        GameFolder() { Sources.WriteFile("Project.yaml", "name: Fixture\n"); }

        FS::PackWriter Writer() const
        {
            FS::PackWriter writer;
            writer.Add("Project.yaml", Sources.Path() / "Project.yaml");
            return writer;
        }
    };
}

TEST_CASE("EmbeddedKeys - a blob round-trips; one of another size, magic or version is refused")
{
    const FS::PackSecrets        secrets = MakeSecrets();
    const std::vector<std::byte> blob    = Game::SerializeEmbeddedKeys(secrets.Keys);
    REQUIRE(blob.size() == Game::EMBEDDED_KEYS_SIZE);

    const std::optional<FS::PackKeys> parsed = Game::ParseEmbeddedKeys(blob);
    REQUIRE(parsed);
    CHECK(parsed->Encryption == secrets.Keys.Encryption);
    CHECK(parsed->Verification == secrets.Keys.Verification);

    std::vector<std::byte> shorter(blob.begin(), blob.end() - 1);
    CHECK_FALSE(Game::ParseEmbeddedKeys(shorter));
    std::vector<std::byte> longer = blob;
    longer.push_back(std::byte{ 0 });
    CHECK_FALSE(Game::ParseEmbeddedKeys(longer));
    std::vector<std::byte> magic = blob;
    magic[0]                     = std::byte{ 'X' };
    CHECK_FALSE(Game::ParseEmbeddedKeys(magic));
    std::vector<std::byte> version = blob;
    version[4]                     = std::byte{ 2 };
    CHECK_FALSE(Game::ParseEmbeddedKeys(version));
    CHECK_FALSE(Game::ParseEmbeddedKeys({}));
}

TEST_CASE("EmbeddedKeys - read from a module's resource, absent from one without it")
{
    // test_keys.rc: "HKEY", version 1, 32 'E's, 64 'V's.
    const Game::EmbeddedKeys own = Game::ReadEmbeddedKeys();
    REQUIRE(own.Is == Game::EmbeddedKeys::State::Present);
    REQUIRE(own.Keys);
    CHECK(std::all_of(own.Keys->Encryption.begin(), own.Keys->Encryption.end(),
                      [](std::byte b) { return b == std::byte{ 'E' }; }));
    CHECK(std::all_of(own.Keys->Verification.begin(), own.Keys->Verification.end(),
                      [](std::byte b) { return b == std::byte{ 'V' }; }));

    // FileSystem.dll carries no keys, as the Game.exe the engine builds carries none.
    const HMODULE fileSystem = GetModuleHandleW(L"FileSystem.dll");
    REQUIRE(fileSystem != nullptr);
    CHECK(Game::ReadEmbeddedKeys(fileSystem).Is == Game::EmbeddedKeys::State::Absent);
}

TEST_CASE("EmbeddedKeys - with keys, only the archive signed for them is played")
{
    const FS::PackSecrets secrets = MakeSecrets();
    GameFolder            game;

    // Missing: the game does not fall back to loose files.
    CHECK_FALSE(Game::ChooseGameContent(game.Folder.Path(), Keyed(secrets.Keys), false).Ok);

    REQUIRE(game.Writer().Write(game.Archive, secrets));
    const Game::GameContent played = Game::ChooseGameContent(game.Folder.Path(), Keyed(secrets.Keys), false);
    CHECK(played.Ok);
    REQUIRE(played.Archive != nullptr);
    CHECK(played.Archive->Read("Project.yaml").has_value());

    // --project is refused, archive or not.
    CHECK_FALSE(Game::ChooseGameContent(game.Folder.Path(), Keyed(secrets.Keys), true).Ok);
}

TEST_CASE("EmbeddedKeys - with keys, a plain, stripped, foreign or malformed-key game ends")
{
    const FS::PackSecrets secrets = MakeSecrets();
    GameFolder            game;

    SUBCASE("plain")
    {
        REQUIRE(game.Writer().Write(game.Archive));
    }
    SUBCASE("stripped: sealed with the game's encryption key but not signed")
    {
        REQUIRE(game.Writer().Write(game.Archive, secrets.Keys.Encryption));
    }
    SUBCASE("foreign: signed for another game")
    {
        REQUIRE(game.Writer().Write(game.Archive, MakeSecrets()));
    }
    SUBCASE("signed with another signing key under this game's encryption key")
    {
        FS::PackSecrets other = MakeSecrets();
        other.Keys.Encryption = secrets.Keys.Encryption;
        REQUIRE(game.Writer().Write(game.Archive, other));
    }

    const Game::GameContent content = Game::ChooseGameContent(game.Folder.Path(), Keyed(secrets.Keys), false);
    CHECK_FALSE(content.Ok);
    CHECK(content.Archive == nullptr);
    // Malformed keys end the game whatever is beside it.
    CHECK_FALSE(Game::ChooseGameContent(game.Folder.Path(), { Game::EmbeddedKeys::State::Malformed, {} }, false).Ok);
}

TEST_CASE("EmbeddedKeys - without keys, a plain archive or loose files play as before")
{
    GameFolder game;

    const Game::GameContent loose = Game::ChooseGameContent(game.Folder.Path(), {}, false);
    CHECK(loose.Ok);
    CHECK(loose.Archive == nullptr);
    CHECK(Game::ChooseGameContent(game.Folder.Path(), {}, true).Ok); // --project, as in a dev tree

    REQUIRE(game.Writer().Write(game.Archive));
    {
        const Game::GameContent packed = Game::ChooseGameContent(game.Folder.Path(), {}, false);
        CHECK(packed.Ok);
        CHECK(packed.Archive != nullptr);
    } // closed, so it can be replaced
    CHECK_FALSE(Game::ChooseGameContent(game.Folder.Path(), {}, true).Ok); // --project beside an archive

    // A signed archive needs the keys this executable lacks.
    REQUIRE(game.Writer().Write(game.Archive, MakeSecrets()));
    CHECK_FALSE(Game::ChooseGameContent(game.Folder.Path(), {}, false).Ok);
}
