#include "EmbeddedKeys.hpp"

#include "Logger/api/Logger.hpp"

#include <cstddef>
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
    EmbeddedKeys ReadEmbeddedKeys(void* module)
    {
        const HMODULE handle = static_cast<HMODULE>(module);
        // Language neutral only, as packaging writes it: two blobs under two languages would make the
        // one found depend on the player's locale.
        const HRSRC resource = FindResourceExW(handle, MAKEINTRESOURCEW(10) /* RT_RCDATA */,
                                               FS::PACK_KEYS_RESOURCE_NAME, MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL));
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
                     "). Reinstall the game.");
            return result;
        }
        const void* data = LockResource(loaded);
        if (data == nullptr)
        {
            LOGERROR("Game: this executable's embedded keys cannot be locked. Reinstall the game.");
            return result;
        }
        result.Keys = FS::ParsePackKeys({ static_cast<const std::byte*>(data), size });
        if (!result.Keys)
        {
            // A second line for one fault, against CODING_CONVENTIONS 14 on purpose: ParsePackKeys says
            // what is wrong with the blob, and this tells the player what to do about it.
            LOGERROR("Game: this executable's embedded keys cannot be read (see above). Reinstall the game.");
            return result;
        }
        result.Is = EmbeddedKeys::State::Present;
        return result;
    }
}
