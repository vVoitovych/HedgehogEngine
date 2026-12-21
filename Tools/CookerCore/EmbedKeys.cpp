#include "EmbedKeys.hpp"

#include <cstddef>
#include <span>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace Cooker
{
    namespace
    {
        const WORD   KEYS_LANGUAGE = MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL);
        LPCWSTR const RCDATA_TYPE  = MAKEINTRESOURCEW(10); // RT_RCDATA

        std::string Describe(const char* step, DWORD error)
        {
            return std::string(step) + " (error " + std::to_string(error) + ")";
        }
    }

    std::string EmbedKeys(const std::filesystem::path& exe, const FS::PackKeys& keys)
    {
        // UpdateResourceW keeps its own copy of the bytes until EndUpdateResourceW, which this cannot
        // wipe; the blob itself is wiped when it goes out of scope.
        FS::PackKeysBlob blob   = FS::SerializePackKeys(keys);
        const HANDLE     update = BeginUpdateResourceW(exe.c_str(), FALSE);
        if (update == nullptr)
        {
            return Describe("its resources cannot be opened", GetLastError());
        }
        const BOOL  added    = UpdateResourceW(update, RCDATA_TYPE, FS::PACK_KEYS_RESOURCE_NAME, KEYS_LANGUAGE,
                                               blob.Bytes.data(), static_cast<DWORD>(blob.Bytes.size()));
        const DWORD addError = added ? ERROR_SUCCESS : GetLastError();
        // Discards the update when the resource could not be added.
        if (!EndUpdateResourceW(update, added ? FALSE : TRUE))
        {
            return Describe(added ? "its resources cannot be written" : "the keys cannot be added",
                            added ? GetLastError() : addError);
        }
        if (!added)
        {
            return Describe("the keys cannot be added", addError);
        }
        return {};
    }

    std::optional<FS::PackKeys> ReadEmbeddedKeys(const std::filesystem::path& exe)
    {
        const HMODULE module =
            LoadLibraryExW(exe.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        if (module == nullptr)
        {
            return std::nullopt;
        }
        std::optional<FS::PackKeys> keys;
        if (const HRSRC resource = FindResourceExW(module, RCDATA_TYPE, FS::PACK_KEYS_RESOURCE_NAME, KEYS_LANGUAGE))
        {
            const DWORD   size   = SizeofResource(module, resource);
            const HGLOBAL loaded = LoadResource(module, resource);
            const void*   data   = loaded != nullptr ? LockResource(loaded) : nullptr;
            if (data != nullptr)
            {
                keys = FS::ParsePackKeys(std::span(static_cast<const std::byte*>(data), size));
            }
        }
        FreeLibrary(module);
        return keys;
    }
}
