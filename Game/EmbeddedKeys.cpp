#include "EmbeddedKeys.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <string>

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
            LOGERROR("Game: this executable's embedded keys are not a key blob (" + std::to_string(blob.size()) +
                     " bytes). Reinstall the game.");
            return std::nullopt;
        }
        uint32_t version = 0;
        for (size_t i = 0; i < 4; ++i)
        {
            version |= static_cast<uint32_t>(blob[VERSION_OFFSET + i]) << (8 * i);
        }
        if (version != EMBEDDED_KEYS_VERSION)
        {
            LOGERROR("Game: this executable's embedded keys are version " + std::to_string(version) + ", not " +
                     std::to_string(EMBEDDED_KEYS_VERSION) + ". Reinstall the game.");
            return std::nullopt;
        }
        FS::PackKeys keys;
        std::copy_n(blob.begin() + ENCRYPTION_OFFSET, FS::PACK_KEY_SIZE, keys.Encryption.begin());
        std::copy_n(blob.begin() + VERIFICATION_OFFSET, FS::PACK_PUBLIC_KEY_SIZE, keys.Verification.begin());
        return keys;
    }

    EmbeddedKeys ReadEmbeddedKeys(void* module)
    {
        const HMODULE handle = static_cast<HMODULE>(module);
        // Language neutral only, as packaging writes it: two blobs under two languages would make the
        // one found depend on the player's locale.
        const HRSRC resource = FindResourceExW(handle, MAKEINTRESOURCEW(10) /* RT_RCDATA */, EMBEDDED_KEYS_RESOURCE,
                                               MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL));
        if (resource == nullptr)
        {
            return {};
        }
        EmbeddedKeys result;
        result.Is = EmbeddedKeys::State::Malformed;
        const DWORD   size   = SizeofResource(handle, resource);
        const HGLOBAL loaded = LoadResource(handle, resource);
        if (loaded == nullptr)
        {
            LOGERROR("Game: this executable's embedded keys cannot be loaded (error " + std::to_string(GetLastError()) +
                     ").");
            return result;
        }
        const void* data = LockResource(loaded);
        if (data == nullptr)
        {
            LOGERROR("Game: this executable's embedded keys cannot be locked.");
            return result;
        }
        result.Keys = ParseEmbeddedKeys({ static_cast<const std::byte*>(data), size });
        if (result.Keys)
        {
            result.Is = EmbeddedKeys::State::Present;
        }
        return result;
    }
}
