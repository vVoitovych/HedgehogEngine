#include "doctest/doctest/doctest.h"

#include "FileSystem/api/FileReader.hpp"
#include "FileSystem/api/FileSystem.hpp"
#include "FileSystem/api/FileSystemManager.hpp"
#include "test_helpers.hpp"

#include <string>
#include <vector>

namespace
{
    // 70 000 bytes whose values depend on their offset, so a misplaced read shows.
    std::string MakeContent()
    {
        std::string content(70000, '\0');
        for (size_t i = 0; i < content.size(); ++i)
        {
            content[i] = static_cast<char>((i * 131 + i / 251) & 0xFF);
        }
        return content;
    }

    std::string ReadExactly(FS::FileReader& reader, size_t count)
    {
        std::vector<std::byte> buffer(count);
        const std::optional<size_t> got = reader.Read(buffer);
        REQUIRE(got.has_value());
        return std::string(reinterpret_cast<const char*>(buffer.data()), *got);
    }
}

TEST_CASE("FileSystem::OpenFile - reads in odd sizes rebuild the file exactly")
{
    TempDir           tmp;
    const std::string content = MakeContent();
    tmp.WriteFile("Audio/long.wav", content);
    FS::FileSystem fs;
    REQUIRE(fs.RegisterPath("assets://", tmp.Path()));

    std::unique_ptr<FS::FileReader> reader = fs.OpenFile("assets://Audio/long.wav");
    REQUIRE(reader);
    CHECK(reader->GetSize() == content.size());
    CHECK(reader->Tell() == 0);

    std::string rebuilt;
    for (size_t step = 1;; step = step * 3 + 7)
    {
        const std::string piece = ReadExactly(*reader, step);
        if (piece.empty())
        {
            break;
        }
        rebuilt += piece;
        CHECK(reader->Tell() == rebuilt.size());
    }
    CHECK(rebuilt == content);
    CHECK(reader->Tell() == content.size());
}

TEST_CASE("FileSystem::OpenFile - seeking back, to the end and past the end")
{
    TempDir           tmp;
    const std::string content = MakeContent();
    tmp.WriteFile("a.bin", content);
    FS::FileSystem fs;
    REQUIRE(fs.RegisterPath("assets://", tmp.Path()));
    std::unique_ptr<FS::FileReader> reader = fs.OpenFile("assets://a.bin");
    REQUIRE(reader);

    CHECK(ReadExactly(*reader, 1000) == content.substr(0, 1000));

    SUBCASE("back to an earlier offset reads from there")
    {
        REQUIRE(reader->Seek(10));
        CHECK(reader->Tell() == 10);
        CHECK(ReadExactly(*reader, 20) == content.substr(10, 20));
    }
    SUBCASE("to the end reads nothing")
    {
        REQUIRE(reader->Seek(content.size()));
        CHECK(ReadExactly(*reader, 16).empty());
        CHECK(reader->Tell() == content.size());
    }
    SUBCASE("near the end reads what is left")
    {
        REQUIRE(reader->Seek(content.size() - 5));
        CHECK(ReadExactly(*reader, 64) == content.substr(content.size() - 5));
    }
    SUBCASE("past the end is refused and leaves the cursor")
    {
        CHECK_FALSE(reader->Seek(content.size() + 1));
        CHECK(reader->Tell() == 1000);
        CHECK(ReadExactly(*reader, 8) == content.substr(1000, 8));
    }
}

TEST_CASE("FileSystem::OpenFile - an empty file opens with size 0 and reads nothing")
{
    TempDir tmp;
    tmp.WriteFile("empty.txt", "");
    FS::FileSystem fs;
    REQUIRE(fs.RegisterPath("assets://", tmp.Path()));

    std::unique_ptr<FS::FileReader> reader = fs.OpenFile("assets://empty.txt");
    REQUIRE(reader);
    CHECK(reader->GetSize() == 0);
    CHECK(ReadExactly(*reader, 4).empty());
}

TEST_CASE("FileSystem::OpenFile - two readers on one file do not disturb each other")
{
    TempDir           tmp;
    const std::string content = MakeContent();
    tmp.WriteFile("a.bin", content);
    FS::FileSystem fs;
    REQUIRE(fs.RegisterPath("assets://", tmp.Path()));

    std::unique_ptr<FS::FileReader> first  = fs.OpenFile("assets://a.bin");
    std::unique_ptr<FS::FileReader> second = fs.OpenFile("assets://a.bin");
    REQUIRE(first);
    REQUIRE(second);

    REQUIRE(second->Seek(40000));
    CHECK(ReadExactly(*first, 100) == content.substr(0, 100));
    CHECK(ReadExactly(*second, 100) == content.substr(40000, 100));
    CHECK(ReadExactly(*first, 100) == content.substr(100, 100));
    CHECK(first->Tell() == 200);
    CHECK(second->Tell() == 40100);
}

TEST_CASE("FileSystem::OpenFile - a missing file, a folder and an unknown alias give nullptr")
{
    TempDir tmp;
    tmp.MakeSubdir("Folder");
    FS::FileSystem fs;
    REQUIRE(fs.RegisterPath("assets://", tmp.Path()));

    CHECK_FALSE(fs.OpenFile("assets://missing.bin"));
    CHECK_FALSE(fs.OpenFile("assets://Folder"));
    CHECK_FALSE(fs.OpenFile("engine://a.bin"));
}

TEST_CASE("FileSystemManager::OpenFile - opens through the owning file system")
{
    TempDir tmp;
    tmp.WriteFile("Music/loop.wav", "RIFF");
    FS::FileSystemManager files;
    auto                  fs = std::make_unique<FS::FileSystem>();
    REQUIRE(fs->RegisterPath("assets://", tmp.Path()));
    REQUIRE(files.Register(std::move(fs)));

    std::unique_ptr<FS::FileReader> reader = files.OpenFile("assets://Music/loop.wav");
    REQUIRE(reader);
    CHECK(ReadExactly(*reader, 16) == "RIFF");
    CHECK_FALSE(files.OpenFile("engine://Music/loop.wav"));
}
