#include "HedgehogRenderer/Graph/GraphAssetLibrary.hpp"

#include "HedgehogRenderer/Graph/GraphAssetParser.hpp"
#include "HedgehogRenderer/Graph/GraphReference.hpp"
#include "HedgehogRenderer/Graph/GraphInstantiator.hpp"

#include "FileSystem/api/FileSystem.hpp"
#include "FileSystem/api/FileSystemManager.hpp"
#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <fstream>
#include <sstream>

namespace Renderer
{
    namespace
    {
        constexpr const char* GRAPH_EXTENSION = ".graph";

        // Names before file references, each group in string order.
        bool ListedBefore(const std::string& a, const std::string& b)
        {
            const bool aIsFile = ClassifyGraphReference(a) == GraphReferenceKind::File;
            const bool bIsFile = ClassifyGraphReference(b) == GraphReferenceKind::File;
            return aIsFile != bIsFile ? !aIsFile : a < b;
        }

        std::optional<std::string> ReadFile(const std::filesystem::path& file)
        {
            std::ifstream in(file, std::ios::binary);
            if (!in)
                return std::nullopt;
            std::ostringstream content;
            content << in.rdbuf();
            return content.str();
        }

        template<typename ErrorList>
        std::string JoinMessages(const ErrorList& errors)
        {
            std::string joined;
            for (const auto& error : errors)
                joined += "\n  " + error.Message;
            return joined;
        }
    }

    GraphAssetLibrary::Entry& GraphAssetLibrary::Emplace(const std::string& name)
    {
        const auto [position, inserted] = m_Entries.try_emplace(name);
        if (inserted)
            m_Names.insert(std::upper_bound(m_Names.begin(), m_Names.end(), name, ListedBefore), name);
        return position->second;
    }

    bool GraphAssetLibrary::Register(const std::string& name, const std::filesystem::path& file)
    {
        Entry& entry        = Emplace(name);
        entry.File          = file;
        entry.VirtualPath.clear();
        entry.Files         = nullptr;
        entry.LastWriteTime = CurrentWriteTime(entry);
        return Load(name, entry);
    }

    bool GraphAssetLibrary::RegisterMounted(const std::string& name, const std::string& virtualPath,
                                            const FS::FileSystemManager& files)
    {
        Entry& entry        = Emplace(name);
        entry.File.clear();
        entry.VirtualPath   = virtualPath;
        entry.Files         = &files;
        entry.LastWriteTime = CurrentWriteTime(entry);
        return Load(name, entry);
    }

    std::optional<std::filesystem::file_time_type> GraphAssetLibrary::CurrentWriteTime(const Entry& entry) const
    {
        if (entry.Files)
            return entry.Files->GetWriteTime(entry.VirtualPath);
        std::error_code error;
        const auto      writeTime = std::filesystem::last_write_time(entry.File, error);
        return error ? std::nullopt : std::optional(writeTime);
    }

    bool GraphAssetLibrary::RegisterDirectory(const std::filesystem::path& directory)
    {
        std::error_code error;
        if (!std::filesystem::is_directory(directory, error))
            return false;

        m_MountedDirectory.clear();
        m_DirectoryFiles = nullptr;
        m_Directory      = directory;
        const auto writeTime = std::filesystem::last_write_time(directory, error);
        m_DirectoryWriteTime = error ? std::nullopt : std::optional(writeTime);
        RegisterNewDirectoryFiles();
        return true;
    }

    bool GraphAssetLibrary::RegisterMountedDirectory(const std::string& virtualDirectory,
                                                     const FS::FileSystemManager& files)
    {
        if (!files.ListDirectory(virtualDirectory))
            return false;

        m_Directory.clear();
        m_MountedDirectory   = virtualDirectory;
        m_DirectoryFiles     = &files;
        m_DirectoryWriteTime = files.GetWriteTime(virtualDirectory);
        RegisterNewMountedDirectoryFiles();
        return true;
    }

