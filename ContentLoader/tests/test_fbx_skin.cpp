#include "doctest/doctest/doctest.h"

#include "ContentLoader/api/MeshLoader.hpp"

#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/tests/test_helpers.hpp"
#include "HedgehogScripting/tests/test_log_capture.hpp"

#include "test_fbx_builder.hpp"
#include "test_gltf_builder.hpp"

#include <cmath>
#include <optional>
#include <string>
#include <vector>

using ContentLoader::LoadedMesh;
using ContentLoader::LoadedSkin;
using namespace FbxTest;

namespace
{
    std::optional<LoadedMesh> Load(const FbxBuilder& builder)
    {
        TempDir dir;
        dir.WriteFile("model.fbx", builder.Build());
        FS::FileSystemManager fileSystem;
        GltfTest::MountAssets(fileSystem, dir.Path());
        return ContentLoader::LoadMesh("model.fbx", fileSystem);
    }

    FbxTransform At(float x, float y, float z)
    {
        FbxTransform transform;
        transform.Translation = HM::Vector3(x, y, z);
        return transform;
    }

    // What the renderer multiplies a vertex by: each joint's transform, built from its parent's, after its inverse
    // bind.
    std::vector<HM::Matrix4x4> PaletteOf(const LoadedSkin& skin)
    {
        std::vector<HM::Matrix4x4> model;
        std::vector<HM::Matrix4x4> palette;
        for (const auto& joint : skin.Joints)
        {
            const HM::Matrix4x4 local =
                HM::Matrix4x4::GetTranslation(joint.Translation.x(), joint.Translation.y(), joint.Translation.z()) *
                joint.Rotation.ToMatrix() * HM::Matrix4x4::GetScale(joint.Scale.x(), joint.Scale.y(), joint.Scale.z());
            REQUIRE(joint.Parent < static_cast<int32_t>(model.size()));
            model.push_back(joint.Parent >= 0 ? model[joint.Parent] * local : local);
            palette.push_back(model.back() * joint.InverseBindMatrix);
        }
        return palette;
    }

    HM::Vector3 Skinned(const LoadedMesh& mesh, const std::vector<HM::Matrix4x4>& palette, size_t vertex)
    {
        const HM::Vector3& p = mesh.vertices[vertex].position;
        HM::Vector3        sum(0.0f, 0.0f, 0.0f);
        for (size_t slot = 0; slot < 4; ++slot)
        {
            const HM::Vector4 moved = palette[mesh.Joints[vertex][slot]] * HM::Vector4(p.x(), p.y(), p.z(), 1.0f);
            sum += HM::Vector3(moved.x(), moved.y(), moved.z()) * mesh.Weights[vertex][slot];
        }
        return sum;
    }

    bool Near(const HM::Vector3& a, const HM::Vector3& b) { return (a - b).LengthSlow() < 1e-4f; }

    void CheckIdentity(const std::vector<HM::Matrix4x4>& palette)
    {
        const HM::Matrix4x4 identity = HM::Matrix4x4::GetIdentity();
        for (const HM::Matrix4x4& matrix : palette)
        {
            for (size_t i = 0; i < 16; ++i)
            {
                CAPTURE(i);
                CHECK(std::abs(matrix[i / 4][i % 4] - identity[i / 4][i % 4]) < 1e-4f);
            }
        }
    }

    size_t VertexAt(const LoadedMesh& mesh, const HM::Vector3& position)
    {
        for (size_t i = 0; i < mesh.vertices.size(); ++i)
        {
            if (Near(mesh.vertices[i].position, position))
            {
                return i;
            }
        }
        FAIL("no vertex there");
        return 0;
    }

