#pragma once

#include "api/LoadedData.hpp"

#include "HedgehogMath/api/Quaternion.hpp"
#include "HedgehogMath/api/Vector.hpp"

#include "ufbx.h"

#include <cstdint>
#include <string>
#include <vector>

// What the FBX mesh and animation loaders share: a file's joints and their order, so a mesh's vertex joints
// and a clip's channels name joints alike.
namespace ContentLoader
{
    // Every skin of a file shares one skeleton: the nodes its skins are bound to and those between two of them.
    // A node above the topmost joints (Blender's Armature) is not a joint, so joint 0 stays the hips or root bone.
    struct FbxSkeleton
    {
        // Parent before child.
        std::vector<const ufbx_node*> Nodes;
        // A joint's parent joint, or -1 for a topmost one.
        std::vector<int32_t> Parents;
        // A node's joint by ufbx_node::typed_id, or -1.
        std::vector<int32_t> JointOfNode;
        // The space of the loaded vertices to the joint's space in the bind pose.
        std::vector<ufbx_matrix> InverseBind;
        // A node's mesh to the space of the loaded vertices, by ufbx_node::typed_id. That space is the world as the
        // file has it for the first mesh; a later one, and one without a skin, is placed to fit the joints it shares,
        // wherever its own node is.
        std::vector<ufbx_matrix> GeometryToMesh;

        bool IsEmpty() const { return Nodes.empty(); }
    };

    // The skin a mesh is drawn with, or null: its first that is bound to any node.
    const ufbx_skin_deformer* FindFbxSkin(const ufbx_mesh& mesh);

    // The joints alone, without InverseBind and GeometryToMesh: all a clip needs. None in a file without skins.
    FbxSkeleton FindFbxJoints(const ufbx_scene& scene);

    // The joints and how meshes are bound to them. Warns once when meshes bind their shared joints so that no
    // placement fits them all; the first bind of each joint is kept.
    FbxSkeleton FindFbxSkeleton(const ufbx_scene& scene, const std::string& path);

    // The joint a mesh without a skin moves with: the nearest above its node, or joint 0.
    uint32_t JointAbove(const ufbx_node& node, const FbxSkeleton& skeleton);

    // A joint's transform relative to its parent joint. A topmost joint's holds the nodes above it too, without the
    // shear that one scaled unevenly gives a turned joint.
    ufbx_transform JointLocalTransform(const FbxSkeleton& skeleton, size_t joint);

    // A joint's matrix taken apart. rotation is the product of the rotations that made it, used when a zero scale
    // leaves none to be read from the matrix.
    ufbx_transform ToJointTransform(const ufbx_matrix& matrix, const ufbx_quat& rotation);

    HM::Vector3    ToVector3(const ufbx_vec3& v);
    HM::Quaternion ToQuaternion(const ufbx_quat& q);

    LoadedSkin ToLoadedSkin(const FbxSkeleton& skeleton);
}