    std::vector<std::string> GraphAssetLibrary::RegisterNewDirectoryFiles()
    {
        // The non-throwing iterator calls, and each name converted on its own: a file named outside the
        // code page is skipped (a graph is known by an ASCII name) rather than throwing out of a frame.
        std::vector<std::string> loaded;
        std::error_code          error;
        size_t                   skipped = 0;
        std::filesystem::directory_iterator item(m_Directory, error);
        for (; !error && item != std::filesystem::directory_iterator(); item.increment(error))
        {
            const std::filesystem::path& file = item->path();
            std::error_code              typeError;
            if (!item->is_regular_file(typeError) || file.extension() != GRAPH_EXTENSION)
            {
                continue;
            }
            std::string name;
            std::string source;
            try
            {
                name   = file.stem().string();
                source = file.string();
            }
            catch (const std::system_error&)
            {
                ++skipped;
                continue;
            }
            if (m_Entries.contains(name))
            {
                continue;
            }
            if (Register(name, file))
            {
                LOGINFO("Registered graph '", name, "' from ", source);
                loaded.push_back(name);
            }
        }
        if (skipped != 0)
        {
            const std::u8string folder = m_Directory.u8string(); // UTF-8 never fails to convert
            LOGWARNING("[RenderGraph]", skipped, "graph files in",
                       std::string(reinterpret_cast<const char*>(folder.data()), folder.size()),
                       "are named outside the code page and are skipped.");
        }
        return loaded;
    }

    std::vector<std::string> GraphAssetLibrary::RegisterNewMountedDirectoryFiles()
    {
        std::vector<std::string> loaded;
        const auto listing = m_DirectoryFiles->ListDirectory(m_MountedDirectory);
        if (!listing)
            return loaded;

        const std::string_view extension = GRAPH_EXTENSION;
        const std::string      folder    = m_MountedDirectory.ends_with('/') ? m_MountedDirectory
                                                                             : m_MountedDirectory + "/";
        for (const FS::DirectoryEntry& item : *listing)
        {
            if (item.IsDirectory || item.Name.size() <= extension.size() || !item.Name.ends_with(extension))
                continue;
            const std::string name = item.Name.substr(0, item.Name.size() - extension.size());
            if (m_Entries.contains(name))
                continue;
            const std::string virtualPath = folder + item.Name;
            if (RegisterMounted(name, virtualPath, *m_DirectoryFiles))
            {
                LOGINFO("Registered graph '", name, "' from ", virtualPath);
                loaded.push_back(name);
            }
        }
        return loaded;
    }

    std::vector<std::string> GraphAssetLibrary::Poll()
    {
        std::vector<std::string> reloaded;
        if (!m_Directory.empty() || m_DirectoryFiles)
        {
            std::optional<std::filesystem::file_time_type> writeTime;
            if (m_DirectoryFiles)
            {
                writeTime = m_DirectoryFiles->GetWriteTime(m_MountedDirectory);
            }
            else
            {
                std::error_code error;
                const auto      time = std::filesystem::last_write_time(m_Directory, error);
                if (!error)
                    writeTime = time;
            }
            if (writeTime && writeTime != m_DirectoryWriteTime)
            {
                m_DirectoryWriteTime = writeTime;
                reloaded = m_DirectoryFiles ? RegisterNewMountedDirectoryFiles() : RegisterNewDirectoryFiles();
            }
        }

        for (auto& [name, entry] : m_Entries)
        {
            const std::optional<std::filesystem::file_time_type> writeTime = CurrentWriteTime(entry);
            // A file briefly missing mid-save is not a change; the next Poll() sees the new one.
            if (!writeTime || writeTime == entry.LastWriteTime)
                continue;

            entry.LastWriteTime = writeTime;
            if (Load(name, entry))
                reloaded.push_back(name);
        }
        return reloaded;
    }

