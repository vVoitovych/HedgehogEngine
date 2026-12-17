#include "doctest/doctest/doctest.h"

#include "ContentLoader/api/AnimationLoader.hpp"
#include "ContentLoader/api/MeshLoader.hpp"

#include "FileSystem/api/FileSystemManager.hpp"
#include "FileSystem/tests/test_helpers.hpp"
#include "HedgehogScripting/tests/test_log_capture.hpp"

#include "test_fbx_builder.hpp"
#include "test_gltf_builder.hpp"

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

using ContentLoader::LoadedAnimationClip;
using ContentLoader::LoadedJointChannel;
using ContentLoader::LoadedKeys;
using ContentLoader::LoadedMesh;
using namespace FbxTest;

namespace
{
    struct Loaded
    {
        std::optional<LoadedMesh>                       Mesh;
        std::optional<std::vector<LoadedAnimationClip>> Clips;
    };

    Loaded Load(const FbxBuilder& builder)
    {
        TempDir dir;
        dir.WriteFile("model.fbx", builder.Build());
        FS::FileSystemManager fileSystem;
        GltfTest::MountAssets(fileSystem, dir.Path());
        return { ContentLoader::LoadMesh("model.fbx", fileSystem),
                 ContentLoader::LoadAnimations("model.fbx", fileSystem) };
    }

    FbxTransform At(float x, float y, float z)
    {
        FbxTransform transform;
        transform.Translation = HM::Vector3(x, y, z);
        return transform;
    }

    // A triangle bound to bones, the first of which is its topmost.
    void AddSkinnedTriangle(FbxBuilder& builder, const std::vector<int64_t>& bones)
    {
        FbxMesh triangle;
        triangle.Positions           = { { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } };
        triangle.Polygons            = { { 0, 1, 2 } };
        const int64_t           mesh = builder.AddMesh(triangle);
        std::vector<FbxCluster> clusters;
        for (const int64_t bone : bones)
        {
            clusters.push_back({ bone, { 0, 1, 2 }, { 1.0f, 1.0f, 1.0f } });
        }
        builder.AddSkin(mesh, builder.AddMeshNode("Triangle", mesh), clusters);
    }

    const LoadedJointChannel* ChannelOf(const LoadedAnimationClip& clip, uint32_t joint)
    {
        const auto found = std::ranges::find(clip.Channels, joint, &LoadedJointChannel::Joint);
        return found == clip.Channels.end() ? nullptr : &*found;
    }

    HM::Vector3 Blend(const HM::Vector3& a, const HM::Vector3& b, float t)
    {
        return a + (b - a) * t;
    }
    HM::Quaternion Blend(const HM::Quaternion& a, const HM::Quaternion& b, float t)
    {
        return HM::Quaternion::Slerp(a, b, t);
    }

    template<typename T>
    T Sample(const LoadedKeys<T>& keys, float time)
    {
        REQUIRE_FALSE(keys.Times.empty());
        REQUIRE(keys.Times.size() == keys.Values.size());
        const size_t next = static_cast<size_t>(std::ranges::upper_bound(keys.Times, time) - keys.Times.begin());
        if (next == 0 || next == keys.Times.size())
        {
            return keys.Values[next == 0 ? 0 : next - 1];
        }
        const float t = (time - keys.Times[next - 1]) / (keys.Times[next] - keys.Times[next - 1]);
        return Blend(keys.Values[next - 1], keys.Values[next], t);
    }

    float DegreesBetween(const HM::Quaternion& a, const HM::Quaternion& b)
    {
        const float dot = std::abs(a.x() * b.x() + a.y() * b.y() + a.z() * b.z() + a.w() * b.w());
        return 2.0f * std::acos(std::min(dot, 1.0f)) * 180.0f / 3.14159265f;
    }

    bool Near(const HM::Vector3& a, const HM::Vector3& b, float tolerance = 1e-4f)
    {
        return (a - b).LengthSlow() < tolerance;
    }
}