    // Two quads upwards from the origin, size high each: vertices 0 and 1 at the bottom, 2 and 3 in the middle, 4 and 5
    // on top.
    FbxMesh Strip(float size)
    {
        FbxMesh strip;
        for (int row = 0; row < 3; ++row)
        {
            strip.Positions.push_back(HM::Vector3(0.0f, size * static_cast<float>(row), 0.0f));
            strip.Positions.push_back(HM::Vector3(size, size * static_cast<float>(row), 0.0f));
        }
        strip.Polygons = { { 0, 1, 3, 2 }, { 2, 3, 5, 4 } };
        return strip;
    }
}

TEST_CASE("FBX skin - a strip on two bones has them parent first with each vertex's weights")
{
    FbxBuilder    builder;
    const int64_t root  = builder.AddNode("Root");
    const int64_t tip   = builder.AddNode("Tip", At(0.0f, 1.0f, 0.0f), root);
    const int64_t strip = builder.AddMesh(Strip(1.0f));
    const int64_t node  = builder.AddMeshNode("Strip", strip);
    // The child first, and the bottom right vertex in neither.
    builder.AddSkin(strip, node,
                    { { tip, { 2, 3, 4, 5 }, { 0.25f, 0.25f, 2.0f, 2.0f } },
                      { root, { 0, 2, 3 }, { 1.0f, 0.75f, 0.75f } } });

    const auto mesh = Load(builder);
    REQUIRE(mesh.has_value());
    REQUIRE(mesh->Skin.has_value());
    const auto& joints = mesh->Skin->Joints;
    REQUIRE(joints.size() == 2);
    CHECK(joints[0].Name == "Root");
    CHECK(joints[0].Parent == -1);
    CHECK(joints[1].Name == "Tip");
    CHECK(joints[1].Parent == 0);
    CHECK(Near(joints[1].Translation, HM::Vector3(0.0f, 1.0f, 0.0f)));
    CheckIdentity(PaletteOf(*mesh->Skin));

    REQUIRE(mesh->Joints.size() == mesh->vertices.size());
    REQUIRE(mesh->Weights.size() == mesh->vertices.size());
    const size_t middle = VertexAt(*mesh, HM::Vector3(0.0f, 1.0f, 0.0f));
    CHECK(mesh->Joints[middle][0] == 0);
    CHECK(mesh->Weights[middle][0] == doctest::Approx(0.75f));
    CHECK(mesh->Joints[middle][1] == 1);
    CHECK(mesh->Weights[middle][1] == doctest::Approx(0.25f));
    const size_t top = VertexAt(*mesh, HM::Vector3(0.0f, 2.0f, 0.0f));
    CHECK(mesh->Joints[top][0] == 1);
    CHECK(mesh->Weights[top][0] == doctest::Approx(1.0f));
    const size_t unbound = VertexAt(*mesh, HM::Vector3(1.0f, 0.0f, 0.0f));
    CHECK(mesh->Joints[unbound][0] == 0);
    CHECK(mesh->Weights[unbound][0] == doctest::Approx(1.0f));
}

