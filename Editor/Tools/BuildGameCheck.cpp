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
            return "A packed game needs a folder beside the output to cook its content in, and this output has none "
                   "(a drive root?). Choose a folder, or build a loose game.";
        }
        return {};
    }
}