TEST_CASE("FBX animation - a quarter turn over a second is half done halfway, and constant channels have one key")
{
    FbxBuilder    builder;
    const int64_t root = builder.AddNode("Root");
    const int64_t tip  = builder.AddNode("Tip", At(0.0f, 1.0f, 0.0f), root);
    AddSkinnedTriangle(builder, { root, tip });
    builder.AddClip("Turn", 0.0, 1.0,
                    { { tip, "Lcl Rotation", { 0.0, 1.0 }, { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 90.0f } } },
                      { tip, "Lcl Translation", { 0.0, 1.0 }, { { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } } } });

    const Loaded loaded = Load(builder);
    REQUIRE(loaded.Clips.has_value());
    REQUIRE(loaded.Clips->size() == 1);
    const LoadedAnimationClip& clip = loaded.Clips->front();
    CHECK(clip.Name == "Turn");
    CHECK(clip.Duration == doctest::Approx(1.0f));
    const LoadedJointChannel* const channel = ChannelOf(clip, 1);
    REQUIRE(channel != nullptr);
    for (const float time : { 0.0f, 0.25f, 0.5f, 0.75f, 1.0f })
    {
        CAPTURE(time);
        CHECK(DegreesBetween(Sample(channel->Rotation, time), HM::Quaternion::FromEuler(0.0f, 0.0f, 90.0f * time)) <
              0.5f);
    }
    CHECK(channel->Translation.Times.size() == 1);
    CHECK(Near(channel->Translation.Values.front(), HM::Vector3(0.0f, 1.0f, 0.0f)));
    CHECK(channel->Scale.Times.size() == 1);
}

TEST_CASE("FBX animation - each stack is a clip that starts at 0 and lasts its own range")
{
    FbxBuilder    builder;
    const int64_t root = builder.AddNode("Root");
    AddSkinnedTriangle(builder, { root });
    builder.AddClip("Walk", 0.0, 2.0,
                    { { root, "Lcl Translation", { 0.0, 2.0 }, { { 0.0f, 0.0f, 0.0f }, { 2.0f, 0.0f, 0.0f } } } });
    // Frames 30 to 45 at 30 a second, its motion ending half way.
    builder.AddClip("Jump", 1.0, 1.5,
                    { { root, "Lcl Translation", { 1.0, 1.25 }, { { 0.0f, 0.0f, 0.0f }, { 0.0f, 3.0f, 0.0f } } } });

    const Loaded loaded = Load(builder);
    REQUIRE(loaded.Clips.has_value());
    REQUIRE(loaded.Clips->size() == 2);
    const LoadedAnimationClip& walk = (*loaded.Clips)[0];
    const LoadedAnimationClip& jump = (*loaded.Clips)[1];
    CHECK(walk.Name == "Walk");
    CHECK(walk.Duration == doctest::Approx(2.0f));
    CHECK(jump.Name == "Jump");
    CHECK(jump.Duration == doctest::Approx(0.5f));
    REQUIRE(ChannelOf(jump, 0) != nullptr);
    const auto& keys = ChannelOf(jump, 0)->Translation;
    CHECK(keys.Times.front() == doctest::Approx(0.0f));
    CHECK(Near(Sample(keys, 0.125f), HM::Vector3(0.0f, 1.5f, 0.0f)));
    CHECK(Near(Sample(keys, 0.5f), HM::Vector3(0.0f, 3.0f, 0.0f)));
}

