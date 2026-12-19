#pragma once

#include "miniaudio.h"

#include <cstddef>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace FS
{
    class FileReader;
    class FileSystemManager;
}

namespace HA
{
    // The resource manager's file access (ma_engine_config::pResourceManagerVFS): streamed sounds
    // are opened by virtual path and read through FS::FileReader, so they play from any mount.
    // Register names the file system a path belongs to before the sound is started; miniaudio may
    // open, read and close the file on its job thread, so the table and the open readers are
    // mutex-guarded. Each reader is used by one thread at a time, as miniaudio does.
    class AudioFileSystem
    {
    public:
        AudioFileSystem();
        ~AudioFileSystem();

        AudioFileSystem(const AudioFileSystem&)            = delete;
        AudioFileSystem& operator=(const AudioFileSystem&) = delete;

        // The ma_vfs to hand to miniaudio; valid as long as this object.
        [[nodiscard]] ma_vfs* GetVfs();

        // virtualPath is opened through files until Unregister. files must outlive every sound streaming it.
        void Register(const std::string& virtualPath, const FS::FileSystemManager& files);

        // Forgets virtualPath once its sound is initialized (its file is open by then).
        void Unregister(const std::string& virtualPath);

        // Closes every reader still open and forgets every path; for after the engine is uninitialized.
        void CloseAll();

    private:
        // miniaudio passes the ma_vfs pointer back to each callback: the callbacks first, then us.
        struct Vfs
        {
            ma_vfs_callbacks Callbacks;
            AudioFileSystem* Owner;
        };

        static ma_result OnOpen(ma_vfs* vfs, const char* path, ma_uint32 openMode, ma_vfs_file* file);
        static ma_result OnOpenW(ma_vfs* vfs, const wchar_t* path, ma_uint32 openMode, ma_vfs_file* file);
        static ma_result OnClose(ma_vfs* vfs, ma_vfs_file file);
        static ma_result OnRead(ma_vfs* vfs, ma_vfs_file file, void* destination, size_t size, size_t* bytesRead);
        static ma_result OnWrite(ma_vfs* vfs, ma_vfs_file file, const void* source, size_t size, size_t* written);
        static ma_result OnSeek(ma_vfs* vfs, ma_vfs_file file, ma_int64 offset, ma_seek_origin origin);
        static ma_result OnTell(ma_vfs* vfs, ma_vfs_file file, ma_int64* cursor);
        static ma_result OnInfo(ma_vfs* vfs, ma_vfs_file file, ma_file_info* info);

        ma_result Open(const char* path, ma_uint32 openMode, ma_vfs_file* file);
        ma_result Close(ma_vfs_file file);

        Vfs                                                              m_Vfs;
        mutable std::mutex                                               m_Mutex;
        std::unordered_map<std::string, const FS::FileSystemManager*>    m_Owners;
        std::unordered_map<FS::FileReader*, std::unique_ptr<FS::FileReader>> m_Open;
    };
}
