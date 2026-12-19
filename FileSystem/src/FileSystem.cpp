#include "FileSystem/api/FileSystem.hpp"

#include "DiskFileReader.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <fstream>
#include <string_view>

namespace
{
    // The listing order of ListDirectory: folders first, then files, each by name.
    bool ListedBefore(const FS::DirectoryEntry& a, const FS::DirectoryEntry& b)
    {
        return a.IsDirectory != b.IsDirectory ? a.IsDirectory : a.Name < b.Name;
    }

    // How many folders deep relative ends once ".", ".." and repeated slashes fold, or -1 when a ".."
    // leaves the mount. 0 is the mount's root ("Scenes/.." included).
    int FoldedDepth(std::string_view relative)
    {
        int    depth = 0;
        size_t start = 0;
        while (start <= relative.size())
        {
            size_t end = relative.find_first_of("/\\", start);
            if (end == std::string_view::npos)
            {
                end = relative.size();
            }
            const std::string_view part = relative.substr(start, end - start);
            if (part == "..")
            {
                if (--depth < 0)
                {
                    return -1;
                }
            }
            else if (!part.empty() && part != ".")
            {
                ++depth;
            }
            start = end + 1;
        }
        return depth;
    }

    // The key relative names under a mount: "" for its root, nullopt when it is invalid or its ".."
    // leaves the mount.
    std::optional<std::string> RelativeKey(std::string_view relative)
    {
        const int depth = FoldedDepth(relative);
        if (depth < 0)
        {
            return std::nullopt;
        }
        if (depth == 0)
        {
            return std::string{};
        }
        return FS::MakePackKey(relative);
    }

    // The archive key of relativeKey under a mount whose folder is prefix.
    std::string JoinKey(const std::string& prefix, const std::string& relativeKey)
    {
        return prefix.empty() ? relativeKey : prefix + '/' + relativeKey;
    }
}

namespace FS
{
    bool FileSystem::RegisterPath(const std::string& alias, const std::filesystem::path& physicalPath)
    {
        if (alias.find("://") == std::string::npos)
        {
            LOGWARNING("[FileSystem] Invalid alias '", alias, "': missing '://' separator.");
            return false;
        }
        if (OwnsAlias(alias))
        {
            LOGWARNING("[FileSystem] Alias '", alias, "' is already registered.");
            return false;
        }
        if (!std::filesystem::is_directory(physicalPath))
        {
            LOGWARNING("[FileSystem] Path '", physicalPath.string(), "' is not an existing directory.");
            return false;
        }
        try
        {
            m_MountPoints[alias] = std::filesystem::canonical(physicalPath);
        }
        catch (const std::filesystem::filesystem_error& e)
        {
            LOGERROR("[FileSystem] Failed to canonicalize '", physicalPath.string(), "': ", e.what());
            return false;
        }
        return true;
    }

