#pragma once

// The keys a packaged Game.exe carries, and how Game.exe picks the content it plays.
//
// Packaging (the Cooker) writes a game's PackKeys into the packaged copy of Game.exe as an RCDATA
// resource named EMBEDDED_KEYS_RESOURCE. The Game.exe the engine builds carries none: keys are made
// per package and never stored. A blob is EMBEDDED_KEYS_SIZE bytes:
//
//   [ 0,  4)  magic "HKEY"
//   [ 4,  8)  u32 version, little-endian (EMBEDDED_KEYS_VERSION)
//   [ 8, 40)  the encryption key (FS::PackKeys::Encryption)
//   [40,104)  the public key the archive's signature is checked with (FS::PackKeys::Verification)

#include "FileSystem/api/PackArchive.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace Game
{
    inline constexpr wchar_t                 EMBEDDED_KEYS_RESOURCE[] = L"HEDGEHOG_PACK_KEYS";
    inline constexpr std::array<std::byte, 4> EMBEDDED_KEYS_MAGIC = { std::byte{ 'H' }, std::byte{ 'K' },
                                                                      std::byte{ 'E' }, std::byte{ 'Y' } };
    inline constexpr uint32_t                EMBEDDED_KEYS_VERSION = 1;
    inline constexpr size_t EMBEDDED_KEYS_SIZE = 8 + FS::PACK_KEY_SIZE + FS::PACK_PUBLIC_KEY_SIZE;

    // The blob for keys, as packaging writes it.
    [[nodiscard]] std::vector<std::byte> SerializeEmbeddedKeys(const FS::PackKeys& keys);

    // The keys in a blob, or nullopt (logged) when it is not one this Game.exe reads.
    [[nodiscard]] std::optional<FS::PackKeys> ParseEmbeddedKeys(std::span<const std::byte> blob);

    // What a module carries: no resource, a resource that is not a key blob, or keys.
    struct EmbeddedKeys
    {
        enum class State
        {
            Absent,
            Malformed,
            Present,
        };
        State                       Is = State::Absent;
        std::optional<FS::PackKeys> Keys; // set when Present
    };

    // Reads EMBEDDED_KEYS_RESOURCE from a module (nullptr: the executable). Malformed is logged.
    [[nodiscard]] EmbeddedKeys ReadEmbeddedKeys(void* module = nullptr);

    // Which content the game plays, given the folder holding the executable, its embedded keys and
    // whether --project was given.
    struct GameContent
    {
        bool                                   Ok = false;  // false: the game must not start (logged)
        std::shared_ptr<const FS::PackArchive> Archive;     // null with Ok: loose files, as in a dev tree
    };

    // With keys, the folder's Game.hpak must open with them (signed for this game) and nothing else is
    // played: a missing, plain, encrypted-only, foreign or changed archive, or --project, ends the game.
    // Without keys, a Game.hpak beside the executable is opened as a plain archive, and loose files are
    // played when there is none; --project is refused beside an archive.
    [[nodiscard]] GameContent ChooseGameContent(const std::filesystem::path& folder, const EmbeddedKeys& keys,
                                                bool projectGiven);
}
