// Game.exe: runs a project's startup scene in Play mode, with no editor and no ImGui.
//
//   Game.exe [--frames N] [--project <folder or Project.yaml>]
//
// A Game.hpak beside the executable is the whole game: engine and project content come from it
// alone, a present but unreadable archive ends the game, and --project is refused beside it.
// Without one, the project is the nearest Project.yaml above the executable (the repository in a
// dev tree, the game's own folder once packaged), or the one --project names. Its window opens as the
// project describes, and its startup scene plays until the window closes or N frames have run.
// Exits nonzero when the game cannot start or, in a build with Vulkan validation, on any
// validation error.

#include "HedgehogRuntime/api/GameRuntime.hpp"
#include "HedgehogRenderer/Renderer.hpp"

#include "FileSystem/api/PackArchive.hpp"
#include "FileSystem/api/PathUtils.hpp"

#include "Logger/api/Logger.hpp"

#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>

namespace
{
    struct GameArguments
    {
        uint32_t                             Frames = 0; // 0: until the window closes
        std::optional<std::filesystem::path> Project;
        bool                                 Valid = true;
    };

    GameArguments ParseArguments(int argc, char* argv[])
    {
        GameArguments arguments;
        for (int i = 1; i < argc; ++i)
        {
            const bool hasValue = i + 1 < argc;
            if (std::strcmp(argv[i], "--frames") == 0 && hasValue)
            {
                char*               end    = nullptr;
                const unsigned long frames = std::strtoul(argv[i + 1], &end, 10);
                if (end == argv[i + 1] || *end != '\0' || frames == 0)
                {
                    LOGERROR("Game: --frames takes a positive number, not '", argv[i + 1], "'.");
                    arguments.Valid = false;
                }
                arguments.Frames = static_cast<uint32_t>(frames);
                ++i;
            }
            else if (std::strcmp(argv[i], "--project") == 0 && hasValue)
            {
                arguments.Project = std::filesystem::path(argv[i + 1]);
                ++i;
            }
            else
            {
                LOGERROR("Game: unknown argument '", argv[i], "'. Usage: Game.exe [--frames N] [--project <folder>]");
                arguments.Valid = false;
            }
        }
        return arguments;
    }

    // The folder holding the project: --project names it or its Project.yaml.
    std::optional<std::filesystem::path> ProjectRoot(const std::filesystem::path& project)
    {
        std::error_code             error;
        const std::filesystem::path absolute = std::filesystem::absolute(project, error);
        const std::filesystem::path root =
            absolute.filename() == FS::PROJECT_FILE_NAME ? absolute.parent_path() : absolute;
        if (!std::filesystem::is_regular_file(root / FS::PROJECT_FILE_NAME, error))
            return std::nullopt;
        return root;
    }

    // Opens the Game.hpak beside the executable and makes it the package everything is read from. False,
    // logged, when one is there but cannot be used; true when there is none.
    bool UsePackageArchive(const GameArguments& arguments)
    {
        const std::filesystem::path path = FS::GetExecutableDirectory() / FS::PACKAGE_ARCHIVE_NAME;
        std::error_code             error;
        const bool                  present = std::filesystem::exists(path, error);
        if (error)
        {
            // Not knowing is not "none": falling back to loose files is what a damaged install must never do.
            LOGERROR("Game: cannot tell whether ", FS::PACKAGE_ARCHIVE_NAME, " is beside the executable: ",
                     error.message());
            return false;
        }
        if (!present)
        {
            return true;
        }
        if (arguments.Project)
        {
            LOGERROR("Game: --project cannot be used beside ", FS::PACKAGE_ARCHIVE_NAME, ", which holds this game's "
                     "content. Move the executable away from it to play another project.");
            return false;
        }
        std::shared_ptr<const FS::PackArchive> archive = FS::PackArchive::Open(path);
        if (!archive)
        {
            LOGERROR("Game: ", FS::PACKAGE_ARCHIVE_NAME, " is damaged or not a package archive (see above). "
                     "Reinstall the game; loose files are never used in its place.");
            return false;
        }
        FS::SetPackageArchive(std::move(archive));
        return true;
    }
}

int main(int argc, char* argv[])
{
    const GameArguments arguments = ParseArguments(argc, argv);
    if (!arguments.Valid)
    {
        return EXIT_FAILURE;
    }
    if (!UsePackageArchive(arguments))
    {
        return EXIT_FAILURE;
    }

    if (arguments.Project)
    {
        const std::optional<std::filesystem::path> root = ProjectRoot(*arguments.Project);
        if (!root)
        {
            LOGERROR("Game: no ", FS::PROJECT_FILE_NAME, " at ", arguments.Project->string(), ".");
            return EXIT_FAILURE;
        }
        // The project moves; the engine stays where this executable is.
        FS::SetProjectRootDirectory(*root);
    }

    bool started = false;
    {
        Runtime::RuntimeDesc desc;
        desc.MaxFrames        = arguments.Frames;
        desc.UseProjectWindow = true;

        Runtime::GameRuntime runtime;
        started = runtime.Init(desc);
        runtime.Run();
        runtime.Shutdown();
    }
    FS::SetPackageArchive(nullptr); // the runtime and its readers are gone; release the mapping here, not at exit

    // Counted after teardown, so errors such as leaked Vulkan objects are included.
    const uint32_t errors = Renderer::GetValidationErrorCount();
    if (!started)
    {
        LOGERROR("Game: the game did not start. See the log above for details.");
        return EXIT_FAILURE;
    }
    if (errors > 0)
    {
        LOGERROR("Game: ", errors, " Vulkan validation error(s). See the log above for details.");
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
