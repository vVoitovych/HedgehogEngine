#include "FileSystem/api/PathUtils.hpp"
#include "FileSystem/api/FileSystem.hpp"
#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/api/PackArchive.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <cassert>
#include <cstdlib>
#include <memory>
#include <string_view>

#ifdef _WIN32
#include <Windows.h>
#endif

namespace FS
{
    std::filesystem::path GetExecutableDirectory()
    {
#ifdef _WIN32
        char buffer[MAX_PATH];
        const DWORD len = GetModuleFileNameA(nullptr, buffer, MAX_PATH);
        assert(len > 0 && len < MAX_PATH && "GetModuleFileNameA failed or path truncated");
        return std::filesystem::path(buffer).parent_path();
#else
        assert(false && "GetExecutableDirectory is not implemented on this platform.");
        return {};
#endif
    }

    namespace
    {
        std::filesystem::path& EngineRootOverride()
        {
            static std::filesystem::path root;
            return root;
        }

        std::filesystem::path& ProjectRootOverride()
        {
            static std::filesystem::path root;
            return root;
        }

        std::shared_ptr<const PackArchive>& PackageArchive()
        {
            static std::shared_ptr<const PackArchive> archive;
            return archive;
        }
    }

    std::string ToAssetVirtualPath(const std::string& path)
    {
        return path.find("://") == std::string::npos ? ASSETS_ALIAS + path : path;
    }

    std::string MakeAssetKey(const std::string& path)
    {
        // The mount, kept unless it is assets://, then the path's segments.
        const size_t mountEnd = path.find("://");
        const size_t rootEnd  = mountEnd == std::string::npos ? 0 : mountEnd + 3;
        std::string  key      = path.substr(0, rootEnd) == ASSETS_ALIAS ? std::string() : path.substr(0, rootEnd);

        const size_t prefix = key.size();
        size_t       start  = rootEnd;
        while (start <= path.size())
        {
            size_t end = path.find_first_of("/\\", start);
            if (end == std::string::npos)
                end = path.size();
            const std::string_view segment(path.data() + start, end - start);
            if (!segment.empty() && segment != ".")
            {
                if (key.size() > prefix)
                    key += '/';
                key += segment;
            }
            start = end + 1;
        }
        return key;
    }

    std::optional<std::filesystem::path> FindAncestorHolding(const std::filesystem::path& start,
                                                             const std::filesystem::path& relativeFile)
    {
        std::error_code error;
        for (std::filesystem::path directory = start; !directory.empty(); directory = directory.parent_path())
        {
            if (std::filesystem::is_regular_file(directory / relativeFile, error))
                return directory;
            if (directory == directory.parent_path())
                break;
        }
        return std::nullopt;
    }

    std::filesystem::path FindProjectRoot(const std::filesystem::path& start)
    {
        return FindAncestorHolding(start, PROJECT_FILE_NAME).value_or(start);
    }

    std::filesystem::path FindEngineRoot(const std::filesystem::path& start)
    {
        return FindAncestorHolding(start, ENGINE_ROOT_MARKER).value_or(start);
    }

    std::filesystem::path GetEngineRootDirectory()
    {
        if (!EngineRootOverride().empty())
            return EngineRootOverride();
        if (PackageArchive())
            return GetExecutableDirectory();
        return FindEngineRoot(GetExecutableDirectory());
    }

    void SetEngineRootDirectory(const std::filesystem::path& root) { EngineRootOverride() = root; }

    std::filesystem::path FindDefaultProjectRoot(const std::filesystem::path& executableDirectory,
                                                 const std::filesystem::path& engineRoot)
    {
        if (const auto found = FindAncestorHolding(executableDirectory, PROJECT_FILE_NAME))
            return *found;
        const std::filesystem::path sample = engineRoot / DEFAULT_PROJECT_DIRECTORY;
        std::error_code             error;
        if (std::filesystem::is_regular_file(sample / PROJECT_FILE_NAME, error))
            return sample.lexically_normal();
        return engineRoot;
    }

    std::filesystem::path GetProjectRootDirectory()
    {
        if (!ProjectRootOverride().empty())
            return ProjectRootOverride();
        if (PackageArchive())
            return GetExecutableDirectory();
        return FindDefaultProjectRoot(GetExecutableDirectory(), GetEngineRootDirectory());
    }

    void SetProjectRootDirectory(const std::filesystem::path& root) { ProjectRootOverride() = root; }

    void SetPackageArchive(std::shared_ptr<const PackArchive> archive) { PackageArchive() = std::move(archive); }

    std::shared_ptr<const PackArchive> GetPackageArchive() { return PackageArchive(); }