TEST_CASE("FBX skin - a file in centimetres under a turned and scaled armature keeps its bind pose")
{
    FbxBuilder builder;
    builder.UnitScale = 1.0;
    // As Blender writes it: the bones in metres under a node that turns and scales them.
    FbxTransform armature;
    armature.RotationDegrees = HM::Vector3(-90.0f, 0.0f, 0.0f);
    armature.Scale           = HM::Vector3(100.0f, 100.0f, 100.0f);
    armature.Translation     = HM::Vector3(50.0f, 0.0f, 0.0f);
    const int64_t above      = builder.AddNode("Armature", armature);
    FbxTransform  hip        = At(0.0f, 0.0f, 1.0f);
    hip.RotationDegrees      = HM::Vector3(0.0f, 30.0f, 0.0f);
    const int64_t hips       = builder.AddNode("Hips", hip, above);
    // Bound to nothing, but between two that are.
    const int64_t spine = builder.AddNode("Spine", At(0.0f, 0.0f, 0.5f), hips);
    const int64_t head  = builder.AddNode("Head", At(0.0f, 0.0f, 0.5f), spine);
    const int64_t strip = builder.AddMesh(Strip(100.0f));
    const int64_t node  = builder.AddMeshNode("Strip", strip);
    builder.AddSkin(strip, node, { { hips, { 0, 1, 2, 3 }, { 1, 1, 1, 1 } }, { head, { 4, 5 }, { 1, 1 } } });

    const auto mesh = Load(builder);
    REQUIRE(mesh.has_value());
    REQUIRE(mesh->Skin.has_value());
    const auto& joints = mesh->Skin->Joints;
    REQUIRE(joints.size() == 3);
    CHECK(joints[0].Name == "Hips");
    CHECK(joints[0].Parent == -1);
    // A metre up the armature, which is turned to point up and stands half a metre aside.
    CHECK(Near(joints[0].Translation, HM::Vector3(0.5f, 1.0f, 0.0f)));
    CHECK(joints[1].Name == "Spine");
    CHECK(joints[2].Name == "Head");
    CHECK(joints[2].Parent == 1);
    CheckIdentity(PaletteOf(*mesh->Skin));
    (void)VertexAt(*mesh, HM::Vector3(1.0f, 2.0f, 0.0f));
}

TEST_CASE("FBX skin - the strongest four of six influences are kept, with one warning")
{
    FbxBuilder              builder;
    std::vector<FbxCluster> clusters;
    const float             weights[] = { 0.05f, 0.3f, 0.1f, 0.2f, 0.05f, 0.3f };
    int64_t                 parent    = 0;
    for (size_t i = 0; i < 6; ++i)
    {
        parent = builder.AddNode("Bone" + std::to_string(i), At(0.0f, 0.1f, 0.0f), parent);
        clusters.push_back({ parent, { 0, 1, 2, 3, 4, 5 }, std::vector<float>(6, weights[i]) });
    }
    const int64_t strip = builder.AddMesh(Strip(1.0f));
    builder.AddSkin(strip, builder.AddMeshNode("Strip", strip), clusters);

    size_t                    warnings = 0;
    std::optional<LoadedMesh> mesh;
    {
        LogCapture log;
        mesh     = Load(builder);
        warnings = log.Lines("more than 4 joints").size();
    }
    REQUIRE(mesh.has_value());
    CHECK(warnings == 1);
    REQUIRE(mesh->Skin.has_value());
    CHECK(mesh->Skin->Joints.size() == 6);
    for (size_t vertex = 0; vertex < mesh->vertices.size(); ++vertex)
    {
        float sum = 0.0f;
        for (size_t slot = 0; slot < 4; ++slot)
        {
            const uint32_t joint = mesh->Joints[vertex][slot];
            CHECK((joint == 1 || joint == 2 || joint == 3 || joint == 5));
            CHECK(mesh->Weights[vertex][slot] == doctest::Approx(weights[joint] / 0.9f));
            sum += mesh->Weights[vertex][slot];
        }
        CHECK(sum == doctest::Approx(1.0f));
    }
}