    bool FileSystem::RegisterArchive(const std::string& alias, std::shared_ptr<const PackArchive> archive,
                                     const std::string& prefix)
    {
        if (alias.find("://") == std::string::npos)
        {
            LOGWARNING("[FileSystem] Invalid alias '", alias, "': missing '://' separator.");
            return false;
        }
        if (OwnsAlias(alias))
        {
            LOGWARNING("[FileSystem] Alias '", alias, "' is already registered.");
            return false;
        }
        if (!archive)
        {
            LOGWARNING("[FileSystem] Alias '", alias, "' cannot mount a null archive.");
            return false;
        }
        const std::optional<std::string> prefixKey = RelativeKey(prefix);
        if (!prefixKey)
        {
            LOGWARNING("[FileSystem] Alias '", alias, "': '", prefix, "' is not a folder inside an archive.");
            return false;
        }

        ArchiveMount mount;
        mount.Archive = std::move(archive);
        mount.Prefix  = *prefixKey;
        const size_t skip = mount.Prefix.empty() ? 0 : mount.Prefix.size() + 1;
        if (mount.Prefix.empty())
        {
            mount.Directories.try_emplace(std::string{}); // the root exists even in an empty archive
        }
        for (const PackEntry& entry : mount.Archive->List())
        {
            // Entry paths are folded with case kept, so a path and its key have their slashes in the
            // same places: the key decides where an entry belongs, the path gives the listed names.
            const std::optional<std::string> key = MakePackKey(entry.Path);
            if (!key || key->size() <= skip
                || (skip != 0 && (key->compare(0, mount.Prefix.size(), mount.Prefix) != 0 || (*key)[skip - 1] != '/')))
            {
                continue;
            }
            const std::string_view relativeKey  = std::string_view(*key).substr(skip);
            const std::string_view relativePath = std::string_view(entry.Path).substr(skip);

            std::string folder; // key of the folder being walked, relative to the mount
            mount.Directories.try_emplace(folder);
            size_t start = 0;
            while (true)
            {
                const size_t end    = relativeKey.find('/', start);
                const bool   isFile = end == std::string_view::npos;
                const size_t stop   = isFile ? relativeKey.size() : end;
                const std::string name(relativePath.substr(start, stop - start));
                if (isFile)
                {
                    mount.Directories[folder].push_back({ name, false });
                    break;
                }
                const std::string child = std::string(relativeKey.substr(0, stop));
                if (mount.Directories.try_emplace(child).second)
                {
                    mount.Directories[folder].push_back({ name, true });
                }
                folder = child;
                start  = stop + 1;
            }
        }
        if (mount.Directories.empty())
        {
            LOGWARNING("[FileSystem] Alias '", alias, "': the archive holds no file under '", prefix, "'.");
            return false;
        }
        for (auto& [folder, entries] : mount.Directories)
        {
            std::sort(entries.begin(), entries.end(), ListedBefore);
        }
        m_Archives.emplace(alias, std::move(mount));
        return true;
    }

    std::optional<std::vector<std::byte>> FileSystem::ReadFile(const std::string& virtualPath) const
    {
        std::optional<std::string> relativeKey;
        if (const ArchiveMount* mount = FindArchive(virtualPath, relativeKey))
        {
            std::optional<std::vector<std::byte>> bytes;
            if (relativeKey && !relativeKey->empty())
            {
                bytes = mount->Archive->Read(JoinKey(mount->Prefix, *relativeKey));
            }
            if (!bytes)
            {
                LOGWARNING("[FileSystem] File not found or unreadable in its archive: ", virtualPath);
            }
            return bytes;
        }

        auto physPath = Resolve(virtualPath);
        if (!physPath)
        {
            LOGERROR("[FileSystem] Cannot Resolve virtual path '", virtualPath, "'.");
            return std::nullopt;
        }

        if (!std::filesystem::exists(*physPath))
        {
            LOGWARNING("[FileSystem] File not found: ", physPath->string());
            return std::nullopt;
        }

        std::ifstream file(*physPath, std::ios::binary | std::ios::ate);
        if (!file.is_open())
        {
            LOGERROR("[FileSystem] Failed to open '", physPath->string(), "'.");
            return std::nullopt;
        }

        const auto size = file.tellg();
        if (size == std::streampos(-1))
        {
            LOGERROR("[FileSystem] Failed to determine size of '", physPath->string(), "'.");
            return std::nullopt;
        }

        if (!file.seekg(0))
        {
            LOGERROR("[FileSystem] Failed to seek to beginning of '", physPath->string(), "'.");
            return std::nullopt;
        }

        std::vector<std::byte> buffer(static_cast<size_t>(size));
        file.read(reinterpret_cast<char*>(buffer.data()), size);
        if (file.gcount() != static_cast<std::streamsize>(size))
        {
            LOGERROR("[FileSystem] Partial read of '", physPath->string(), "': expected ",
                static_cast<std::streamsize>(size), " bytes, got ", file.gcount(), ".");
            return std::nullopt;
        }
        return buffer;
    }

    std::optional<std::string> FileSystem::ReadTextFile(const std::string& virtualPath) const
    {
        auto bytes = ReadFile(virtualPath);
        if (!bytes)
            return std::nullopt;

        return std::string(reinterpret_cast<const char*>(bytes->data()), bytes->size());
    }