    const GraphAsset* GraphAssetLibrary::FindOrLoad(std::string_view reference, const VirtualPathResolver& resolveVirtual)
    {
        const std::string key = NormalizeGraphReference(reference);
        if (m_Entries.contains(key) || ClassifyGraphReference(key) == GraphReferenceKind::Name)
            return Find(key);

        // The key is only for lookup; the file keeps the caller's spelling, drive letter included.
        std::optional<std::filesystem::path> file;
        if (!IsVirtualGraphPath(key))
            file = std::filesystem::path(std::string(reference));
        else if (resolveVirtual)
            file = resolveVirtual(key);

        std::error_code error;
        if (!file || !std::filesystem::is_regular_file(*file, error))
        {
            m_MissingFiles[key] = "graph file '" + key + "' does not exist";
            return nullptr;
        }
        m_MissingFiles.erase(key);
        (void)Register(key, *file); // a failed first load is recorded for GetLastError()
        return Find(key);
    }

    const GraphAsset* GraphAssetLibrary::FindOrLoad(std::string_view reference, const FS::FileSystemManager& files)
    {
        const std::string key = NormalizeGraphReference(reference);
        if (m_Entries.contains(key) || ClassifyGraphReference(key) == GraphReferenceKind::Name)
            return Find(key);
        if (!IsVirtualGraphPath(key))
            return FindOrLoad(reference, VirtualPathResolver{});

        if (!files.IsFile(key))
        {
            m_MissingFiles[key] = "graph file '" + key + "' does not exist";
            return nullptr;
        }
        m_MissingFiles.erase(key);
        (void)RegisterMounted(key, key, files); // a failed first load is recorded for GetLastError()
        return Find(key);
    }

    const GraphAsset* GraphAssetLibrary::Find(std::string_view reference) const
    {
        const auto it = m_Entries.find(NormalizeGraphReference(reference));
        return it != m_Entries.end() && it->second.KnownGood ? &*it->second.KnownGood : nullptr;
    }

    std::filesystem::path GraphAssetLibrary::GetFile(std::string_view reference) const
    {
        const auto it = m_Entries.find(NormalizeGraphReference(reference));
        if (it == m_Entries.end())
            return {};
        if (!it->second.Files)
            return it->second.File;
        return it->second.Files->ResolvePhysical(it->second.VirtualPath).value_or(std::filesystem::path{});
    }

    std::string_view GraphAssetLibrary::GetLastError(std::string_view reference) const
    {
        const std::string key = NormalizeGraphReference(reference);
        if (const auto it = m_Entries.find(key); it != m_Entries.end())
            return it->second.LastError;
        const auto missing = m_MissingFiles.find(key);
        return missing != m_MissingFiles.end() ? std::string_view(missing->second) : std::string_view{};
    }

    bool GraphAssetLibrary::Load(const std::string& name, Entry& entry) const
    {
        // entry.File converts: every Register caller built it from a string, or converted it first.
        const std::string source = entry.Files ? entry.VirtualPath : entry.File.string();
        const std::string label  = "graph '" + name + "' (" + source + ")";
        const char* const fallback = entry.KnownGood ? "; keeping the last known-good version"
                                                     : "; no known-good version to fall back to";

        const std::optional<std::string> text =
            entry.Files ? entry.Files->ReadTextFile(entry.VirtualPath) : ReadFile(entry.File);
        if (!text)
        {
            entry.LastError = label + ": cannot be read" + fallback;
            LOGERROR(entry.LastError);
            return false;
        }

        const GraphAssetParseResult parsed = GraphAssetParser{}.Parse(*text);
        if (!parsed.Success)
        {
            entry.LastError = label + " is malformed" + fallback + ":" + JoinMessages(parsed.Errors);
            LOGERROR(entry.LastError);
            return false;
        }

        const GraphInstantiationResult validated = GraphInstantiator(m_Registry).Validate(parsed.Asset);
        if (!validated.Success)
        {
            entry.LastError = label + " is invalid" + fallback + ":" + JoinMessages(validated.Errors);
            LOGERROR(entry.LastError);
            return false;
        }

        entry.KnownGood = parsed.Asset;
        entry.LastError.clear();
        return true;
    }
}