    bool MountEngineFiles(FileSystem& fileSystem)
    {
        // A package archive holds the package's folder: the engine's files and the project's at its root. An
        // explicit root override wins over it, for the mounts as for the root functions.
        const std::shared_ptr<const PackArchive> archive            = PackageArchive();
        const bool                               engineFromArchive  = archive && EngineRootOverride().empty();
        const bool                               projectFromArchive = archive && ProjectRootOverride().empty();
        const std::filesystem::path              engineRoot         = GetEngineRootDirectory();
        const std::filesystem::path              projectRoot        = GetProjectRootDirectory();

        std::string failed;
        const auto  mount = [&](const char* alias, bool fromArchive, const char* prefix,
                               const std::filesystem::path& folder)
        {
            const bool mounted = fromArchive ? fileSystem.RegisterArchive(alias, archive, prefix)
                                             : fileSystem.RegisterPath(alias, folder);
            if (!mounted)
            {
                failed += failed.empty() ? alias : std::string(", ") + alias;
            }
        };
        mount("engine://", engineFromArchive, "", engineRoot);
        mount(PROJECT_ALIAS, projectFromArchive, "", projectRoot);
        mount(ASSETS_ALIAS, projectFromArchive, "Assets", projectRoot / "Assets");
        mount("shaders://", engineFromArchive, SHADERS_DIRECTORY, engineRoot / SHADERS_DIRECTORY);
        if (!failed.empty())
        {
            LOGERROR("[FileSystem] The engine's mounts", failed, "failed; file I/O will be broken.");
        }
        return failed.empty();
    }

    bool MountProjectFiles(FileSystem& fileSystem)
    {
        const std::shared_ptr<const PackArchive> archive = PackageArchive();
        if (archive && ProjectRootOverride().empty())
        {
            return fileSystem.RegisterArchive(PROJECT_ALIAS, archive);
        }
        return fileSystem.RegisterPath(PROJECT_ALIAS, GetProjectRootDirectory());
    }

    std::optional<std::filesystem::path> GetLocalAppDataDirectory()
    {
#ifdef _WIN32
        char*  value  = nullptr;
        size_t length = 0;
        if (_dupenv_s(&value, &length, "LOCALAPPDATA") != 0 || value == nullptr)
        {
            LOGERROR("GetLocalAppDataDirectory: LOCALAPPDATA is not set.");
            return std::nullopt;
        }
        const std::filesystem::path localAppData(value);
        std::free(value);
        return localAppData;
#else
        LOGERROR("GetLocalAppDataDirectory is not implemented on this platform.");
        return std::nullopt;
#endif
    }

    std::filesystem::path MakeEditorUserDirectory(const std::filesystem::path& localAppData)
    {
        return localAppData / "HedgehogEngine" / "Editor";
    }

    std::optional<std::filesystem::path> GetEditorUserDirectory()
    {
        if (const auto localAppData = GetLocalAppDataDirectory())
            return MakeEditorUserDirectory(*localAppData);
        return std::nullopt;
    }

    namespace
    {
        std::optional<std::filesystem::path> MakeProjectUserDirectory(const std::filesystem::path& localAppData,
                                                                      const std::string&           projectName,
                                                                      const char*                  folder,
                                                                      bool                         editor)
        {
            constexpr std::string_view FORBIDDEN = "<>:\"/\\|?*";
            if (projectName.empty() || projectName == "." || projectName == ".." ||
                projectName.find_first_of(FORBIDDEN) != std::string::npos ||
                std::any_of(projectName.begin(), projectName.end(),
                            [](char c) { return static_cast<unsigned char>(c) < 0x20; }))
            {
                return std::nullopt;
            }

            std::filesystem::path directory = localAppData / "HedgehogEngine" / projectName / folder;
            if (editor)
            {
                directory /= "Editor";
            }
            return directory;
        }

        bool MountDirectory(FileSystemManager&           manager,
                            const char*                  alias,
                            const std::filesystem::path& directory,
                            const char*                  caller)
        {
            std::error_code error;
            std::filesystem::create_directories(directory, error);
            if (error)
            {
                LOGERROR(caller, ": cannot create", directory.string(), ":", error.message());
                return false;
            }
            auto fileSystem = std::make_unique<FileSystem>();
            if (!fileSystem->RegisterPath(alias, directory))
            {
                return false;
            }
            return manager.Register(std::move(fileSystem));
        }
    }

    std::optional<std::filesystem::path>
        MakeSavesDirectory(const std::filesystem::path& localAppData, const std::string& projectName, bool editor)
    {
        return MakeProjectUserDirectory(localAppData, projectName, "Saves", editor);
    }

    std::optional<std::filesystem::path> GetSavesDirectory(const std::string& projectName, bool editor)
    {
        if (const auto localAppData = GetLocalAppDataDirectory())
        {
            return MakeSavesDirectory(*localAppData, projectName, editor);
        }
        return std::nullopt;
    }

    bool MountSaves(FileSystemManager& manager, const std::filesystem::path& directory)
    {
        return MountDirectory(manager, SAVES_ALIAS, directory, "MountSaves");
    }

    std::optional<std::filesystem::path>
        MakePlayerDirectory(const std::filesystem::path& localAppData, const std::string& projectName, bool editor)
    {
        return MakeProjectUserDirectory(localAppData, projectName, "Player", editor);
    }

    std::optional<std::filesystem::path> GetPlayerDirectory(const std::string& projectName, bool editor)
    {
        if (const auto localAppData = GetLocalAppDataDirectory())
        {
            return MakePlayerDirectory(*localAppData, projectName, editor);
        }
        return std::nullopt;
    }

    bool MountPlayer(FileSystemManager& manager, const std::filesystem::path& directory)
    {
        return MountDirectory(manager, PLAYER_ALIAS, directory, "MountPlayer");
    }
}
