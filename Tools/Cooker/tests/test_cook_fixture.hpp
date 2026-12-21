#pragma once

// The fixture project the Cooker's tests cook and package. Test code only.

#include "EmbedKeys.hpp"
#include "FileSystem/api/PackArchive.hpp"
#include "FileSystem/api/PathUtils.hpp"
#include "FileSystem/tests/test_helpers.hpp"

#include <algorithm>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>

namespace CookTest
{
    inline constexpr const char* LEVEL = R"(Version: 1
Scene name: Level
Scene:
  - Entity: 0
    Name: Root
    Parent: 0
    Children:
      - Entity: 1
        Name: Crate
        Parent: 0
        MeshComponent:
          MeshPath: Models\crate.obj
        RenderComponent:
          Material: Materials\Crate.material
        Children: []
)";

    // The engine files every cook packages: the default meshes and texture in Content, and engine
    // graphs whose only pass draws with no shader of its own.
    inline void WriteEngineFiles(const TempDir& engine)
    {
        engine.WriteFile("Content/Models/Default/cube.obj", "o cube\n");
        engine.WriteFile("Content/Models/Default/sphere.obj", "o sphere\n");
        engine.WriteFile("Content/Textures/Default/cells.png", "cells");
        for (const char* graph : { "scene", "game", "result" })
            engine.WriteFile(std::string("HedgehogEngine/HedgehogRenderer/assets/Graphs/") + graph + ".graph",
                             "version: 2\npasses:\n  - type: Ui\n    name: Ui\n");
    }

    // A project with one scene, the files the engine always loads (the project is its own engine
    // here, as in the dev tree), and assets nothing references.
    struct FixtureProject
    {
        TempDir Project;
        TempDir Out;

        FixtureProject()
        {
            Project.WriteFile("Project.yaml", "name: Fixture\nstartup_scene: assets://Scenes/Level.yaml\n");
            Project.WriteFile("Assets/Scenes/Level.yaml", LEVEL);
            Project.WriteFile("Assets/Models/crate.obj", "o crate\n");
            Project.WriteFile("Assets/Materials/Crate.material", "Type: 0\nBaseColor: Textures/crate.png\nTransparency: 1\n");
            Project.WriteFile("Assets/Textures/crate.png", "crate");
            WriteEngineFiles(Project);
            // Not referenced: never packaged.
            Project.WriteFile("Assets/Textures/unused.png", "unused");
            Project.WriteFile("Assets/Scenes/Other.yaml", "Scene name: Other\nScene: []\n");
        }

        // Every file under Out, relative and with forward slashes, sorted.
        std::vector<std::string> PackagedFiles() const
        {
            std::vector<std::string> files;
            for (const auto& entry : std::filesystem::recursive_directory_iterator(Out.Path()))
                if (entry.is_regular_file())
                    files.push_back(std::filesystem::relative(entry.path(), Out.Path()).generic_string());
            std::sort(files.begin(), files.end());
            return files;
        }

        // Renames the crate model only in case (crate.obj to Crate.obj), with new bytes, and the scene
        // to match.
        void RenameCrateInCase(const std::string& bytes)
        {
            std::filesystem::rename(Project.Path() / "Assets/Models/crate.obj", Project.Path() / "Assets/Models/Crate.obj");
            Project.WriteFile("Assets/Models/Crate.obj", bytes);
            std::string level = LEVEL;
            level.replace(level.find("Models\\crate.obj"), 16, "Models\\Crate.obj");
            Project.WriteFile("Assets/Scenes/Level.yaml", level);
        }
    };

    inline const std::vector<std::string> EXPECTED_PACKAGE = {
        "Assets/Materials/Crate.material",
        "Assets/Models/crate.obj",
        "Assets/Scenes/Level.yaml",
        "Assets/Textures/crate.png",
        "Content/Models/Default/cube.obj",
        "Content/Models/Default/sphere.obj",
        "Content/Textures/Default/cells.png",
        "HedgehogEngine/HedgehogRenderer/assets/Graphs/game.graph",
        "HedgehogEngine/HedgehogRenderer/assets/Graphs/result.graph",
        "HedgehogEngine/HedgehogRenderer/assets/Graphs/scene.graph",
        "Project.yaml",
        "manifest.yaml",
    };

    // Removes a packed package's staging folder, which sits beside Out, not inside a TempDir.
    struct StagingCleanup
    {
        std::filesystem::path Folder;
        ~StagingCleanup()
        {
            std::error_code error;
            std::filesystem::remove_all(Folder, error);
        }
    };

    // Writes a real executable, this test's own, as binaries/Game.exe: packing puts the keys into the
    // package's copy of it, which needs an image with resources.
    inline void WriteGameExecutable(const std::filesystem::path& binaries)
    {
        std::wstring self(32768, L'\0'); // the longest path Windows has
        self.resize(GetModuleFileNameW(nullptr, self.data(), static_cast<DWORD>(self.size())));
        REQUIRE_FALSE(self.empty());
        std::filesystem::copy_file(self, binaries / "Game.exe", std::filesystem::copy_options::overwrite_existing);
    }

    // A packed package's archive, opened as the game opens it: with the keys its Game.exe carries.
    // nullptr when Game.exe carries none or the archive does not open with them.
    inline std::shared_ptr<const FS::PackArchive> OpenPackedArchive(const std::filesystem::path& outDir)
    {
        const std::optional<FS::PackKeys> keys = Cooker::ReadEmbeddedKeys(outDir / "Game.exe");
        if (!keys)
        {
            return nullptr;
        }
        return FS::PackArchive::Open(outDir / FS::PACKAGE_ARCHIVE_NAME, *keys);
    }
}
