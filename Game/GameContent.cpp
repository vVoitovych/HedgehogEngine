#include "GameContent.hpp"

#include "FileSystem/api/PathUtils.hpp"

#include "Logger/api/Logger.hpp"

#include <string>
#include <system_error>

namespace Game
{
    GameContent ChooseGameContent(const std::filesystem::path& folder, const EmbeddedKeys& keys, bool projectGiven)
    {
        GameContent content;
        if (keys.Is == EmbeddedKeys::State::Malformed)
        {
            return content; // logged where it was read
        }
        const bool                  keyed   = keys.Is == EmbeddedKeys::State::Present;
        const std::string           archive = FS::PACKAGE_ARCHIVE_NAME;
        const std::filesystem::path path    = folder / archive;
        std::error_code             error;
        const bool                  present = std::filesystem::exists(path, error);
        if (error)
        {
            // Not knowing is not "none": falling back to loose files is what a damaged install must never do.
            LOGERROR("Game: cannot tell whether " + archive + " is beside the executable: " + error.message());
            return content;
        }
        if (keyed && projectGiven)
        {
            LOGERROR("Game: --project cannot be used with this game, which plays only its own " + archive + ".");
            return content;
        }
        if (!present)
        {
            if (keyed)
            {
                LOGERROR("Game: " + archive + ", which holds this game's content, is not beside the executable. "
                         "Reinstall the game; loose files are never used in its place.");
                return content;
            }
            content.Ok = true;
            return content;
        }
        if (projectGiven)
        {
            LOGERROR("Game: --project cannot be used beside " + archive + ", which holds this game's content. "
                     "Move the executable away from it to play another project.");
            return content;
        }
        // With keys, only the signed open: the encryption key alone would accept an archive re-sealed
        // without its signature.
        content.Archive = keyed ? FS::PackArchive::Open(path, *keys.Keys) : FS::PackArchive::Open(path);
        if (!content.Archive)
        {
            LOGERROR("Game: " + archive +
                     (keyed ? " is not this game's content" : " is damaged or not a package archive") +
                     " (see above). Reinstall the game; loose files are never used in its place.");
            return content;
        }
        content.Ok = true;
        return content;
    }
}