TEST_CASE("FBX animation - a clip that starts in the bind pose has it as its first key, under an armature too")
{
    FbxBuilder builder;
    builder.UnitScale = 1.0;
    FbxTransform armature;
    armature.RotationDegrees = HM::Vector3(-90.0f, 0.0f, 0.0f);
    armature.Scale           = HM::Vector3(100.0f, 100.0f, 100.0f);
    armature.Translation     = HM::Vector3(50.0f, 0.0f, 0.0f);
    const int64_t above      = builder.AddNode("Armature", armature);
    FbxTransform  hip        = At(0.0f, 0.0f, 1.0f);
    hip.RotationDegrees      = HM::Vector3(0.0f, 30.0f, 0.0f);
    const int64_t hips       = builder.AddNode("Hips", hip, above);
    const int64_t head       = builder.AddNode("Head", At(0.0f, 0.0f, 0.5f), hips);
    AddSkinnedTriangle(builder, { hips, head });
    builder.AddClip("Nod", 0.0, 1.0,
                    { { hips, "Lcl Translation", { 0.0, 1.0 }, { hip.Translation, { 0.0f, 0.0f, 2.0f } } },
                      { hips, "Lcl Rotation", { 0.0, 1.0 }, { hip.RotationDegrees, { 0.0f, 60.0f, 0.0f } } },
                      { head, "Lcl Translation", { 0.0, 1.0 }, { { 0.0f, 0.0f, 0.5f }, { 0.0f, 0.0f, 1.0f } } } });

    const Loaded loaded = Load(builder);
    REQUIRE(loaded.Mesh.has_value());
    REQUIRE(loaded.Mesh->Skin.has_value());
    REQUIRE(loaded.Clips.has_value());
    REQUIRE(loaded.Clips->size() == 1);
    const auto& joints = loaded.Mesh->Skin->Joints;
    REQUIRE(joints.size() == 2);
    for (uint32_t joint = 0; joint < 2; ++joint)
    {
        CAPTURE(joint);
        const LoadedJointChannel* const channel = ChannelOf(loaded.Clips->front(), joint);
        REQUIRE(channel != nullptr);
        CHECK(Near(channel->Translation.Values.front(), joints[joint].Translation));
        CHECK(DegreesBetween(channel->Rotation.Values.front(), joints[joint].Rotation) < 0.1f);
        CHECK(Near(channel->Scale.Values.front(), joints[joint].Scale));
    }
    // A metre higher, in metres and upright, though the file moves it along the armature's z.
    CHECK(Near(Sample(ChannelOf(loaded.Clips->front(), 0)->Translation, 1.0f),
               joints[0].Translation + HM::Vector3(0.0f, 1.0f, 0.0f)));
}

TEST_CASE("FBX animation - a node that moves above the joints carries the topmost one")
{
    FbxBuilder    builder;
    const int64_t above = builder.AddNode("Armature");
    const int64_t hips  = builder.AddNode("Hips", At(1.0f, 0.0f, 0.0f), above);
    AddSkinnedTriangle(builder, { hips });
    builder.AddClip("Spin", 0.0, 1.0,
                    { { above, "Lcl Rotation", { 0.0, 1.0 }, { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 90.0f } } } });

    const Loaded loaded = Load(builder);
    REQUIRE(loaded.Clips.has_value());
    REQUIRE(loaded.Clips->size() == 1);
    const LoadedJointChannel* const channel = ChannelOf(loaded.Clips->front(), 0);
    REQUIRE(channel != nullptr);
    // Along the arc, not the chord.
    CHECK(Near(Sample(channel->Translation, 0.5f), HM::Vector3(std::sqrt(0.5f), std::sqrt(0.5f), 0.0f), 1e-3f));
    CHECK(Near(Sample(channel->Translation, 1.0f), HM::Vector3(0.0f, 1.0f, 0.0f)));
    CHECK(DegreesBetween(Sample(channel->Rotation, 0.5f), HM::Quaternion::FromEuler(0.0f, 0.0f, 45.0f)) < 0.5f);
}

TEST_CASE("FBX animation - a file without a skin has no clips, with one warning when something moves")
{
    const auto load = [](bool animated)
    {
        FbxBuilder    builder;
        const int64_t node = builder.AddMeshNode("Box", builder.AddMesh(Box(HM::Vector3(1.0f, 1.0f, 1.0f))));
        if (animated)
        {
            builder.AddClip(
                "Slide", 0.0, 1.0,
                { { node, "Lcl Translation", { 0.0, 1.0 }, { { 0.0f, 0.0f, 0.0f }, { 1.0f, 0.0f, 0.0f } } } });
        }
        LogCapture   log;
        const Loaded loaded = Load(builder);
        const bool   none   = loaded.Clips.has_value() && loaded.Clips->empty();
        return std::pair(none, log.Lines("no skinned mesh").size());
    };
    CHECK(load(true) == std::pair<bool, size_t>(true, 1));
    CHECK(load(false) == std::pair<bool, size_t>(true, 0));
}

