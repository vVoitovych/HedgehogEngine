#pragma once

#include "FileSystemApi.hpp"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace FS
{
    class FileSystem;
    class FileSystemManager;
    class PackArchive;

    // Where save games live: a per-user folder outside the project, mounted as saves://.
    inline constexpr const char* SAVES_ALIAS = "saves://";

    // The player's own preferences (display, audio), a per-user folder mounted as player://.
    inline constexpr const char* PLAYER_ALIAS = "player://";

    // The project's own files (Project.yaml, its settings), mounted at the project root.
    inline constexpr const char* PROJECT_ALIAS = "project://";

    // The game's assets, mounted at the project's Assets/ folder.
    inline constexpr const char* ASSETS_ALIAS = "assets://";

    // The engine's own runtime content (default meshes and textures, the base script, the editor
    // font), at Content/ under the engine root: engine://Content/...
    inline constexpr const char* ENGINE_CONTENT_PREFIX = "engine://Content/";

    // A component's asset path as a virtual path: one naming a mount ("engine://Content/a.obj")
    // is kept, any other ("Models\a.obj", "Models/a.obj") goes under assets://.
    FILE_SYSTEM_API std::string ToAssetVirtualPath(const std::string& path);

    // The key one asset file is known by, however a component or material spells it: backslashes as
    // slashes, "." segments and repeated slashes folded, "assets://" dropped (a path without a mount
    // is under it) and any other mount kept, case kept. "Models\a.png", "assets://Models/./a.png"
    // and "Models//a.png" are all "Models/a.png"; "engine://Content\a.png" is
    // "engine://Content/a.png". ToAssetVirtualPath of the key names the file.
    FILE_SYSTEM_API std::string MakeAssetKey(const std::string& path);

    // The file that marks a project's root: the repository in a dev tree, the folder of a packaged game.
    inline constexpr const char* PROJECT_FILE_NAME = "Project.yaml";

    // The file that marks the engine's root in a dev tree (the repository). A packaged game needs
    // none: its executable sits at the package's root.
    inline constexpr const char* ENGINE_ROOT_MARKER = "Engine.yaml";

    // Returns the directory containing the running executable.
    // Only implemented on Windows; calls GetModuleFileNameA internally.
    FILE_SYSTEM_API std::filesystem::path GetExecutableDirectory();

    // The nearest of start and its ancestors holding the regular file relativeFile, or nullopt.
    FILE_SYSTEM_API std::optional<std::filesystem::path> FindAncestorHolding(const std::filesystem::path& start,
                                                                             const std::filesystem::path& relativeFile);

    // The nearest of start and its ancestors that holds PROJECT_FILE_NAME, or start itself when
    // none does.
    FILE_SYSTEM_API std::filesystem::path FindProjectRoot(const std::filesystem::path& start);

    // The nearest of start and its ancestors that holds ENGINE_ROOT_MARKER, or start itself when
    // none does.
    FILE_SYSTEM_API std::filesystem::path FindEngineRoot(const std::filesystem::path& start);

    // The engine:// root: the directory SetEngineRootDirectory named, else FindEngineRoot of the
    // executable's directory, which finds the repository from Binaries/<Platform>/<Config>/ and
    // falls back to the executable's directory (a packaged game's own folder).
    FILE_SYSTEM_API std::filesystem::path GetEngineRootDirectory();

    // Overrides GetEngineRootDirectory for the rest of the process; call it before the engine is
    // built. An empty path clears the override.
    FILE_SYSTEM_API void SetEngineRootDirectory(const std::filesystem::path& root);

    // The sample project a dev tree opens when none is named, relative to the engine root.
    inline constexpr const char* DEFAULT_PROJECT_DIRECTORY = "Projects/FeatureTest";

    // The project a program in executableDirectory plays when none is named: the nearest folder
    // at or above it holding PROJECT_FILE_NAME (a package's own folder), else
    // <engineRoot>/DEFAULT_PROJECT_DIRECTORY when it holds one (the dev tree's sample), else
    // engineRoot.
    FILE_SYSTEM_API std::filesystem::path FindDefaultProjectRoot(const std::filesystem::path& executableDirectory,
                                                                 const std::filesystem::path& engineRoot);

    // The project:// root: the directory SetProjectRootDirectory named, else
    // FindDefaultProjectRoot of the executable's directory and the engine root. A package is
    // both roots; in a dev tree the project is Projects/FeatureTest under the engine root.
    FILE_SYSTEM_API std::filesystem::path GetProjectRootDirectory();

    // Overrides GetProjectRootDirectory for the rest of the process (an opened project); call it
    // before the engine is built. An empty path clears the override.
    FILE_SYSTEM_API void SetProjectRootDirectory(const std::filesystem::path& root);

    // The archive a packaged game carries its content in, beside its executable.
    inline constexpr const char* PACKAGE_ARCHIVE_NAME = "Game.hpak";

    // Where the engine's shaders live, relative to the engine root (and to a package archive's root).
    inline constexpr const char* SHADERS_DIRECTORY = "HedgehogEngine/HedgehogRenderer/assets/Shaders";

    // Makes archive the package the rest of the process reads from; call it on the main thread before the engine
    // is built (it is not synchronised, like the root overrides).
    // While it is set, MountEngineFiles mounts from it, and GetEngineRootDirectory and
    // GetProjectRootDirectory give the executable's directory unless overridden (a package needs no
    // Engine.yaml or Project.yaml on disk, and never finds a repository's above it). nullptr clears it.
    FILE_SYSTEM_API void SetPackageArchive(std::shared_ptr<const PackArchive> archive);

    // The archive SetPackageArchive named, or nullptr.
    [[nodiscard]] FILE_SYSTEM_API std::shared_ptr<const PackArchive> GetPackageArchive();

    // Mounts engine://, project://, assets:// (the project's Assets/) and shaders:// in fileSystem: from the
    // package archive while one is set (engine:// and project:// at its root), else from
    // GetEngineRootDirectory and GetProjectRootDirectory. An explicit root override wins over the archive:
    // SetProjectRootDirectory mounts project:// and assets:// from that folder, SetEngineRootDirectory
    // engine:// and shaders://. False, logged with the aliases that failed, when any mount fails.
    [[nodiscard]] FILE_SYSTEM_API bool MountEngineFiles(FileSystem& fileSystem);

    // Mounts project:// alone, as MountEngineFiles would, for reading the project before the engine exists.
    [[nodiscard]] FILE_SYSTEM_API bool MountProjectFiles(FileSystem& fileSystem);

    // %LOCALAPPDATA%; nullopt, logged, when it is not set (or off Windows).
    FILE_SYSTEM_API std::optional<std::filesystem::path> GetLocalAppDataDirectory();

    // <localAppData>/HedgehogEngine/Editor: the editor's per-user state (layout, recent projects).
    FILE_SYSTEM_API std::filesystem::path MakeEditorUserDirectory(const std::filesystem::path& localAppData);

    // MakeEditorUserDirectory under %LOCALAPPDATA%; nullopt, logged, when it is not set.
    FILE_SYSTEM_API std::optional<std::filesystem::path> GetEditorUserDirectory();

    // <localAppData>/HedgehogEngine/<projectName>/Saves, and its Editor subfolder for the editor's
    // play sessions, so they never overwrite a shipped game's saves. nullopt for a projectName
    // that is not one plain folder name (empty, ".", "..", or holding a slash, colon or other
    // character a folder name cannot take).
    FILE_SYSTEM_API std::optional<std::filesystem::path>
        MakeSavesDirectory(const std::filesystem::path& localAppData, const std::string& projectName, bool editor);

    // MakeSavesDirectory under %LOCALAPPDATA%; nullopt, logged, when it is not set.
    FILE_SYSTEM_API std::optional<std::filesystem::path> GetSavesDirectory(const std::string& projectName, bool editor);

    // Creates directory if needed and mounts it as saves:// in manager. False, logged, when it
    // cannot be created or saves:// is already mounted.
    FILE_SYSTEM_API bool MountSaves(FileSystemManager& manager, const std::filesystem::path& directory);

    // <localAppData>/HedgehogEngine/<projectName>/Player, and its Editor subfolder so Play in the
    // editor never rewrites a shipped game's preferences. nullopt for a projectName as for saves.
    [[nodiscard]] FILE_SYSTEM_API std::optional<std::filesystem::path>
        MakePlayerDirectory(const std::filesystem::path& localAppData, const std::string& projectName, bool editor);

    // MakePlayerDirectory under %LOCALAPPDATA%; nullopt, logged, when it is not set.
    [[nodiscard]] FILE_SYSTEM_API std::optional<std::filesystem::path>
        GetPlayerDirectory(const std::string& projectName, bool editor);

    // Creates directory if needed and mounts it as player:// in manager. False, logged, when it
    // cannot be created or player:// is already mounted.
    [[nodiscard]] FILE_SYSTEM_API bool MountPlayer(FileSystemManager& manager, const std::filesystem::path& directory);
}
