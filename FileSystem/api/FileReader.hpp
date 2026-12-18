#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace FS
{
    // A file opened through the virtual file system (FileSystem::OpenFile), read in pieces and
    // seekable, for callers that must not load a whole file at once, such as streamed audio.
    //
    // One reader belongs to one thread at a time; separate readers of one file are independent,
    // and a reader stays valid after its file system is unmounted. Opening one (OpenFile) reads
    // the mounts, so it must not race with registering or unregistering them. It never throws:
    // failures come back as nullopt or false.
    class FileReader
    {
    public:
        virtual ~FileReader() = default;

        FileReader(const FileReader&)            = delete;
        FileReader& operator=(const FileReader&) = delete;
        FileReader(FileReader&&)                 = delete;
        FileReader& operator=(FileReader&&)      = delete;

        // Reads up to buffer.size() bytes at the cursor and advances it by the count returned:
        // fewer only at the end of the file, 0 there. nullopt on a read error (a file that
        // shrank after it was opened included), which leaves the cursor where it was.
        [[nodiscard]] virtual std::optional<size_t> Read(std::span<std::byte> buffer) = 0;

        // Moves the cursor to offset from the start, which may be GetSize() (the end). False,
        // the cursor unchanged, for an offset past the end.
        [[nodiscard]] virtual bool Seek(uint64_t offset) = 0;

        // The cursor's offset from the start.
        [[nodiscard]] virtual uint64_t Tell() const = 0;

        // The file's size in bytes, fixed when it was opened.
        [[nodiscard]] virtual uint64_t GetSize() const = 0;

    protected:
        FileReader() = default;
    };
}
