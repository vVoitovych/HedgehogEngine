#include "doctest/doctest/doctest.h"

#include "ContentLoader/api/MaterialLoader.hpp"

#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/tests/test_helpers.hpp"
#include "HedgehogScripting/tests/test_log_capture.hpp"

#include "test_fbx_builder.hpp"
#include "test_gltf_builder.hpp"

#include <string>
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
            return ContentLoader::LoadEmbeddedImages("Models/car.fbx", FileSystem);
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
    CHECK(ContentLoader::LoadEmbeddedImages("a.obj", model.FileSystem).empty());
    CHECK(ContentLoader::LoadEmbeddedImages("a.gltf", model.FileSystem).empty());
    CHECK(log.Lines("[ERROR").empty());
    CHECK(ContentLoader::LoadEmbeddedImages("broken.fbx", model.FileSystem).empty());
    CHECK(log.Lines("[ERROR").size() == 1);
}
