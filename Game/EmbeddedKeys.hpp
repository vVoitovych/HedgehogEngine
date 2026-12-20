#pragma once

// The keys a packaged Game.exe carries.
//
// Packaging (the Cooker) writes a game's PackKeys into the packaged copy of Game.exe as a
// language-neutral RCDATA resource named EMBEDDED_KEYS_RESOURCE, holding FS::SerializePackKeys's
// blob (FS::PACK_KEYS_BLOB_SIZE bytes). The Game.exe the engine builds carries none: keys are made
// per package and never stored.

#include "FileSystem/api/PackArchive.hpp"

#include <optional>

namespace Game
{
    inline constexpr wchar_t EMBEDDED_KEYS_RESOURCE[] = L"HEDGEHOG_PACK_KEYS";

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

    // Reads the language-neutral EMBEDDED_KEYS_RESOURCE from a module (nullptr: the executable) and
    // parses it with FS::ParsePackKeys. Malformed is logged.
    [[nodiscard]] EmbeddedKeys ReadEmbeddedKeys(void* module = nullptr);
}
