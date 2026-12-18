#include "AudioFileSystem.hpp"

#include "FileSystem/api/FileReader.hpp"
#include "FileSystem/api/FileSystemManager.hpp"

#include <cstdint>
#include <limits>
#include <optional>
#include <span>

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

    size_t AudioFileSystem::GetOpenCount() const
    {
        const std::lock_guard lock(m_Mutex);
        return m_Open.size();
    }

    void AudioFileSystem::CloseAll()
    {
        const std::lock_guard lock(m_Mutex);
        m_Open.clear();
    }

    ma_result AudioFileSystem::Open(const char* path, ma_uint32 openMode, ma_vfs_file* file)
    {
        if (!path || !file)
            return MA_INVALID_ARGS;
        *file = nullptr;
        if ((openMode & MA_OPEN_MODE_WRITE) != 0)
            return MA_ACCESS_DENIED;

        const std::lock_guard lock(m_Mutex);
        const auto            owner = m_Owners.find(path);
        if (owner == m_Owners.end())
            return MA_DOES_NOT_EXIST;
        std::unique_ptr<FS::FileReader> reader = owner->second->OpenFile(path);
        if (!reader)
            return MA_DOES_NOT_EXIST;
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
            *file = nullptr;
        return MA_NOT_IMPLEMENTED;
    }

    ma_result AudioFileSystem::OnClose(ma_vfs* vfs, ma_vfs_file file)
    {
        return static_cast<Vfs*>(vfs)->Owner->Close(file);
    }

    ma_result AudioFileSystem::OnRead(ma_vfs*, ma_vfs_file file, void* destination, size_t size, size_t* bytesRead)
    {
        if (bytesRead)
            *bytesRead = 0;
        if (!file || (!destination && size != 0))
            return MA_INVALID_ARGS;
        const std::optional<size_t> count =
            ReaderOf(file).Read(std::span<std::byte>(static_cast<std::byte*>(destination), size));
        if (!count)
            return MA_IO_ERROR;
        if (bytesRead)
            *bytesRead = *count;
        return *count == 0 && size != 0 ? MA_AT_END : MA_SUCCESS;
    }

    ma_result AudioFileSystem::OnWrite(ma_vfs*, ma_vfs_file, const void*, size_t, size_t* written)
    {
        if (written)
            *written = 0;
        return MA_ACCESS_DENIED;
    }

    ma_result AudioFileSystem::OnSeek(ma_vfs*, ma_vfs_file file, ma_int64 offset, ma_seek_origin origin)
    {
        if (!file)
            return MA_INVALID_ARGS;
        FS::FileReader& reader = ReaderOf(file);
        ma_int64        base   = 0;
        if (origin == ma_seek_origin_current)
            base = static_cast<ma_int64>(reader.Tell());
        else if (origin == ma_seek_origin_end)
            base = static_cast<ma_int64>(reader.GetSize());
        if ((offset < 0 && base < -offset) ||
            (offset > 0 && base > std::numeric_limits<ma_int64>::max() - offset))
            return MA_INVALID_ARGS;
        return reader.Seek(static_cast<uint64_t>(base + offset)) ? MA_SUCCESS : MA_BAD_SEEK;
    }

    ma_result AudioFileSystem::OnTell(ma_vfs*, ma_vfs_file file, ma_int64* cursor)
    {
        if (!file || !cursor)
            return MA_INVALID_ARGS;
        *cursor = static_cast<ma_int64>(ReaderOf(file).Tell());
        return MA_SUCCESS;
    }

    ma_result AudioFileSystem::OnInfo(ma_vfs*, ma_vfs_file file, ma_file_info* info)
    {
        if (!file || !info)
            return MA_INVALID_ARGS;
        info->sizeInBytes = ReaderOf(file).GetSize();
        return MA_SUCCESS;
    }
}
