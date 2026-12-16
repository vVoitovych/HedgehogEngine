#include "doctest/doctest/doctest.h"

#include "ContentLoader/api/AssetPrefetch.hpp"
#include "ContentLoader/api/MeshLoader.hpp"

#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/tests/test_helpers.hpp"
#include "HedgehogScripting/tests/test_log_capture.hpp"

#include "test_fbx_builder.hpp"
#include "test_gltf_builder.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using ContentLoader::LoadedMesh;
using namespace FbxTest;

namespace
{
    struct FbxFile
    {
        TempDir               Dir;
        FS::FileSystemManager FileSystem;

        explicit FbxFile(const std::string& content)
        {
            Dir.WriteFile("model.fbx", content);
            GltfTest::MountAssets(FileSystem, Dir.Path());
        }

        std::optional<LoadedMesh> Load() const { return ContentLoader::LoadMesh("model.fbx", FileSystem); }
    };

    std::optional<LoadedMesh> Load(const FbxBuilder& builder) { return FbxFile(builder.Build()).Load(); }

    bool Near(const HM::Vector3& a, const HM::Vector3& b) { return (a - b).LengthSlow() < 1e-4f; }

    HM::Vector3 Cross(const HM::Vector3& a, const HM::Vector3& b)
    {
        return HM::Vector3(a.y() * b.z() - a.z() * b.y(), a.z() * b.x() - a.x() * b.z(), a.x() * b.y() - a.y() * b.x());
    }

    float Dot(const HM::Vector3& a, const HM::Vector3& b) { return a.x() * b.x() + a.y() * b.y() + a.z() * b.z(); }

    struct Bounds
    {
        HM::Vector3 Min = HM::Vector3(1e9f, 1e9f, 1e9f);
        HM::Vector3 Max = HM::Vector3(-1e9f, -1e9f, -1e9f);
    };

    // Of the indices [first, first + count).
    Bounds BoundsOf(const LoadedMesh& mesh, size_t first, size_t count)
    {
        Bounds bounds;
        for (size_t i = first; i < first + count; ++i)
        {
            const HM::Vector3& p = mesh.vertices[mesh.indices[i]].position;
            for (size_t axis = 0; axis < 3; ++axis)
            {
                bounds.Min[axis] = std::min(bounds.Min[axis], p[axis]);
                bounds.Max[axis] = std::max(bounds.Max[axis], p[axis]);
            }
        }
        return bounds;
    }

    constexpr size_t BOX_INDICES = 36;

    // The box'th box of the mesh spans min to max, with its winding and its unit normals facing outwards.
    void CheckBox(const LoadedMesh& mesh, size_t box, const HM::Vector3& min, const HM::Vector3& max)
    {
        CAPTURE(box);
        const size_t first = box * BOX_INDICES;
        REQUIRE(mesh.indices.size() >= first + BOX_INDICES);
        const Bounds bounds = BoundsOf(mesh, first, BOX_INDICES);
        CHECK(Near(bounds.Min, min));
        CHECK(Near(bounds.Max, max));

        const HM::Vector3 center = (min + max) / 2.0f;
        for (size_t i = first; i < first + BOX_INDICES; i += 3)
        {
            const auto& a = mesh.vertices[mesh.indices[i]];
            const auto& b = mesh.vertices[mesh.indices[i + 1]];
            const auto& c = mesh.vertices[mesh.indices[i + 2]];
            CHECK(Dot(Cross(b.position - a.position, c.position - a.position), a.position - center) > 0.0f);
            for (const auto* vertex : { &a, &b, &c })
            {
                CHECK(vertex->normal.LengthSlow() == doctest::Approx(1.0f));
                CHECK(Dot(vertex->normal, a.position - center) > 0.0f);
            }
        }
    }

    const HM::Vector3 ZERO(0.0f, 0.0f, 0.0f);
    const HM::Vector3 SIZE(1.0f, 2.0f, 3.0f);
}

