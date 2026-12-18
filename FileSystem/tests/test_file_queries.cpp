#include "doctest/doctest/doctest.h"

#include "FileSystem/api/FileSystem.hpp"
#include "FileSystem/api/FileSystemManager.hpp"
#include "test_helpers.hpp"

#include <chrono>

namespace
{
    std::unique_ptr<FS::FileSystem> MountAt(const std::filesystem::path& dir)
    {
        auto fs = std::make_unique<FS::FileSystem>();
        fs->RegisterPath("assets://", dir);
        return fs;
    }
}

TEST_CASE("FileSystem::IsFile - a file is, a folder, a missing path and an unknown alias are not")
{
    TempDir tmp;
    tmp.WriteFile("Scenes/a.yaml", "x");
    FS::FileSystem fs;
    REQUIRE(fs.RegisterPath("assets://", tmp.Path()));

    CHECK(fs.IsFile("assets://Scenes/a.yaml"));
    CHECK_FALSE(fs.IsFile("assets://Scenes"));
    CHECK_FALSE(fs.IsFile("assets://Scenes/missing.yaml"));
    CHECK_FALSE(fs.IsFile("engine://Scenes/a.yaml"));
    CHECK_FALSE(fs.IsFile("no mount"));
}

TEST_CASE("FileSystem::GetWriteTime - a file and a folder have one, a missing path and an unknown alias do not")
{
    TempDir tmp;
    const auto file = tmp.WriteFile("Scenes/a.yaml", "x");
    FS::FileSystem fs;
    REQUIRE(fs.RegisterPath("assets://", tmp.Path()));

    const auto fileTime = fs.GetWriteTime("assets://Scenes/a.yaml");
    REQUIRE(fileTime.has_value());
    CHECK(*fileTime == std::filesystem::last_write_time(file));
    CHECK(fs.GetWriteTime("assets://Scenes").has_value());
    CHECK_FALSE(fs.GetWriteTime("assets://Scenes/missing.yaml").has_value());
    CHECK_FALSE(fs.GetWriteTime("engine://Scenes/a.yaml").has_value());
    CHECK_FALSE(fs.GetWriteTime("no mount").has_value());
}

TEST_CASE("FileSystem::GetWriteTime - a rewritten file reports its new time")
{
    TempDir tmp;
    const auto file = tmp.WriteFile("a.lua", "one");
    FS::FileSystem fs;
    REQUIRE(fs.RegisterPath("assets://", tmp.Path()));
    const auto before = fs.GetWriteTime("assets://a.lua");
    REQUIRE(before.has_value());

    tmp.WriteFile("a.lua", "two");
    std::filesystem::last_write_time(file, *before + std::chrono::seconds(5));

    const auto after = fs.GetWriteTime("assets://a.lua");
    REQUIRE(after.has_value());
    CHECK(*after > *before);
}

TEST_CASE("FileSystemManager::IsFile and GetWriteTime - answer through the owning file system")
{
    TempDir tmp;
    tmp.WriteFile("Models/a.obj", "v 0 0 0");
    FS::FileSystemManager files;
    REQUIRE(files.Register(MountAt(tmp.Path())));

    CHECK(files.IsFile("assets://Models/a.obj"));
    CHECK_FALSE(files.IsFile("assets://Models"));
    CHECK_FALSE(files.IsFile("assets://Models/b.obj"));
    CHECK_FALSE(files.IsFile("engine://Models/a.obj"));

    CHECK(files.GetWriteTime("assets://Models/a.obj").has_value());
    CHECK(files.GetWriteTime("assets://Models").has_value());
    CHECK_FALSE(files.GetWriteTime("assets://Models/b.obj").has_value());
    CHECK_FALSE(files.GetWriteTime("engine://Models/a.obj").has_value());
}
