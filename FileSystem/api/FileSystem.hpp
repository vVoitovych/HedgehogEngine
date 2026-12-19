#pragma once

#include "FileReader.hpp"
#include "FileSystemApi.hpp"
#include "PackArchive.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace FS
{
    // One entry of a directory listing (ListDirectory).
    struct DirectoryEntry
    {
        std::string Name; // the file or folder name, without its parent path
        bool        IsDirectory = false;

        bool operator==(const DirectoryEntry& other) const = default;
    };

    class FileSystem
    {
    public:
        FILE_SYSTEM_API FileSystem() = default;
        FILE_SYSTEM_API ~FileSystem() = default;

        FileSystem(const FileSystem&)            = delete;
        FileSystem& operator=(const FileSystem&) = delete;
        FileSystem(FileSystem&&)                 = delete;
        FileSystem& operator=(FileSystem&&)      = delete;

        // Maps alias (e.g. "engine://") to an existing physical directory.
        // alias must contain "://" (e.g. "engine://"); bare names like "engine" are rejected.
        // Returns false and logs if: alias lacks "://", alias already registered here,
        // physicalPath is not an existing directory, or canonicalization fails.
        FILE_SYSTEM_API bool RegisterPath(const std::string& alias,
                                          const std::filesystem::path& physicalPath);

        // Maps alias to the folder prefix inside archive (empty: its root), read-only. Every query and read
        // works on it as on a folder; writes fail with a log, and ResolvePhysical and GetWriteTime give
        // nullopt. Paths are found as MakePackKey finds them (ASCII case ignored), and a path whose ".."
        // leaves the mount is not found. False, logged, when alias lacks "://" or is already registered
        // here (as a folder or an archive), archive is null, or prefix is invalid or, unless it is the
        // archive's root, holds no file.
        [[nodiscard]] FILE_SYSTEM_API bool RegisterArchive(const std::string& alias,
                                                           std::shared_ptr<const PackArchive> archive,
                                                           const std::string& prefix = {});

        // Resolves "alias://rel/path" and returns raw file bytes.
        // Returns nullopt and logs on unrecognised alias or file open failure.
        FILE_SYSTEM_API std::optional<std::vector<std::byte>>
            ReadFile(const std::string& virtualPath) const;

        // Convenience: reads and returns file content as a string.
        // Returns nullopt under the same conditions as ReadFile.
        // The result may contain embedded null bytes; do not pass .c_str() to C-string APIs.
        FILE_SYSTEM_API std::optional<std::string>
            ReadTextFile(const std::string& virtualPath) const;

        // Opens the file at virtualPath for reading in pieces (FileReader). nullptr, logged,
        // on an unrecognised alias or a file that cannot be opened.
        [[nodiscard]] FILE_SYSTEM_API std::unique_ptr<FileReader> OpenFile(const std::string& virtualPath) const;

        // Writes binary data to virtualPath. Creates parent directories as needed.
        // Returns false and logs on unrecognised alias or write failure.
        FILE_SYSTEM_API bool WriteFile(const std::string& virtualPath,
                                       const std::vector<std::byte>& data) const;

        // Writes a string as text to virtualPath. Creates parent directories as needed.
        // Returns false and logs on unrecognised alias or write failure.
        FILE_SYSTEM_API bool WriteTextFile(const std::string& virtualPath,
                                           const std::string& text) const;

        // True if a file or folder exists at virtualPath. False for an unrecognised alias or a missing path.
        FILE_SYSTEM_API bool Exists(const std::string& virtualPath) const;

        // True if virtualPath names a regular file (not a folder). False for a missing path or
        // an unrecognised alias or a name that is not text of the code page; never logs or throws.
        [[nodiscard]] FILE_SYSTEM_API bool IsFile(const std::string& virtualPath) const;

        // When the file or folder at virtualPath last changed, for hot reload. nullopt for a
        // missing path, an unrecognised alias, or a mount that has no write times; never logs or throws.
        [[nodiscard]] FILE_SYSTEM_API std::optional<std::filesystem::file_time_type>
            GetWriteTime(const std::string& virtualPath) const;

        // Lists the directory at virtualPath: folders first, then files, each sorted by name.
        // Returns nullopt for an unrecognised alias, a path that is not an existing directory, or a
        // listing that fails partway (logged).
        // Never throws: an entry whose name is outside the code page is left out, with one warning.
        FILE_SYSTEM_API std::optional<std::vector<DirectoryEntry>>
            ListDirectory(const std::string& virtualPath) const;

        // Returns the physical path for virtualPath, or nullopt if alias unknown.
        // Use only as an escape hatch for third-party loaders that require an OS path.
        FILE_SYSTEM_API std::optional<std::filesystem::path>
            ResolvePhysical(const std::string& virtualPath) const;

        // True if this instance has alias registered as a mount point.
        FILE_SYSTEM_API bool OwnsAlias(const std::string& alias) const;

        // True if the alias portion of virtualPath is registered here,
        // regardless of whether the physical file exists.
        FILE_SYSTEM_API bool OwnsPath(const std::string& virtualPath) const;

        // The folder mounts only: an archive mount has no physical root (see GetAliases).
        FILE_SYSTEM_API const std::unordered_map<std::string, std::filesystem::path>&
            GetMountPoints() const;

        // Every alias registered here, folder and archive mounts alike, sorted.
        [[nodiscard]] FILE_SYSTEM_API std::vector<std::string> GetAliases() const;

    private:
        // Splits "engine://textures/foo.png" into {"engine://", "textures/foo.png"}.
        // Returns nullopt when "://" is absent.
        static std::optional<std::pair<std::string, std::string>>
            ParseVirtualPath(const std::string& virtualPath);

        // Returns the physical path for virtualPath, or nullopt if alias unknown.
        std::optional<std::filesystem::path>
            Resolve(const std::string& virtualPath) const;

    private:
        struct ArchiveMount
        {
            std::shared_ptr<const PackArchive> Archive;
            std::string                        Prefix; // key of the mounted folder inside Archive, "" for its root
            // Each folder under the mount (key relative to it, "" for the root) and its listing, sorted
            // as ListDirectory sorts; built once, since an archive never changes.
            std::unordered_map<std::string, std::vector<DirectoryEntry>> Directories;
        };

        // The archive mount owning virtualPath, or nullptr. relativeKey becomes the key the path names
        // relative to the mount ("" for its root), or nullopt when the path is invalid or leaves the mount.
        const ArchiveMount* FindArchive(const std::string& virtualPath, std::optional<std::string>& relativeKey) const;

        std::unordered_map<std::string, std::filesystem::path> m_MountPoints;
        std::unordered_map<std::string, ArchiveMount>          m_Archives;
    };
}