TEST_CASE("FBX animation - a bone whose child ignores its scale is split in mesh and clips alike")
{
    // Split only when its scale does something: a scale curve that stays at 1 does not.
    for (const float endScale : { 1.0f, 2.0f })
    {
        CAPTURE(endScale);
        FbxBuilder    builder;
        const int64_t arm   = builder.AddNode("Arm");
        FbxTransform  child = At(0.0f, 1.0f, 0.0f);
        child.InheritType   = 2;
        const int64_t hand  = builder.AddNode("Hand", child, arm);
        AddSkinnedTriangle(builder, { arm, hand });
        builder.AddClip(
            "Grow", 0.0, 1.0,
            { { arm, "Lcl Scaling", { 0.0, 1.0 }, { { 1.0f, 1.0f, 1.0f }, { endScale, endScale, endScale } } },
              { arm, "Lcl Translation", { 0.0, 1.0 }, { { 0.0f, 0.0f, 0.0f }, { 3.0f, 0.0f, 0.0f } } } });

        const Loaded loaded = Load(builder);
        REQUIRE(loaded.Mesh.has_value());
        REQUIRE(loaded.Mesh->Skin.has_value());
        const auto& joints = loaded.Mesh->Skin->Joints;
        REQUIRE(joints.size() == (endScale == 1.0f ? 2 : 3));
        CHECK(joints.back().Name == "Hand");
        REQUIRE(loaded.Clips.has_value());
        REQUIRE(loaded.Clips->size() == 1);
        REQUIRE(ChannelOf(loaded.Clips->front(), 0) != nullptr);
        CHECK(Near(Sample(ChannelOf(loaded.Clips->front(), 0)->Translation, 1.0f), HM::Vector3(3.0f, 0.0f, 0.0f)));
        if (endScale != 1.0f)
        {
            REQUIRE(ChannelOf(loaded.Clips->front(), 1) != nullptr);
            CHECK(joints[1].Name == "Arm (scale)");
            CHECK(Near(Sample(ChannelOf(loaded.Clips->front(), 1)->Scale, 1.0f), HM::Vector3(2.0f, 2.0f, 2.0f)));
        }
    }
}

TEST_CASE("FBX animation - a clip that leaves the topmost joint alone does not move it")
{
    FbxBuilder    builder;
    const int64_t arm  = builder.AddNode("Arm", At(1.0f, 0.0f, 0.0f));
    const int64_t hand = builder.AddNode("Hand", At(0.0f, 1.0f, 0.0f), arm);
    AddSkinnedTriangle(builder, { arm, hand });
    builder.AddClip("Wave", 0.0, 1.0,
                    { { hand, "Lcl Translation", { 0.0, 1.0 }, { { 0.0f, 1.0f, 0.0f }, { 0.0f, 2.0f, 0.0f } } } });

    const Loaded loaded = Load(builder);
    REQUIRE(loaded.Clips.has_value());
    REQUIRE(loaded.Clips->size() == 1);
    CHECK(ChannelOf(loaded.Clips->front(), 0) == nullptr);
    REQUIRE(ChannelOf(loaded.Clips->front(), 1) != nullptr);
    CHECK(Near(Sample(ChannelOf(loaded.Clips->front(), 1)->Translation, 1.0f), HM::Vector3(0.0f, 2.0f, 0.0f)));
}

