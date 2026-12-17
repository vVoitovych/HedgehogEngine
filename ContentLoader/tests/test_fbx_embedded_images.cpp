#include "doctest/doctest/doctest.h"

#include "ContentLoader/api/MaterialLoader.hpp"

#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/tests/test_helpers.hpp"
#include "HedgehogScripting/tests/test_log_capture.hpp"

#include "test_fbx_builder.hpp"
#include "test_gltf_builder.hpp"

#include <string>
#include <utility>
#include <vector>

using ContentLoader::LoadedEmbeddedImage;
using namespace FbxTest;

namespace
{
    using namespace std::string_literals;

    const std::string PNG = "\x89PNG\r\n\x1A\n\0\0\0\rIHDR with every \0 byte\xFF"s;
    const std::string JPG = "\xFF\xD8\xFF\xE0 and a JPEG"s;
    const std::string BMP = "BM and a bitmap"s;
    const std::string TGA = "\0\0\x0A\0\0\0\0\0\0\0\0\0\x04\0\x04\0\x20\x08 and a run-length encoded TGA"s;

    struct Model
    {
        FbxBuilder            Builder;
        int64_t               Node = Builder.AddMeshNode("Box", Builder.AddMesh(Box(HM::Vector3(1.0f, 1.0f, 1.0f))));
        TempDir               Dir;
        FS::FileSystemManager FileSystem;

        Model() { GltfTest::MountAssets(FileSystem, Dir.Path()); }

        // A material whose base colour is an embedded image.
        void Add(const std::string& name, const std::string& image)
        {
            Builder.AddTexture(Builder.AddMaterial("Paint", Node), { "DiffuseColor" }, name, "", image);
        }

        std::vector<LoadedEmbeddedImage> Load() const
        {
            Dir.WriteFile("Models/car.fbx", Builder.Build());
            auto images = ContentLoader::LoadEmbeddedImages("Models/car.fbx", FileSystem);
            REQUIRE(images.has_value());
            return *std::move(images);
        }

        std::vector<std::string> LoadMaps() const
        {
            const auto materials = ContentLoader::LoadMaterials("Models/car.fbx", FileSystem);
            REQUIRE(materials.has_value());
            std::vector<std::string> maps;
            for (const ContentLoader::LoadedMaterial& material : *materials)
            {
                maps.push_back(material.BaseColorMap);
            }
            return maps;
        }
    };

    std::string TextOf(const LoadedEmbeddedImage& image)
    {
        return std::string(reinterpret_cast<const char*>(image.Bytes.data()), image.Bytes.size());
    }
}

TEST_CASE("FBX embedded images - each format byte for byte, its extension from the content")
{
    Model model;
    model.Add("wood.png", PNG);
    model.Add("C:\\Users\\artist\\skin.png", JPG); // named as another format
    model.Add("sky.bmp", BMP);
    model.Add("leaf.TGA", TGA);
    const std::vector<LoadedEmbeddedImage> images = model.Load();
    REQUIRE(images.size() == 4);
    CHECK(images[0].Path == "assets://Models/car_wood.png");
    CHECK(TextOf(images[0]) == PNG);
    CHECK(images[1].Path == "assets://Models/car_skin.jpg");
    CHECK(TextOf(images[1]) == JPG);
    CHECK(images[2].Path == "assets://Models/car_sky.bmp");
    CHECK(TextOf(images[2]) == BMP);
    CHECK(images[3].Path == "assets://Models/car_leaf.tga");
    CHECK(TextOf(images[3]) == TGA);
}

TEST_CASE("FBX embedded images - one two materials use comes once, others of one name are numbered")
{
    Model model;
    model.Add("a\\wood.png", PNG);
    model.Add("a\\wood.png", PNG);
    model.Add("b\\Wood.jpg", JPG);
    model.Add("c\\wood.png", BMP);
    const std::vector<LoadedEmbeddedImage> images = model.Load();
    REQUIRE(images.size() == 3);

    // Whatever the order, LoadMaterials finds each material its own.
    for (const LoadedEmbeddedImage& image : images)
    {
        REQUIRE(model.FileSystem.WriteFile(image.Path, image.Bytes));
    }
    const std::vector<std::string> maps = model.LoadMaps();
    REQUIRE(maps.size() == 4);
    const std::vector<std::string> expected = { PNG, PNG, JPG, BMP };
    for (size_t i = 0; i < maps.size(); ++i)
    {
        CAPTURE(maps[i]);
        CHECK(model.FileSystem.ReadTextFile(maps[i]) == expected[i]);
    }
}

