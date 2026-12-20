#include "Tools/BuildGameCheck.hpp"

namespace Editor
{
    std::string CheckBuildGame(const std::string& output, bool pack, const std::filesystem::path& staging)
    {
        if (output.empty())
        {
            return "Choose the folder to build the game into.";
        }
        if (pack && staging.empty())
        {
            return "A packed game cannot be built into a drive root: its content is cooked in a folder beside the "
                   "output. Choose a folder, or build a loose game.";
        }
        return {};
    }
}