TEST_CASE("FBX animation - a clip cut from a longer timeline keeps its own part")
{
    // The curves run from 0 to 4 s and the clip plays 1 to 3. The arm is split, since its hand ignores its scale.
    FbxBuilder    builder;
    const int64_t arm   = builder.AddNode("Arm");
    FbxTransform  child = At(0.0f, 1.0f, 0.0f);
    child.InheritType   = 2;
    const int64_t hand  = builder.AddNode("Hand", child, arm);
    AddSkinnedTriangle(builder, { arm, hand });
    builder.AddClip("Middle", 1.0, 3.0,
                    { { arm, "Lcl Scaling", { 0.0, 4.0 }, { { 1.0f, 1.0f, 1.0f }, { 5.0f, 5.0f, 5.0f } } },
                      { hand, "Lcl Rotation", { 0.0, 4.0 }, { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 80.0f } } } });

    const Loaded loaded = Load(builder);
    REQUIRE(loaded.Clips.has_value());
    REQUIRE(loaded.Clips->size() == 1);
    const auto& clip = loaded.Clips->front();
    CHECK(clip.Duration == doctest::Approx(2.0f));
    for (const auto& channel : clip.Channels)
    {
        for (const auto* times : { &channel.Translation.Times, &channel.Rotation.Times, &channel.Scale.Times })
        {
            CHECK(times->front() >= 0.0f);
            CHECK(times->back() <= clip.Duration);
        }
    }
    REQUIRE(ChannelOf(clip, 1) != nullptr);
    REQUIRE(ChannelOf(clip, 2) != nullptr);
    CHECK(Near(Sample(ChannelOf(clip, 1)->Scale, 0.0f), HM::Vector3(2.0f, 2.0f, 2.0f)));
    CHECK(Near(Sample(ChannelOf(clip, 1)->Scale, 2.0f), HM::Vector3(4.0f, 4.0f, 4.0f)));
    // The hand stays at the end of the arm as it grows.
    CHECK(Near(Sample(ChannelOf(clip, 2)->Translation, 0.0f), HM::Vector3(0.0f, 2.0f, 0.0f)));
    CHECK(Near(Sample(ChannelOf(clip, 2)->Translation, 2.0f), HM::Vector3(0.0f, 4.0f, 0.0f)));
}

TEST_CASE("FBX animation - a steady spin with two keys keeps its speed and direction")
{
    // A turn a second for ten seconds: the joint itself, then the node above it.
    for (const bool above : { false, true })
    {
        CAPTURE(above);
        FbxBuilder    builder;
        const int64_t armature = builder.AddNode("Armature");
        const int64_t root     = builder.AddNode("Root", {}, armature);
        AddSkinnedTriangle(builder, { root });
        builder.AddClip("Spin", 0.0, 10.0,
                        { { above ? armature : root,
                            "Lcl Rotation",
                            { 0.0, 10.0 },
                            { { 0.0f, 0.0f, 0.0f }, { 0.0f, 0.0f, 3600.0f } } } });

        const Loaded loaded = Load(builder);
        REQUIRE(loaded.Clips.has_value());
        REQUIRE(loaded.Clips->size() == 1);
        const LoadedJointChannel* const channel = ChannelOf(loaded.Clips->front(), 0);
        REQUIRE(channel != nullptr);
        for (const float time : { 0.1f, 0.25f, 3.6f, 9.2f })
        {
            CAPTURE(time);
            CHECK(DegreesBetween(Sample(channel->Rotation, time),
                                 HM::Quaternion::FromEuler(0.0f, 0.0f, 360.0f * time)) < 1.0f);
        }
    }
}