TEST_CASE("FBX mesh - a quad is two triangles with its normals, flipped UVs and generated tangents")
{
    FbxMesh quad;
    quad.Positions = { { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } };
    quad.Polygons  = { { 0, 1, 2, 3 } };
    quad.Normals   = { 0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1 };
    quad.Uvs       = { 0, 0, 1, 0, 1, 1, 0, 1 };
    FbxBuilder builder;
    builder.AddMeshNode("Quad", builder.AddMesh(quad));

    const auto mesh = Load(builder);
    REQUIRE(mesh.has_value());
    CHECK(mesh->vertices.size() == 4);
    CHECK(mesh->indices.size() == 6);
    CHECK(mesh->MaterialIndex == -1);
    CHECK_FALSE(mesh->Skin.has_value());
    CHECK(mesh->Joints.empty());
    for (const auto& vertex : mesh->vertices)
    {
        CHECK(Near(vertex.normal, HM::Vector3(0.0f, 0.0f, 1.0f)));
        // This quad's UVs are its positions, so v is 1 - y once flipped.
        CHECK(vertex.uv.x() == doctest::Approx(vertex.position.x()));
        CHECK(vertex.uv.y() == doctest::Approx(1.0f - vertex.position.y()));
        CHECK(Near(HM::Vector3(vertex.tangent.x(), vertex.tangent.y(), vertex.tangent.z()), HM::Vector3(1.0f, 0.0f, 0.0f)));
    }
}

TEST_CASE("FBX mesh - a mesh without normals or UVs gets generated normals and zero UVs")
{
    FbxBuilder builder;
    builder.AddMeshNode("Box", builder.AddMesh(Box(SIZE)));
    const auto mesh = Load(builder);
    REQUIRE(mesh.has_value());
    CHECK(mesh->indices.size() == BOX_INDICES);
    CheckBox(*mesh, 0, ZERO, SIZE);
    for (const auto& vertex : mesh->vertices)
    {
        CHECK(vertex.uv.x() == 0.0f);
        CHECK(vertex.uv.y() == 0.0f);
    }
}

TEST_CASE("FBX mesh - Z-up centimetres and Y-up metres load to the same positions")
{
    FbxTransform moved;
    moved.Translation = HM::Vector3(4.0f, 5.0f, 6.0f);
    FbxBuilder metres;
    metres.AddMeshNode("Box", metres.AddMesh(Box(SIZE)), moved);

    // The engine's (x, y, z) is (x, -z, y) with Z up and -Y to the front.
    const auto toZUpCentimetres = [](const HM::Vector3& p) { return HM::Vector3(p.x(), -p.z(), p.y()) * 100.0f; };
    FbxMesh    zUpBox           = Box(SIZE);
    for (HM::Vector3& position : zUpBox.Positions)
    {
        position = toZUpCentimetres(position);
    }
    FbxBuilder centimetres;
    centimetres.UpAxis        = 2;
    centimetres.FrontAxis     = 1;
    centimetres.FrontAxisSign = -1;
    centimetres.UnitScale     = 1.0;
    FbxTransform movedZUp;
    movedZUp.Translation = toZUpCentimetres(moved.Translation);
    centimetres.AddMeshNode("Box", centimetres.AddMesh(zUpBox), movedZUp);

    const auto expected = Load(metres);
    const auto actual   = Load(centimetres);
    REQUIRE(expected.has_value());
    REQUIRE(actual.has_value());
    CheckBox(*expected, 0, moved.Translation, moved.Translation + SIZE);
    CheckBox(*actual, 0, moved.Translation, moved.Translation + SIZE);
    REQUIRE(actual->indices.size() == expected->indices.size());
    for (size_t i = 0; i < expected->indices.size(); ++i)
    {
        CHECK(Near(actual->vertices[actual->indices[i]].position, expected->vertices[expected->indices[i]].position));
    }
}

TEST_CASE("FBX mesh - a left-handed file is mirrored, not turned inside out")
{
    FbxBuilder builder;
    builder.CoordAxisSign = -1;
    // Corner order and normals agree by the cross product, in the file's own numbers, whatever its axes.
    builder.AddMeshNode("Box", builder.AddMesh(Box(SIZE)));
    const auto mesh = Load(builder);
    REQUIRE(mesh.has_value());
    CheckBox(*mesh, 0, HM::Vector3(-1.0f, 0.0f, 0.0f), HM::Vector3(0.0f, 2.0f, 3.0f));
}