TEST_CASE("FBX skin - two skinned meshes share one skeleton, and a mesh without a skin follows its bone")
{
    FbxBuilder    builder;
    const int64_t root  = builder.AddNode("Root");
    const int64_t hand  = builder.AddNode("Hand", At(0.0f, 1.0f, 0.0f), root);
    const int64_t body  = builder.AddMesh(Strip(1.0f));
    const int64_t glove = builder.AddMesh(Strip(0.5f));
    builder.AddSkin(body, builder.AddMeshNode("Body", body), { { root, { 0, 1, 2, 3, 4, 5 }, { 1, 1, 1, 1, 1, 1 } } });
    builder.AddSkin(glove, builder.AddMeshNode("Glove", glove, At(10.0f, 0.0f, 0.0f)),
                    { { hand, { 0, 1, 2, 3, 4, 5 }, { 1, 1, 1, 1, 1, 1 } }, { root, {}, {} } });
    const int64_t box = builder.AddMesh(Box(HM::Vector3(1.0f, 1.0f, 1.0f)));
    builder.AddMeshNode("Sword", box, At(20.0f, 0.0f, 0.0f), hand);
    builder.AddMeshNode("Ground", box, At(40.0f, 0.0f, 0.0f));

    size_t                    warnings = 0;
    std::optional<LoadedMesh> mesh;
    {
        LogCapture log;
        mesh     = Load(builder);
        warnings = log.Lines("[WARNING").size();
    }
    REQUIRE(mesh.has_value());
    CHECK(warnings == 0);
    REQUIRE(mesh->Skin.has_value());
    REQUIRE(mesh->Skin->Joints.size() == 2);
    CheckIdentity(PaletteOf(*mesh->Skin));
    CHECK(mesh->Joints[VertexAt(*mesh, HM::Vector3(0.0f, 2.0f, 0.0f))][0] == 0);
    CHECK(mesh->Joints[VertexAt(*mesh, HM::Vector3(10.0f, 1.0f, 0.0f))][0] == 1);
    const size_t sword = VertexAt(*mesh, HM::Vector3(21.0f, 2.0f, 1.0f));
    CHECK(mesh->Joints[sword][0] == 1);
    CHECK(mesh->Weights[sword][0] == 1.0f);
    CHECK(mesh->Joints[VertexAt(*mesh, HM::Vector3(41.0f, 1.0f, 1.0f))][0] == 0);
}

TEST_CASE("FBX skin - a file saved in a pose puts its skin and what its bones carry in that pose")
{
    FbxBuilder    builder;
    const int64_t root = builder.AddNode("Root");
    // Bound a metre up, saved two metres up.
    const int64_t hand  = builder.AddNode("Hand", At(0.0f, 2.0f, 0.0f), root);
    const int64_t strip = builder.AddMesh(Strip(1.0f));
    const int64_t node  = builder.AddMeshNode("Strip", strip);
    builder.AddSkin(strip, node,
                    { { root, { 0, 1, 2, 3 }, { 1, 1, 1, 1 } },
                      { hand, { 4, 5 }, { 1, 1 }, HM::Matrix4x4::GetTranslation(0.0f, 1.0f, 0.0f) } });
    builder.AddMeshNode("Sword", builder.AddMesh(Box(HM::Vector3(1.0f, 1.0f, 1.0f))), At(20.0f, 0.0f, 0.0f), hand);

    const auto mesh = Load(builder);
    REQUIRE(mesh.has_value());
    REQUIRE(mesh->Skin.has_value());
    const auto palette = PaletteOf(*mesh->Skin);
    CHECK(Near(Skinned(*mesh, palette, VertexAt(*mesh, HM::Vector3(0.0f, 2.0f, 0.0f))), HM::Vector3(0.0f, 3.0f, 0.0f)));
    // The sword is in the file at 2 to 3 metres; in the bind pose it was one lower.
    CHECK(Near(Skinned(*mesh, palette, VertexAt(*mesh, HM::Vector3(21.0f, 2.0f, 1.0f))), HM::Vector3(21.0f, 3.0f, 1.0f)));
}

