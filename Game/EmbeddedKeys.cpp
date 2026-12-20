#include "EmbeddedKeys.hpp"

#include "FileSystem/api/PathUtils.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <cstring>
#include <system_error>
#include <utility>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace Game
{
    namespace
    {
        constexpr size_t VERSION_OFFSET      = 4;
        constexpr size_t ENCRYPTION_OFFSET   = 8;
        constexpr size_t VERIFICATION_OFFSET = ENCRYPTION_OFFSET + FS::PACK_KEY_SIZE;
    }

    std::vector<std::byte> SerializeEmbeddedKeys(const FS::PackKeys& keys)
    {
        std::vector<std::byte> blob(EMBEDDED_KEYS_SIZE);
        std::copy(EMBEDDED_KEYS_MAGIC.begin(), EMBEDDED_KEYS_MAGIC.end(), blob.begin());
        for (size_t i = 0; i < 4; ++i)
        {
            blob[VERSION_OFFSET + i] = static_cast<std::byte>((EMBEDDED_KEYS_VERSION >> (8 * i)) & 0xFF);
        }
        std::copy(keys.Encryption.begin(), keys.Encryption.end(), blob.begin() + ENCRYPTION_OFFSET);
        std::copy(keys.Verification.begin(), keys.Verification.end(), blob.begin() + VERIFICATION_OFFSET);
        return blob;
    }

    std::optional<FS::PackKeys> ParseEmbeddedKeys(std::span<const std::byte> blob)
    {
        if (blob.size() != EMBEDDED_KEYS_SIZE ||
            !std::equal(EMBEDDED_KEYS_MAGIC.begin(), EMBEDDED_KEYS_MAGIC.end(), blob.begin()))
        {
            LOGERROR("Game: this executable's embedded keys are not a key blob (", blob.size(), " bytes). "
                     "Reinstall the game.");
            return std::nullopt;
        }
        uint32_t version = 0;
        for (size_t i = 0; i < 4; ++i)
        {
            version |= static_cast<uint32_t>(blob[VERSION_OFFSET + i]) << (8 * i);
        }
        if (version != EMBEDDED_KEYS_VERSION)
        {
            LOGERROR("Game: this executable's embedded keys are version ", version, ", not ", EMBEDDED_KEYS_VERSION,
                     ". Reinstall the game.");
            return std::nullopt;
        }
        FS::PackKeys keys;
        std::copy_n(blob.begin() + ENCRYPTION_OFFSET, FS::PACK_KEY_SIZE, keys.Encryption.begin());
        std::copy_n(blob.begin() + VERIFICATION_OFFSET, FS::PACK_PUBLIC_KEY_SIZE, keys.Verification.begin());
        return keys;
    }

    EmbeddedKeys ReadEmbeddedKeys(void* module)
    {
        const HMODULE handle   = static_cast<HMODULE>(module);
        const HRSRC   resource = FindResourceW(handle, EMBEDDED_KEYS_RESOURCE, MAKEINTRESOURCEW(10)); // RT_RCDATA
        if (resource == nullptr)
        {
            return {};
        }
        const DWORD   size   = SizeofResource(handle, resource);
        const HGLOBAL loaded = LoadResource(handle, resource);
        const void*   data   = loaded != nullptr ? LockResource(loaded) : nullptr;
        EmbeddedKeys  result;
        result.Is = EmbeddedKeys::State::Malformed;
        if (data == nullptr)
        {
            LOGERROR("Game: this executable's embedded keys cannot be loaded (error ", GetLastError(), ").");
            return result;
        }
        result.Keys = ParseEmbeddedKeys({ static_cast<const std::byte*>(data), size });
        if (result.Keys)
        {
            result.Is = EmbeddedKeys::State::Present;
        }
        return result;
    }

    GameContent ChooseGameContent(const std::filesystem::path& folder, const EmbeddedKeys& keys, bool projectGiven)
    {
        GameContent content;
        if (keys.Is == EmbeddedKeys::State::Malformed)
        {
            return content; // logged where it was read
        }
        const bool                  keyed = keys.Is == EmbeddedKeys::State::Present;
        const std::filesystem::path path  = folder / FS::PACKAGE_ARCHIVE_NAME;
        std::error_code             error;
        const bool                  present = std::filesystem::exists(path, error);
        if (error)
        {
            // Not knowing is not "none": falling back to loose files is what a damaged install must never do.
            LOGERROR("Game: cannot tell whether ", FS::PACKAGE_ARCHIVE_NAME, " is beside the executable: ",
                     error.message());
            return content;
        }
        if (keyed && projectGiven)
        {
            LOGERROR("Game: --project cannot be used with this game, which plays only its own ",
                     FS::PACKAGE_ARCHIVE_NAME, ".");
            return content;
        }
        if (!present)
        {
            if (keyed)
            {
                LOGERROR("Game: ", FS::PACKAGE_ARCHIVE_NAME, ", which holds this game's content, is not beside "
                         "the executable. Reinstall the game; loose files are never used in its place.");
                return content;
            }
            content.Ok = true;
            return content;
        }
        if (projectGiven)
        {
            LOGERROR("Game: --project cannot be used beside ", FS::PACKAGE_ARCHIVE_NAME, ", which holds this game's "
                     "content. Move the executable away from it to play another project.");
            return content;
        }
        // With keys, only the signed open: the encryption key alone would accept an archive re-sealed
        // without its signature.
        content.Archive = keyed ? FS::PackArchive::Open(path, *keys.Keys) : FS::PackArchive::Open(path);
        if (!content.Archive)
        {
            LOGERROR("Game: ", FS::PACKAGE_ARCHIVE_NAME, keyed ? " is not this game's content" : " is damaged or "
                     "not a package archive", " (see above). Reinstall the game; loose files are never used in its "
                     "place.");
            return content;
        }
        content.Ok = true;
        return content;
    }
}