    std::unique_ptr<FileReader> FileSystem::OpenFile(const std::string& virtualPath) const
    {
        std::optional<std::string> relativeKey;
        if (const ArchiveMount* mount = FindArchive(virtualPath, relativeKey))
        {
            std::unique_ptr<FileReader> reader;
            if (relativeKey && !relativeKey->empty())
            {
                reader = mount->Archive->OpenReader(JoinKey(mount->Prefix, *relativeKey));
            }
            if (!reader)
            {
                LOGERROR("[FileSystem] Failed to open '", virtualPath, "' for reading: not in its archive.");
            }
            return reader;
        }

        const auto physPath = Resolve(virtualPath);
        if (!physPath)
        {
            LOGERROR("[FileSystem] Cannot resolve virtual path '", virtualPath, "' to open.");
            return nullptr;
        }
        std::unique_ptr<DiskFileReader> reader = DiskFileReader::Open(*physPath);
        if (!reader)
        {
            // The virtual path: a physical path's string() throws for characters outside the code page.
            LOGERROR("[FileSystem] Failed to open '", virtualPath, "' for reading.");
            return nullptr;
        }
        return reader;
    }

    bool FileSystem::WriteFile(const std::string& virtualPath,
                                const std::vector<std::byte>& data) const
    {
        std::optional<std::string> relativeKey;
        if (FindArchive(virtualPath, relativeKey))
        {
            LOGERROR("[FileSystem] Cannot write '", virtualPath, "': its mount is a read-only archive.");
            return false;
        }

        auto physPath = Resolve(virtualPath);
        if (!physPath)
        {
            LOGERROR("[FileSystem] Cannot resolve virtual path '", virtualPath, "' for writing.");
            return false;
        }

        std::error_code ec;
        std::filesystem::create_directories(physPath->parent_path(), ec);
        if (ec)
        {
            LOGERROR("[FileSystem] Failed to create directories for '", physPath->string(),
                "': ", ec.message());
            return false;
        }

        std::ofstream file(*physPath, std::ios::binary | std::ios::trunc);
        if (!file.is_open())
        {
            LOGERROR("[FileSystem] Failed to open '", physPath->string(), "' for writing.");
            return false;
        }

        file.write(reinterpret_cast<const char*>(data.data()),
                   static_cast<std::streamsize>(data.size()));
        return file.good();
    }

    bool FileSystem::WriteTextFile(const std::string& virtualPath, const std::string& text) const
    {
        const std::vector<std::byte> bytes(
            reinterpret_cast<const std::byte*>(text.data()),
            reinterpret_cast<const std::byte*>(text.data()) + text.size());
        return WriteFile(virtualPath, bytes);
    }

    bool FileSystem::Exists(const std::string& virtualPath) const
    {
        std::optional<std::string> relativeKey;
        if (const ArchiveMount* mount = FindArchive(virtualPath, relativeKey))
        {
            return relativeKey
                && (mount->Directories.contains(*relativeKey)
                    || (!relativeKey->empty() && mount->Archive->Find(JoinKey(mount->Prefix, *relativeKey))));
        }

        auto physPath = Resolve(virtualPath);
        if (!physPath)
            return false;
        return std::filesystem::exists(*physPath);
    }

    bool FileSystem::IsFile(const std::string& virtualPath) const
    {
        // Building the disk path throws for a name that is not text of the system's code page; that
        // is not a file, and no exception may leave the DLL.
        try
        {
            std::optional<std::string> relativeKey;
            if (const ArchiveMount* mount = FindArchive(virtualPath, relativeKey))
            {
                return relativeKey && !relativeKey->empty()
                    && mount->Archive->Find(JoinKey(mount->Prefix, *relativeKey)) != nullptr;
            }
            const auto      physPath = Resolve(virtualPath);
            std::error_code error;
            return physPath && std::filesystem::is_regular_file(*physPath, error);
        }
        catch (const std::exception&)
        {
            return false;
        }
    }

    std::optional<std::filesystem::file_time_type> FileSystem::GetWriteTime(const std::string& virtualPath) const
    {
        try
        {
            const auto physPath = Resolve(virtualPath);
            if (!physPath)
            {
                return std::nullopt;
            }
            std::error_code error;
            const auto      writeTime = std::filesystem::last_write_time(*physPath, error);
            if (error)
            {
                return std::nullopt;
            }
            return writeTime;
        }
        catch (const std::exception&)
        {
            return std::nullopt;
        }
    }