TEST_CASE("FBX skin - a second mesh bound from another place is put where its bones are")
{
    FbxBuilder               builder;
    const int64_t            root = builder.AddNode("Root");
    const std::vector<int>   all  = { 0, 1, 2, 3, 4, 5 };
    const std::vector<float> full(6, 1.0f);
    const int64_t            first  = builder.AddMesh(Strip(1.0f));
    const int64_t            second = builder.AddMesh(Strip(0.5f));
    builder.AddSkin(first, builder.AddMeshNode("First", first), { { root, all, full } });
    // Bound with the root five metres up, so it is drawn five metres lower than its node.
    builder.AddSkin(second, builder.AddMeshNode("Second", second, At(10.0f, 0.0f, 0.0f)),
                    { { root, all, full, HM::Matrix4x4::GetTranslation(0.0f, 5.0f, 0.0f) } });

    size_t                    warnings = 0;
    std::optional<LoadedMesh> mesh;
    {
        LogCapture log;
        mesh     = Load(builder);
        warnings = log.Lines("[WARNING").size();
    }
    REQUIRE(mesh.has_value());
    CHECK(warnings == 0);
    REQUIRE(mesh->Skin.has_value());
    CheckIdentity(PaletteOf(*mesh->Skin));
    (void)VertexAt(*mesh, HM::Vector3(0.0f, 2.0f, 0.0f));
    (void)VertexAt(*mesh, HM::Vector3(10.0f, -4.0f, 0.0f));
}

TEST_CASE("FBX skin - two meshes that bind their bones at different distances keep the first, with one warning")
{
    FbxBuilder                    builder;
    const int64_t                 root  = builder.AddNode("Root");
    const int64_t                 tip   = builder.AddNode("Tip", At(0.0f, 1.0f, 0.0f), root);
    const std::vector<FbxCluster> bind = { { tip, { 3, 4, 5 }, { 1, 1, 1 } }, { root, { 0, 1, 2 }, { 1, 1, 1 } } };
    // The one that moved comes first: the mesh still goes where the other joint and its own node have it.
    std::vector<FbxCluster> other = bind;
    other[0].BindToWorld          = HM::Matrix4x4::GetTranslation(0.0f, 3.0f, 0.0f);
    const int64_t first           = builder.AddMesh(Strip(1.0f));
    const int64_t second          = builder.AddMesh(Strip(1.0f));
    builder.AddSkin(first, builder.AddMeshNode("First", first), bind);
    builder.AddSkin(second, builder.AddMeshNode("Second", second, At(10.0f, 0.0f, 0.0f)), other);

    size_t                    warnings = 0;
    std::optional<LoadedMesh> mesh;
    {
        LogCapture log;
        mesh     = Load(builder);
        warnings = log.Lines("in two ways").size();
    }
    REQUIRE(mesh.has_value());
    CHECK(warnings == 1);
    REQUIRE(mesh->Skin.has_value());
    CheckIdentity(PaletteOf(*mesh->Skin));
    (void)VertexAt(*mesh, HM::Vector3(10.0f, 0.0f, 0.0f));
    (void)VertexAt(*mesh, HM::Vector3(10.0f, 2.0f, 0.0f));
}

TEST_CASE("FBX skin - a bone whose child ignores its scale keeps its name and the child")
{
    FbxBuilder   builder;
    FbxTransform scaled;
    scaled.Scale          = HM::Vector3(2.0f, 2.0f, 2.0f);
    const int64_t arm     = builder.AddNode("Arm", scaled);
    FbxTransform  child   = At(0.0f, 1.0f, 0.0f);
    child.InheritType     = 2;
    const int64_t hand    = builder.AddNode("Hand", child, arm);
    const int64_t strip   = builder.AddMesh(Strip(1.0f));
    // The child's place is scaled, the child itself is not.
    builder.AddSkin(strip, builder.AddMeshNode("Strip", strip),
                    { { arm, { 0, 1, 2, 3 }, { 1, 1, 1, 1 } },
                      { hand, { 4, 5 }, { 1, 1 }, HM::Matrix4x4::GetTranslation(0.0f, 2.0f, 0.0f) } });

    const auto mesh = Load(builder);
    REQUIRE(mesh.has_value());
    REQUIRE(mesh->Skin.has_value());
    const auto& joints = mesh->Skin->Joints;
    REQUIRE(joints.size() == 3);
    CHECK(joints[0].Name == "Arm");
    CHECK(joints[0].Parent == -1);
    CHECK(joints[1].Name == "Arm (scale)");
    CHECK(joints[1].Parent == 0);
    CHECK(joints[2].Name == "Hand");
    CHECK(joints[2].Parent == 0);
    CheckIdentity(PaletteOf(*mesh->Skin));
}

