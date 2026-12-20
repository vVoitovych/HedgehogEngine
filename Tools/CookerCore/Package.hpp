#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <string>
#include <vector>

// Packaging a game (epic HE-290): everything that makes a project a playable folder but building
// the engine and running the result. Cooker.exe --package, PackageGame.bat (through it) and the
// Editor's Build Game share it. It logs nothing: problems come back as text.
namespace Cooker
{
    // What Game.exe loads from beside itself, copied from the binaries folder into the package
    // root. A new DLL the game links must be added here.
    inline constexpr std::array<const char*, 16> GAME_RUNTIME_FILES = {
        "Game.exe",           "glfw.dll",           "Logger.dll",        "Profiler.dll",
        "FileSystem.dll",     "HedgehogMath.dll",   "HedgehogCommon.dll", "ECS.dll",
        "EcsSerialization.dll", "ContentLoader.dll", "HedgehogSettings.dll", "HedgehogWindow.dll",
        "HedgehogAudio.dll",  "HedgehogPhysics.dll", "HedgehogNavigation.dll", "HedgehogEngine.dll",
    };

    // The engine's licence and the third-party notices, from the engine root: every game ships them.
    inline constexpr std::array<const char*, 2> LICENCE_FILES = { "LICENSE.txt", "THIRD_PARTY_NOTICES.md" };

    // The prefixes of the runtime files' and licences' CookFile::VirtualPath.
    constexpr const char* RUNTIME_PATH_PREFIX = "runtime:";
    constexpr const char* LICENCE_PATH_PREFIX = "licence:";

    struct ShaderCompileResult
    {
        size_t                   Compiled = 0;
        std::vector<std::string> Errors;   // a source that does not compile
        std::vector<std::string> Warnings; // no glslc: shaders packaged as last compiled
    };

    // Compiles every stale engine shader (under <engineRoot>/HedgehogEngine/HedgehogRenderer/
    // assets/Shaders) with glslc, by default <engineRoot>/ThirdParty/glslc/glslc.exe. An engine
    // without the sources (a package) compiles nothing; one without glslc gives a warning.
    [[nodiscard]] ShaderCompileResult CompileEngineShaders(const std::filesystem::path& engineRoot,
                                                           const std::filesystem::path& glslc = {});

    struct PackageDesc
    {
        std::filesystem::path    ProjectRoot; // the folder holding Project.yaml
        std::filesystem::path    EngineRoot;  // the engine the game is built with
        std::filesystem::path    OutDir;      // the package folder
        std::filesystem::path    BinariesDir; // Game.exe and the runtime DLLs
        std::vector<std::string> ExtraScenes; // virtual paths cooked beside the startup scene
        std::filesystem::path    Glslc;       // empty: the engine's own
        bool                     AllScenes = false; // every scene of Assets/Scenes too (ListProjectScenes)
        bool                     CompressTextures = true; // a DDS sibling for every material and terrain map
        // Content goes into OutDir/Game.hpak, not loose: it is cooked incrementally into
        // PackageStagingDir(OutDir) (holding its own manifest), then packed. Runtime files and
        // licences stay loose.
        bool                     Pack = true; // false: content ships loose (--no-pack), for debugging a package
    };

    struct PackageResult
    {
        size_t                   Files           = 0; // in the package, the manifest left out
        size_t                   Copied          = 0;
        size_t                   Unchanged       = 0;
        size_t                   Removed         = 0; // with Pack, these three add up the staging folder and OutDir
        size_t                   ShadersCompiled = 0;
        size_t                   TexturesCompressed = 0;
        bool                     ArchiveWritten = false; // Pack only: Game.hpak was (re)written this time
        std::vector<std::string> Errors; // empty when the package is complete
        std::vector<std::string> Warnings;
    };

    // Makes OutDir a playable game: compiles stale engine shaders, builds the cook plan with
    // GAME_RUNTIME_FILES from BinariesDir and LICENCE_FILES from EngineRoot added (a missing one is
    // an error naming it), cooks it incrementally (the manifest covers every file, so a second
    // package copies only what changed and removes what is gone), then refuses a package holding
    // anything FindForbiddenPackageFiles finds. Any error before the cook leaves OutDir as it was.
    //
    // With Pack, content is cooked into PackageStagingDir(OutDir) and Game.hpak is written from it
    // unless the archive is already the one last written from the staging folder as it is now (a stamp
    // there records that archive's size and the staging manifest's hash). The archive is written
    // before the runtime files are cooked, so a failed write leaves a loose package playable. Files an
    // earlier loose package left are then removed through its manifest, with the folders that emptied;
    // no other file or folder is touched. OutDir may then hold only the runtime files, the licences,
    // Game.hpak, the manifest and Game.exe's Logs folder; any other file fails the package.
    // Without Pack, a successful package removes a Game.hpak an earlier packed one left.
    [[nodiscard]] PackageResult PackageGame(const PackageDesc& desc);

    // Where a packed package's content is cooked before it is packed: a folder beside outDir, named
    // after it with ".cook" added (Build/Game -> Build/Game.cook). Absolute; empty for a drive root,
    // which has nowhere beside it.
    [[nodiscard]] std::filesystem::path PackageStagingDir(const std::filesystem::path& outDir);

    // Files under outDir no game may ship: the editor, the Cooker, a test executable, debug files
    // (.pdb, .ilk), static libraries, DialogueWindows.dll, anything named imgui, and GLSL sources.
    [[nodiscard]] std::vector<std::filesystem::path> FindForbiddenPackageFiles(const std::filesystem::path& outDir);
}