    std::optional<std::vector<DirectoryEntry>> FileSystem::ListDirectory(const std::string& virtualPath) const
    {
        std::optional<std::string> relativeKey;
        if (const ArchiveMount* mount = FindArchive(virtualPath, relativeKey))
        {
            const auto folder = relativeKey ? mount->Directories.find(*relativeKey) : mount->Directories.end();
            if (folder == mount->Directories.end())
            {
                return std::nullopt;
            }
            return folder->second;
        }

        const auto physPath = Resolve(virtualPath);
        std::error_code error;
        if (!physPath || !std::filesystem::is_directory(*physPath, error))
            return std::nullopt;

        // The non-throwing iterator calls, and each name converted on its own: one name outside the
        // code page skips that entry rather than throwing out of the DLL.
        std::vector<DirectoryEntry> entries;
        size_t                      skipped = 0;
        std::filesystem::directory_iterator item(*physPath, error);
        for (; !error && item != std::filesystem::directory_iterator(); item.increment(error))
        {
            std::error_code typeError;
            const bool      isDirectory = item->is_directory(typeError); // an unknown type lists as a file
            std::string     name;
            try
            {
                name = item->path().filename().string();
            }
            catch (const std::system_error&)
            {
                ++skipped;
                continue;
            }
            entries.push_back({ std::move(name), isDirectory });
        }
        if (error)
        {
            LOGWARNING("[FileSystem] Listing", virtualPath, "failed:", error.message());
            return std::nullopt;
        }
        if (skipped != 0)
        {
            LOGWARNING("[FileSystem]", virtualPath, "holds", skipped,
                       "entries whose names are outside the code page; they are not listed.");
        }

        std::sort(entries.begin(), entries.end(), ListedBefore);
        return entries;
    }

    std::optional<std::filesystem::path> FileSystem::ResolvePhysical(
        const std::string& virtualPath) const
    {
        return Resolve(virtualPath);
    }

    bool FileSystem::OwnsAlias(const std::string& alias) const
    {
        return m_MountPoints.contains(alias) || m_Archives.contains(alias);
    }

    bool FileSystem::OwnsPath(const std::string& virtualPath) const
    {
        auto parsed = ParseVirtualPath(virtualPath);
        if (!parsed)
            return false;
        return OwnsAlias(parsed->first);
    }

    const std::unordered_map<std::string, std::filesystem::path>& FileSystem:: GetMountPoints() const
    {
        return m_MountPoints;
    }

    std::vector<std::string> FileSystem::GetAliases() const
    {
        std::vector<std::string> aliases;
        aliases.reserve(m_MountPoints.size() + m_Archives.size());
        for (const auto& [alias, root] : m_MountPoints)
        {
            aliases.push_back(alias);
        }
        for (const auto& [alias, mount] : m_Archives)
        {
            aliases.push_back(alias);
        }
        std::sort(aliases.begin(), aliases.end());
        return aliases;
    }

    std::optional<std::pair<std::string, std::string>> FileSystem::ParseVirtualPath(const std::string& virtualPath)
    {
        const auto pos = virtualPath.find("://");
        if (pos == std::string::npos)
            return std::nullopt;

        return std::make_pair(
            virtualPath.substr(0, pos + 3),
            virtualPath.substr(pos + 3)
        );
    }

    std::optional<std::filesystem::path> FileSystem::Resolve(const std::string& virtualPath) const
    {
        auto parsed = ParseVirtualPath(virtualPath);
        if (!parsed)
            return std::nullopt;

        const auto it = m_MountPoints.find(parsed->first);
        if (it == m_MountPoints.end())
            return std::nullopt;

        return it->second / parsed->second;
    }

    const FileSystem::ArchiveMount* FileSystem::FindArchive(const std::string& virtualPath,
                                                            std::optional<std::string>& relativeKey) const
    {
        relativeKey.reset();
        const auto parsed = ParseVirtualPath(virtualPath);
        if (!parsed)
        {
            return nullptr;
        }
        const auto it = m_Archives.find(parsed->first);
        if (it == m_Archives.end())
        {
            return nullptr;
        }
        relativeKey = RelativeKey(parsed->second);
        return &it->second;
    }
}
