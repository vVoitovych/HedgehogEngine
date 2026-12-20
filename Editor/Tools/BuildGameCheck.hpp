#pragma once

#include <filesystem>
#include <string>

namespace Editor
{
    // Why File > Build Game... cannot build into output, or empty when it can. pack is the window's
    // "Pack content into Game.hpak"; staging is Cooker::PackageStagingDir(output), empty for a drive
    // root, which has no folder beside it to cook into. ImGui-free, so EditorTest checks it.
    [[nodiscard]] std::string CheckBuildGame(const std::string& output, bool pack, const std::filesystem::path& staging);
}
