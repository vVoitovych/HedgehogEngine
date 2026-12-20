#pragma once

// Which content Game.exe plays: the Game.hpak beside it, or loose files.

#include "EmbeddedKeys.hpp"

#include "FileSystem/api/PackArchive.hpp"

#include <filesystem>
#include <memory>

namespace Game
{
    struct GameContent
    {
        bool                                   Ok = false; // false: the game must not start (logged)
        std::shared_ptr<const FS::PackArchive> Archive;    // null with Ok: loose files, as in a dev tree
    };

    // Given the folder holding the executable, its embedded keys and whether --project was given.
    // With keys, the folder's Game.hpak must open with them (signed for this game) and nothing else is
    // played: a missing, plain, encrypted-only, foreign or changed archive, malformed keys, or
    // --project end the game. Without keys, a Game.hpak beside the executable is opened as a plain
    // archive, and loose files are played when there is none; --project is refused beside an archive.
    [[nodiscard]] GameContent ChooseGameContent(const std::filesystem::path& folder, const EmbeddedKeys& keys,
                                                bool projectGiven);
}