TEST_CASE("FBX skin - a mesh or a bone scaled to nothing does not take the others with it")
{
    FbxBuilder               builder;
    const std::vector<int>   all = { 0, 1, 2, 3, 4, 5 };
    const std::vector<float> full(6, 1.0f);
    const int64_t            root = builder.AddNode("Root");
    FbxTransform             nothing;
    nothing.Scale           = HM::Vector3(0.0f, 0.0f, 0.0f);
    const int64_t hidden    = builder.AddNode("Hidden", nothing, root);
    const int64_t tip       = builder.AddNode("Tip", {}, hidden);
    const int64_t first     = builder.AddMesh(Strip(1.0f));
    const int64_t second    = builder.AddMesh(Strip(1.0f));
    builder.AddSkin(first, builder.AddMeshNode("First", first, nothing), { { root, all, full } });
    builder.AddSkin(second, builder.AddMeshNode("Second", second, At(10.0f, 0.0f, 0.0f)),
                    { { root, all, full }, { tip, {}, {}, HM::Matrix4x4::GetIdentity() } });
    // Carried by the bone between the two, which is scaled to nothing in the file.
    builder.AddMeshNode("Carried", builder.AddMesh(Box(HM::Vector3(1.0f, 1.0f, 1.0f))), At(20.0f, 0.0f, 0.0f), hidden);

    const auto mesh = Load(builder);
    REQUIRE(mesh.has_value());
    REQUIRE(mesh->Skin.has_value());
    REQUIRE(mesh->Skin->Joints.size() == 3);
    const size_t top = VertexAt(*mesh, HM::Vector3(10.0f, 2.0f, 0.0f));
    CHECK(Near(Skinned(*mesh, PaletteOf(*mesh->Skin), top), HM::Vector3(10.0f, 2.0f, 0.0f)));
    CHECK(mesh->Joints[VertexAt(*mesh, HM::Vector3(21.0f, 1.0f, 1.0f))][0] == 1);
}

TEST_CASE("FBX skin - a Z-up and a left-handed file keep their bind pose")
{
    for (const bool leftHanded : { false, true })
    {
        CAPTURE(leftHanded);
        FbxBuilder builder;
        builder.UnitScale = 1.0;
        if (leftHanded)
        {
            builder.CoordAxisSign = -1;
        }
        else
        {
            builder.UpAxis        = 2;
            builder.FrontAxis     = 1;
            builder.FrontAxisSign = -1;
        }
        FbxTransform hip      = At(100.0f, 0.0f, 0.0f);
        hip.RotationDegrees   = HM::Vector3(0.0f, 0.0f, 30.0f);
        const int64_t root    = builder.AddNode("Root", hip);
        const int64_t tip     = builder.AddNode("Tip", At(0.0f, 100.0f, 50.0f), root);
        const int64_t strip   = builder.AddMesh(Strip(100.0f));
        builder.AddSkin(strip, builder.AddMeshNode("Strip", strip, At(0.0f, 0.0f, 30.0f)),
                        { { root, { 0, 1, 2, 3 }, { 1, 1, 1, 1 } }, { tip, { 4, 5 }, { 1, 1 } } });

        const auto mesh = Load(builder);
        REQUIRE(mesh.has_value());
        REQUIRE(mesh->Skin.has_value());
        REQUIRE(mesh->Skin->Joints.size() == 2);
        CheckIdentity(PaletteOf(*mesh->Skin));
        (void)VertexAt(*mesh, leftHanded ? HM::Vector3(-1.0f, 2.0f, 0.3f) : HM::Vector3(1.0f, 0.3f, -2.0f));
    }
}