TEST_CASE("FBX mesh - nested nodes, a geometric transform and an instance each place their vertices")
{
    FbxBuilder    builder;
    const int64_t box = builder.AddMesh(Box(SIZE));

    FbxTransform parent;
    parent.Translation     = HM::Vector3(10.0f, 0.0f, 0.0f);
    parent.RotationDegrees = HM::Vector3(0.0f, 0.0f, 90.0f);
    parent.Scale           = HM::Vector3(2.0f, 2.0f, 2.0f);
    // Moves only the parent's own mesh, not the child.
    parent.GeometricTranslation = HM::Vector3(0.0f, 0.0f, 7.0f);
    const int64_t parentNode    = builder.AddMeshNode("Parent", box, parent);
    FbxTransform  child;
    child.Translation = HM::Vector3(1.0f, 0.0f, 0.0f);
    builder.AddMeshNode("Child", box, child, parentNode);

    const auto mesh = Load(builder);
    REQUIRE(mesh.has_value());
    REQUIRE(mesh->indices.size() == 2 * BOX_INDICES);
    // Turned a quarter about Z, (x, y, z) goes to (-y, x, z): the box spans (-2, 0, 0) to (0, 1, 3), then doubles.
    CheckBox(*mesh, 0, HM::Vector3(6.0f, 0.0f, 14.0f), HM::Vector3(10.0f, 2.0f, 20.0f));
    CheckBox(*mesh, 1, HM::Vector3(6.0f, 2.0f, 0.0f), HM::Vector3(10.0f, 4.0f, 6.0f));
}

TEST_CASE("FBX mesh - a mirrored node and a mirrored geometric transform keep their faces outwards")
{
    FbxTransform mirroredNode;
    mirroredNode.Scale = HM::Vector3(-1.0f, 1.0f, 1.0f);
    FbxTransform mirroredGeometry;
    mirroredGeometry.GeometricScale = HM::Vector3(1.0f, -1.0f, 1.0f);

    FbxBuilder node;
    node.AddMeshNode("Box", node.AddMesh(Box(SIZE)), mirroredNode);
    const auto fromNode = Load(node);
    REQUIRE(fromNode.has_value());
    CheckBox(*fromNode, 0, HM::Vector3(-1.0f, 0.0f, 0.0f), HM::Vector3(0.0f, 2.0f, 3.0f));

    FbxBuilder geometry;
    geometry.AddMeshNode("Box", geometry.AddMesh(Box(SIZE)), mirroredGeometry);
    const auto fromGeometry = Load(geometry);
    REQUIRE(fromGeometry.has_value());
    CheckBox(*fromGeometry, 0, HM::Vector3(0.0f, -2.0f, 0.0f), HM::Vector3(1.0f, 0.0f, 3.0f));
}

TEST_CASE("FBX mesh - the first face's material is the mesh's, with one warning when there are more")
{
    const auto load = [](std::vector<int> perPolygon, LogCapture& log)
    {
        FbxMesh box   = Box(SIZE);
        box.Materials = std::move(perPolygon);
        FbxBuilder    builder;
        const int64_t node = builder.AddMeshNode("Box", builder.AddMesh(box));
        builder.AddMaterial("First", node);
        builder.AddMaterial("Second", node);
        const auto mesh = Load(builder);
        const auto warnings = log.Lines("more than one material");
        return std::pair(mesh ? mesh->MaterialIndex : -2, warnings.size());
    };
    {
        LogCapture log;
        CHECK(load({ 1, 1, 1, 1, 1, 1 }, log) == std::pair<int, size_t>(1, 0));
    }
    {
        LogCapture log;
        CHECK(load({ 1, 0, 1, 0, 1, 0 }, log) == std::pair<int, size_t>(1, 1));
    }
}

