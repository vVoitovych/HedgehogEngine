#include "AudioFileSystem.hpp"

#include "FileSystem/api/FileReader.hpp"
#include "FileSystem/api/FileSystemManager.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <type_traits>

namespace HA
{
    namespace
    {
        FS::FileReader& ReaderOf(ma_vfs_file file)
        {
            return *static_cast<FS::FileReader*>(file);
        }
    }

    AudioFileSystem::AudioFileSystem()
    {
        static_assert(std::is_standard_layout_v<Vfs> && offsetof(Vfs, Callbacks) == 0,
                      "miniaudio casts the ma_vfs pointer to its ma_vfs_callbacks");
        m_Vfs.Callbacks = { &OnOpen, &OnOpenW, &OnClose, &OnRead, &OnWrite, &OnSeek, &OnTell, &OnInfo };
        m_Vfs.Owner     = this;
    }

    AudioFileSystem::~AudioFileSystem() = default;

    ma_vfs* AudioFileSystem::GetVfs()
    {
        return &m_Vfs;
    }

    void AudioFileSystem::Register(const std::string& virtualPath, const FS::FileSystemManager& files)
    {
        const std::lock_guard lock(m_Mutex);
        m_Owners[virtualPath] = &files;
    }

    void AudioFileSystem::Unregister(const std::string& virtualPath)
    {
        const std::lock_guard lock(m_Mutex);
        m_Owners.erase(virtualPath);
    }

    void AudioFileSystem::CloseAll()
    {
        const std::lock_guard lock(m_Mutex);
        m_Open.clear();
        m_Owners.clear();
    }

    ma_result AudioFileSystem::Open(const char* path, ma_uint32 openMode, ma_vfs_file* file)
    {
        if (!path || !file)
        {
            return MA_INVALID_ARGS;
        }
        *file = nullptr;
        if ((openMode & MA_OPEN_MODE_WRITE) != 0)
        {
            return MA_ACCESS_DENIED;
        }

        const std::lock_guard lock(m_Mutex);
        const auto            owner = m_Owners.find(path);
        if (owner == m_Owners.end())
        {
            return MA_DOES_NOT_EXIST;
        }
        std::unique_ptr<FS::FileReader> reader = owner->second->OpenFile(path);
        if (!reader)
        {
            return MA_DOES_NOT_EXIST;
        }
        FS::FileReader* const handle = reader.get();
        m_Open.emplace(handle, std::move(reader));
        *file = handle;
        return MA_SUCCESS;
    }

    ma_result AudioFileSystem::Close(ma_vfs_file file)
    {
        const std::lock_guard lock(m_Mutex);
        return m_Open.erase(static_cast<FS::FileReader*>(file)) != 0 ? MA_SUCCESS : MA_INVALID_ARGS;
    }

    ma_result AudioFileSystem::OnOpen(ma_vfs* vfs, const char* path, ma_uint32 openMode, ma_vfs_file* file)
    {
        return static_cast<Vfs*>(vfs)->Owner->Open(path, openMode, file);
    }

    ma_result AudioFileSystem::OnOpenW(ma_vfs*, const wchar_t*, ma_uint32, ma_vfs_file* file)
    {
        // Streams are opened by their UTF-8 virtual path only.
        if (file)
        {
            *file = nullptr;
        }
        return MA_NOT_IMPLEMENTED;
    }

    ma_result AudioFileSystem::OnClose(ma_vfs* vfs, ma_vfs_file file)
    {
        return static_cast<Vfs*>(vfs)->Owner->Close(file);
    }

    ma_result AudioFileSystem::OnRead(ma_vfs*, ma_vfs_file file, void* destination, size_t size, size_t* bytesRead)
    {
        if (bytesRead)
        {
            *bytesRead = 0;
        }
        if (!file || (!destination && size != 0))
        {
            return MA_INVALID_ARGS;
        }
        const std::optional<size_t> count =
            ReaderOf(file).Read(std::span<std::byte>(static_cast<std::byte*>(destination), size));
        if (!count)
        {
            return MA_IO_ERROR;
        }
        if (bytesRead)
        {
            *bytesRead = *count;
        }
        return *count == 0 && size != 0 ? MA_AT_END : MA_SUCCESS;
    }

    ma_result AudioFileSystem::OnWrite(ma_vfs*, ma_vfs_file, const void*, size_t, size_t* written)
    {
        if (written)
        {
            *written = 0;
        }
        return MA_ACCESS_DENIED;
    }

    ma_result AudioFileSystem::OnSeek(ma_vfs*, ma_vfs_file file, ma_int64 offset, ma_seek_origin origin)
    {
        if (!file)
        {
            return MA_INVALID_ARGS;
        }
        FS::FileReader& reader = ReaderOf(file);
        const uint64_t  size   = reader.GetSize();
        uint64_t        base   = 0;
        if (origin == ma_seek_origin_current)
        {
            base = reader.Tell();
        }
        else if (origin == ma_seek_origin_end)
        {
            base = size;
        }

        uint64_t target = base;
        if (offset < 0)
        {
            // Negated as unsigned, so INT64_MIN does not overflow.
            const uint64_t back = 0 - static_cast<uint64_t>(offset);
            if (back > base)
            {
                return MA_BAD_SEEK;
            }
            target = base - back;
        }
        else
        {
            const uint64_t forward = static_cast<uint64_t>(offset);
            target = forward > std::numeric_limits<uint64_t>::max() - base ? size : base + forward;
        }
        // Past the end is allowed, as with miniaudio's own files: the cursor stops at the end, where
        // the next read gives MA_AT_END.
        return reader.Seek(std::min(target, size)) ? MA_SUCCESS : MA_BAD_SEEK;
    }

    ma_result AudioFileSystem::OnTell(ma_vfs*, ma_vfs_file file, ma_int64* cursor)
    {
        if (!file || !cursor)
        {
            return MA_INVALID_ARGS;
        }
        *cursor = static_cast<ma_int64>(ReaderOf(file).Tell());
        return MA_SUCCESS;
    }

    ma_result AudioFileSystem::OnInfo(ma_vfs*, ma_vfs_file file, ma_file_info* info)
    {
        if (!file || !info)
        {
            return MA_INVALID_ARGS;
        }
        info->sizeInBytes = ReaderOf(file).GetSize();
        return MA_SUCCESS;
    }
}