TEST_CASE("FBX embedded images - a name cannot leave the model's folder")
{
    for (const std::string& name : { "..\\..\\evil.png"s, "../../evil.png"s, "/etc/evil.png"s,
                                     "\\\\host\\share\\evil.png"s, "C:evil.png"s, "assets://evil.png"s })
    {
        CAPTURE(name);
        Model model;
        model.Add(name, PNG);
        const std::vector<LoadedEmbeddedImage> images = model.Load();
        REQUIRE(images.size() == 1);
        CHECK(images[0].Path == "assets://Models/car_evil.png");
    }
    const std::vector<std::pair<std::string, std::string>> odd = { { "..", "_" },
                                                                   { ".png", "image" },
                                                                   { "a b?*.png", "a_b__" },
                                                                   { "a..\\..", "_" },
                                                                   { std::string(5000, 'x') + ".png",
                                                                     std::string(128, 'x') } };
    for (const auto& [name, safe] : odd)
    {
        CAPTURE(name.substr(0, 20));
        Model model;
        model.Add(name, PNG);
        const std::vector<LoadedEmbeddedImage> images = model.Load();
        REQUIRE(images.size() == 1);
        CHECK(images[0].Path == "assets://Models/car_" + safe + ".png");
    }
}

TEST_CASE("FBX embedded images - a map is empty with one warning until its image is stored")
{
    Model model;
    model.Add("wood.png", PNG);
    const std::vector<LoadedEmbeddedImage> images = model.Load();
    REQUIRE(images.size() == 1);
    {
        LogCapture log;
        CHECK(model.LoadMaps() == std::vector<std::string>{ "" });
        CHECK(log.Lines("[WARNING").size() == 1);
        CHECK(log.Lines("has to be stored first").size() == 1);
    }
    REQUIRE(model.FileSystem.WriteFile(images[0].Path, images[0].Bytes));
    LogCapture log;
    CHECK(model.LoadMaps() == std::vector<std::string>{ images[0].Path });
    CHECK(log.Lines("[WARNING").empty());

    // One the artist put beside the model comes first.
    model.Dir.WriteFile("Models/wood.png", "newer");
    CHECK(model.LoadMaps() == std::vector<std::string>{ "assets://Models/wood.png" });
}

TEST_CASE("FBX embedded images - an unknown format is left out with a warning, and files without images have none")
{
    Model model;
    model.Add("photo.psd", "8BPS and a Photoshop document");
    model.Add("fake.tga", "not a TGA at all, nor anything else");
    model.Add("wood.png", PNG);
    LogCapture log;
    CHECK(model.Load().size() == 1);
    CHECK(log.Lines("[WARNING").size() == 2);
    CHECK(log.Lines("'photo.psd'").size() == 1);

    model.Dir.WriteFile("a.obj", "v 0 0 0\n");
    model.Dir.WriteFile("broken.fbx", "nothing");
    CHECK(ContentLoader::LoadEmbeddedImages("a.obj", model.FileSystem).value().empty());
    CHECK(ContentLoader::LoadEmbeddedImages("a.gltf", model.FileSystem).value().empty());
    CHECK(log.Lines("[ERROR").empty());
    CHECK_FALSE(ContentLoader::LoadEmbeddedImages("broken.fbx", model.FileSystem).has_value());
    CHECK(log.Lines("[ERROR").size() == 1);
}

TEST_CASE("FBX embedded images - one stored in another format keeps its path, so the material and the caller agree")
{
    Model model;
    model.Add("wood.png", JPG);
    model.Dir.WriteFile("Models/car_wood.png", PNG);
    const std::vector<LoadedEmbeddedImage> images = model.Load();
    REQUIRE(images.size() == 1);
    CHECK(images[0].Path == "assets://Models/car_wood.png");
    CHECK(TextOf(images[0]) == JPG);
    CHECK(model.LoadMaps() == std::vector<std::string>{ "assets://Models/car_wood.png" });
}

TEST_CASE("FBX embedded images - a content many names show is copied for each only up to a bound")
{
    Model         model;
    const int64_t material = model.Builder.AddMaterial("Paint", model.Node);
    const auto    addNames = [&](const std::string& content, int count)
    {
        const int64_t video = model.Builder.AddVideo("shared.png", "", content);
        for (int i = 0; i < count; ++i)
        {
            const std::string name = std::to_string(content.size()) + "_" + std::to_string(i) + ".png";
            model.Builder.Connect(video, model.Builder.AddTexture(material, {}, name));
        }
    };
    addNames(PNG, 2);
    {
        const std::vector<LoadedEmbeddedImage> images = model.Load();
        REQUIRE(images.size() == 2);
        CHECK(images[0].Path != images[1].Path);
        CHECK(TextOf(images[0]) == PNG);
        CHECK(TextOf(images[1]) == PNG);
    }
    // 8 MB shown by 100 names would be 800 MB.
    addNames(PNG + std::string(size_t{ 8 } << 20, 'x'), 100);
    LogCapture log;
    CHECK(model.Load().size() < 40);
    CHECK(log.Lines("repeats its embedded images too often").size() == 1);
}

TEST_CASE("FBX embedded images - equal names are numbered in order, past a name that has the number already")
{
    Model model;
    for (const char* name : { "a/wood.png", "a/wood_2.png", "b/wood.png", "c/wood.png" })
    {
        model.Add(name, PNG);
    }
    std::vector<std::string> paths;
    for (const LoadedEmbeddedImage& image : model.Load())
    {
        paths.push_back(image.Path);
    }
    const std::string stem = "assets://Models/car_wood";
    CHECK(paths == std::vector<std::string>{ stem + ".png", stem + "_2.png", stem + "_3.png", stem + "_4.png" });
}
