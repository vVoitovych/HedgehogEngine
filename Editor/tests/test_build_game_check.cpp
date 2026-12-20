#include "doctest/doctest/doctest.h"

#include "Tools/BuildGameCheck.hpp"

#include <filesystem>
#include <string>

TEST_CASE("BuildGameCheck - a folder builds packed or loose; a drive root builds loose only")
{
    const std::filesystem::path staging = "C:/Games/Mine.cook";
    CHECK(Editor::CheckBuildGame("C:/Games/Mine", true, staging).empty());
    CHECK(Editor::CheckBuildGame("C:/Games/Mine", false, staging).empty());

    // A drive root has no staging folder beside it.
    CHECK_FALSE(Editor::CheckBuildGame("E:\\", true, {}).empty());
    CHECK(Editor::CheckBuildGame("E:\\", false, {}).empty());

    CHECK_FALSE(Editor::CheckBuildGame("", true, staging).empty());
    CHECK_FALSE(Editor::CheckBuildGame("", false, {}).empty());
}