TEST_CASE("FBX animation - a joint that grows from nothing does not turn")
{
    FbxTransform turned;
    turned.RotationDegrees = HM::Vector3(0.0f, 0.0f, 30.0f);
    FbxBuilder    builder;
    const int64_t armature = builder.AddNode("Armature", turned);
    const int64_t root     = builder.AddNode("Root", turned, armature);
    AddSkinnedTriangle(builder, { root });
    builder.AddClip("Pop", 0.0, 1.0,
                    { { root, "Lcl Scaling", { 0.0, 1.0 }, { { 0.0f, 0.0f, 0.0f }, { 1.0f, 1.0f, 1.0f } } } });

    const Loaded loaded = Load(builder);
    REQUIRE(loaded.Clips.has_value());
    REQUIRE(loaded.Clips->size() == 1);
    const LoadedJointChannel* const channel = ChannelOf(loaded.Clips->front(), 0);
    REQUIRE(channel != nullptr);
    CHECK(Near(Sample(channel->Scale, 0.0f), HM::Vector3(0.0f, 0.0f, 0.0f)));
    CHECK(Near(Sample(channel->Scale, 0.5f), HM::Vector3(0.5f, 0.5f, 0.5f)));
    for (const float time : { 0.0f, 0.5f, 1.0f })
    {
        CAPTURE(time);
        CHECK(DegreesBetween(Sample(channel->Rotation, time), HM::Quaternion::FromEuler(0.0f, 0.0f, 60.0f)) < 0.1f);
    }
}

TEST_CASE("FBX animation - the range of a stack decides what plays")
{
    struct Case
    {
        double Begin;
        double End;
        float  Duration;
        float  First; // x of the joint at the clip's start and end
        float  Last;
    };
    // The joint moves from x = -1 to x = 4 between -1 s and 4 s.
    const std::vector<Case> cases = {
        { -0.5, 2.0, 2.5f, -0.5f, 2.0f }, // starts before 0
        { 1.0, 1.0, 0.0f, 1.0f, 1.0f },   // one frame
        { 0.0, 0.0, 5.0f, -1.0f, 4.0f },  // no range: every key
        { 6.0, 8.0, 2.0f, 4.0f, 4.0f },   // after the last key
    };
    for (const Case& expected : cases)
    {
        CAPTURE(expected.Begin);
        FbxBuilder    builder;
        const int64_t root = builder.AddNode("Root");
        AddSkinnedTriangle(builder, { root });
        builder.AddClip(
            "Move", expected.Begin, expected.End,
            { { root, "Lcl Translation", { -1.0, 4.0 }, { { -1.0f, 0.0f, 0.0f }, { 4.0f, 0.0f, 0.0f } } } });

        const Loaded loaded = Load(builder);
        REQUIRE(loaded.Clips.has_value());
        REQUIRE(loaded.Clips->size() == 1);
        const LoadedAnimationClip& clip = loaded.Clips->front();
        CHECK(clip.Duration == doctest::Approx(expected.Duration));
        REQUIRE(ChannelOf(clip, 0) != nullptr);
        const auto& keys = ChannelOf(clip, 0)->Translation;
        CHECK(keys.Times.front() >= 0.0f);
        CHECK(Near(Sample(keys, 0.0f), HM::Vector3(expected.First, 0.0f, 0.0f), 1e-3f));
        CHECK(Near(Sample(keys, clip.Duration), HM::Vector3(expected.Last, 0.0f, 0.0f), 1e-3f));
    }
}

TEST_CASE("FBX animation - a key of a node above the joints counts between samples")
{
    // At 24 frames a second, frame 7 is not a 30th of a second.
    const double  frame = 7.0 / 24.0;
    FbxBuilder    builder;
    const int64_t armature = builder.AddNode("Armature");
    const int64_t root     = builder.AddNode("Root", {}, armature);
    AddSkinnedTriangle(builder, { root });
    builder.AddClip("Bounce", 0.0, 1.0,
                    { { armature,
                        "Lcl Translation",
                        { 0.0, frame, 1.0 },
                        { { 0.0f, 0.0f, 0.0f }, { 0.0f, 3.0f, 0.0f }, { 0.0f, 0.0f, 0.0f } } } });

    const Loaded loaded = Load(builder);
    REQUIRE(loaded.Clips.has_value());
    REQUIRE(loaded.Clips->size() == 1);
    REQUIRE(ChannelOf(loaded.Clips->front(), 0) != nullptr);
    CHECK(Near(Sample(ChannelOf(loaded.Clips->front(), 0)->Translation, static_cast<float>(frame)),
               HM::Vector3(0.0f, 3.0f, 0.0f), 1e-3f));
}