TEST_CASE("FBX mesh - an instance's own material counts when the first instance has none")
{
    FbxBuilder    builder;
    const int64_t box = builder.AddMesh(Box(SIZE));
    builder.AddMeshNode("Bare", box);
    builder.AddMaterial("Own", builder.AddMeshNode("Painted", box));
    size_t warnings = 0;
    int    material = -2;
    {
        LogCapture log;
        const auto mesh = Load(builder);
        material        = mesh ? mesh->MaterialIndex : -2;
        warnings        = log.Lines("more than one material").size();
    }
    CHECK(material == -1);
    CHECK(warnings == 1);
}

TEST_CASE("FBX mesh - a file that cannot be read gives nothing with one error")
{
    FbxBuilder box;
    box.AddMeshNode("Box", box.AddMesh(Box(SIZE)));
    const std::string whole = box.Build();
    FbxBuilder        noMesh;
    noMesh.AddNode("Empty");

    struct BadFile
    {
        const char* Name;
        std::string Content;
        const char* Error;
    };
    const BadFile files[] = {
        { "truncated", whole.substr(0, whole.find("PolygonVertexIndex") + 30), "Failed to load FBX" },
        { "empty", "", "Failed to load FBX" },
        { "an OBJ", "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n", "Failed to load FBX" },
        { "noise", std::string(4096, '\x7f'), "Failed to load FBX" },
        { "no mesh", noMesh.Build(), "has no mesh" },
    };
    for (const auto& [name, content, error] : files)
    {
        CAPTURE(name);
        const FbxFile file(content);
        size_t        errors   = 0;
        size_t        expected = 0;
        bool          loaded = false;
        {
            LogCapture log;
            loaded   = file.Load().has_value();
            errors   = log.Lines("[ERROR").size();
            expected = log.Lines(error).size();
        }
        CHECK_FALSE(loaded);
        CHECK(errors == 1);
        CHECK(expected == 1);
    }
}

TEST_CASE("FBX mesh - a small file that asks for a vast mesh by instancing is refused")
{
    FbxMesh fan;
    fan.Positions = { { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } };
    fan.Polygons.emplace_back();
    for (int corner = 0; corner < 30000; ++corner)
    {
        fan.Polygons[0].push_back(corner % 3);
    }
    FbxBuilder    builder;
    const int64_t mesh = builder.AddMesh(fan);
    for (int i = 0; i < 700; ++i)
    {
        builder.AddMeshNode("Fan", mesh);
    }
    bool   loaded = false;
    size_t errors = 0;
    {
        LogCapture log;
        loaded = Load(builder).has_value();
        errors = log.Lines("instances included").size();
    }
    CHECK_FALSE(loaded);
    CHECK(errors == 1);
}

TEST_CASE("FBX mesh - a prefetched file is taken without reading it again")
{
    FbxBuilder builder;
    builder.AddMeshNode("Box", builder.AddMesh(Box(SIZE)));
    const FbxFile file(builder.Build());
    REQUIRE(ContentLoader::PrefetchMesh("model.fbx", file.FileSystem));
    std::filesystem::remove(file.Dir.Path() / "model.fbx");

    const auto mesh = file.Load();
    REQUIRE(mesh.has_value());
    CheckBox(*mesh, 0, ZERO, SIZE);
    ContentLoader::ClearPrefetched();
}

TEST_CASE("FBX mesh - two threads loading at once get what one does")
{
    FbxBuilder builder;
    builder.AddMeshNode("Box", builder.AddMesh(Box(SIZE)));
    const FbxFile file(builder.Build());
    const auto    expected = file.Load();
    REQUIRE(expected.has_value());

    std::atomic<int> mismatches{ 0 };
    const auto       load = [&]()
    {
        for (int i = 0; i < 50; ++i)
        {
            const auto mesh = file.Load();
            if (!mesh || mesh->indices != expected->indices || !std::ranges::equal(mesh->vertices, expected->vertices))
            {
                ++mismatches;
            }
        }
    };
    std::thread first(load);
    std::thread second(load);
    first.join();
    second.join();
    CHECK(mismatches == 0);
}
