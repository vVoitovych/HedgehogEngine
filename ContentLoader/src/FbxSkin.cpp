#include "FbxSkin.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <cmath>
#include <optional>

namespace ContentLoader
{
    namespace
    {
        std::string JointName(const ufbx_node& node)
        {
            return node.is_scale_helper ? JointName(*node.parent) + " (scale)"
                                        : std::string(node.name.data, node.name.length);
        }

        // Both store columns.
        HM::Matrix4x4 ToMatrix(const ufbx_matrix& matrix)
        {
            HM::Matrix4x4 result = HM::Matrix4x4::GetIdentity();
            for (size_t column = 0; column < 4; ++column)
            {
                for (size_t row = 0; row < 3; ++row)
                {
                    result[column][row] = static_cast<float>(matrix.cols[column].v[row]);
                }
            }
            return result;
        }

        // Equal within a thousandth of the matrix's own size, which is far below a visible difference.
        bool IsNear(const ufbx_matrix& a, const ufbx_matrix& b)
        {
            ufbx_real largest    = 0.0f;
            ufbx_real difference = 0.0f;
            for (size_t i = 0; i < 12; ++i)
            {
                largest    = std::max(largest, std::abs(a.v[i]));
                difference = std::max(difference, std::abs(a.v[i] - b.v[i]));
            }
            return difference <= largest * 1e-3f;
        }

        // The nodes of every skin, and those between one and another above it.
        std::vector<bool> MarkJoints(const ufbx_scene& scene)
        {
            std::vector<bool> joints(scene.nodes.count, false);
            for (const ufbx_node* node : scene.nodes)
            {
                const ufbx_skin_deformer* const skin = node->mesh != nullptr ? FindFbxSkin(*node->mesh) : nullptr;
                if (skin == nullptr)
                {
                    continue;
                }
                for (const ufbx_skin_cluster* cluster : skin->clusters)
                {
                    const ufbx_node& bone = *cluster->bone_node;
                    joints[bone.typed_id] = true;
                    // ufbx splits a bone whose children ignore its scale in two, and binds skins to the helper node
                    // that has the scale. The bone itself has the name, the motion and those children.
                    if (bone.is_scale_helper)
                    {
                        joints[bone.parent->typed_id] = true;
                    }
                }
            }

            const std::vector<bool> bound = joints;
            for (const ufbx_node* node : scene.nodes)
            {
                if (!bound[node->typed_id])
                {
                    continue;
                }
                const ufbx_node* above = node->parent;
                while (above != nullptr && !bound[above->typed_id])
                {
                    above = above->parent;
                }
                for (const ufbx_node* between = node->parent; above != nullptr && between != above;
                     between                  = between->parent)
                {
                    joints[between->typed_id] = true;
                }
            }
            return joints;
        }

        // A node scaled to nothing has no way back from its space. Measured against the axes' own lengths, since a turned
        // node leaves a rounding error rather than zero.
        bool IsInvertible(const ufbx_matrix& matrix)
        {
            ufbx_real size = 1.0f;
            for (const ufbx_vec3& axis : { matrix.cols[0], matrix.cols[1], matrix.cols[2] })
            {
                size *= std::hypot(axis.x, axis.y, axis.z);
            }
            return std::abs(ufbx_matrix_determinant(&matrix)) > size * 1e-9;
        }

        // Where a skinned mesh goes so that its skin fits the joints that have a bind pose already: the best of its own
        // node's place and those its shared joints give. Nothing when no place can be inverted.
        std::optional<ufbx_matrix> PlaceSkinnedMesh(const ufbx_node& node, const ufbx_skin_deformer& skin,
                                                    const FbxSkeleton& skeleton, const std::vector<bool>& bound)
        {
            // Trying them all is quadratic, and in a sound file the first fits every joint.
            constexpr size_t MAX_CANDIDATES = 16;

            std::vector<const ufbx_skin_cluster*> shared;
            std::vector<ufbx_matrix>              candidates = { node.geometry_to_world };
            for (const ufbx_skin_cluster* cluster : skin.clusters)
            {
                const int32_t joint = skeleton.JointOfNode[cluster->bone_node->typed_id];
                if (bound[joint] && IsInvertible(cluster->geometry_to_bone))
                {
                    const ufbx_matrix jointToMesh = ufbx_matrix_invert(&skeleton.InverseBind[joint]);
                    shared.push_back(cluster);
                    candidates.push_back(ufbx_matrix_mul(&jointToMesh, &cluster->geometry_to_bone));
                }
            }
            for (const ufbx_skin_cluster* cluster : skin.clusters)
            {
                candidates.push_back(cluster->geometry_to_world);
            }

            std::optional<ufbx_matrix> best;
            size_t                     bestFit = 0;
            size_t                     tried   = 0;
            for (const ufbx_matrix& candidate : candidates)
            {
                if (!IsInvertible(candidate))
                {
                    continue;
                }
                if (++tried > MAX_CANDIDATES)
                {
                    break;
                }
                const ufbx_matrix meshToGeometry = ufbx_matrix_invert(&candidate);
                const size_t      fit            = std::ranges::count_if(shared, [&](const ufbx_skin_cluster* cluster)
                {
                    const ufbx_matrix inverseBind = ufbx_matrix_mul(&cluster->geometry_to_bone, &meshToGeometry);
                    return IsNear(skeleton.InverseBind[skeleton.JointOfNode[cluster->bone_node->typed_id]], inverseBind);
                });
                if (!best || fit > bestFit)
                {
                    best    = candidate;
                    bestFit = fit;
                }
                if (fit == shared.size())
                {
                    break;
                }
            }
            return best;
        }

        // Sets each bound joint's inverse bind from the first mesh that has it, and places the meshes by them.
        void BindSkins(const ufbx_scene& scene, const std::string& path, FbxSkeleton& skeleton)
        {
            std::vector<bool> bound(skeleton.Nodes.size(), false);
            bool              warned = false;
            for (const ufbx_node* node : scene.nodes)
            {
                const ufbx_skin_deformer* const skin = node->mesh != nullptr ? FindFbxSkin(*node->mesh) : nullptr;
                if (skin == nullptr)
                {
                    continue;
                }
                const std::optional<ufbx_matrix> geometryToMesh = PlaceSkinnedMesh(*node, *skin, skeleton, bound);
                if (!geometryToMesh)
                {
                    continue;
                }
                skeleton.GeometryToMesh[node->typed_id] = *geometryToMesh;
                const ufbx_matrix meshToGeometry        = ufbx_matrix_invert(&*geometryToMesh);
                for (const ufbx_skin_cluster* cluster : skin->clusters)
                {
                    if (!IsInvertible(cluster->geometry_to_bone))
                    {
                        continue;
                    }
                    const int32_t     joint       = skeleton.JointOfNode[cluster->bone_node->typed_id];
                    const ufbx_matrix inverseBind = ufbx_matrix_mul(&cluster->geometry_to_bone, &meshToGeometry);
                    if (!bound[joint])
                    {
                        bound[joint]                = true;
                        skeleton.InverseBind[joint] = inverseBind;
                    }
                    else if (!warned && !IsNear(skeleton.InverseBind[joint], inverseBind))
                    {
                        warned = true;
                        LOGWARNING("FBX [", path, "] binds joint ", JointName(*cluster->bone_node),
                                   " in two ways; the first is used, so what follows the other may be deformed.");
                    }
                }
            }
        }

        // Puts each mesh without a skin where its joint carries it from the bind pose to its place in the file.
        void PlaceMeshesWithoutSkin(const ufbx_scene& scene, FbxSkeleton& skeleton)
        {
            for (const ufbx_node* node : scene.nodes)
            {
                if (node->mesh == nullptr || FindFbxSkin(*node->mesh) != nullptr)
                {
                    continue;
                }
                // From the mesh up to its joint, so a joint scaled to nothing does not flatten it.
                ufbx_matrix      toJoint = node->geometry_to_node;
                const ufbx_node* above   = node;
                while (above != nullptr && skeleton.JointOfNode[above->typed_id] < 0)
                {
                    toJoint = ufbx_matrix_mul(&above->node_to_parent, &toJoint);
                    above   = above->parent;
                }
                if (above == nullptr && IsInvertible(skeleton.Nodes[0]->node_to_world))
                {
                    const ufbx_matrix worldToJoint = ufbx_matrix_invert(&skeleton.Nodes[0]->node_to_world);
                    toJoint                        = ufbx_matrix_mul(&worldToJoint, &toJoint);
                }
                const ufbx_matrix jointToMesh = ufbx_matrix_invert(&skeleton.InverseBind[JointAbove(*node, skeleton)]);
                skeleton.GeometryToMesh[node->typed_id] = ufbx_matrix_mul(&jointToMesh, &toJoint);
            }
        }
    }

    HM::Vector3 ToVector3(const ufbx_vec3& v)
    {
        return HM::Vector3(static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z));
    }

    HM::Quaternion ToQuaternion(const ufbx_quat& q)
    {
        return HM::Quaternion(static_cast<float>(q.x), static_cast<float>(q.y), static_cast<float>(q.z),
                              static_cast<float>(q.w))
            .Normalize();
    }

    const ufbx_skin_deformer* FindFbxSkin(const ufbx_mesh& mesh)
    {
        const auto found = std::ranges::find_if(mesh.skin_deformers, [](const ufbx_skin_deformer* skin)
        { return skin->clusters.count > 0; });
        return found != mesh.skin_deformers.end() ? *found : nullptr;
    }

    FbxSkeleton FindFbxJoints(const ufbx_scene& scene)
    {
        FbxSkeleton             skeleton;
        const std::vector<bool> joints = MarkJoints(scene);
        skeleton.JointOfNode.assign(scene.nodes.count, -1);
        // ufbx lists a node after its parent.
        for (const ufbx_node* node : scene.nodes)
        {
            if (!joints[node->typed_id])
            {
                continue;
            }
            skeleton.JointOfNode[node->typed_id] = static_cast<int32_t>(skeleton.Nodes.size());
            skeleton.Nodes.push_back(node);
            skeleton.Parents.push_back(node->parent != nullptr ? skeleton.JointOfNode[node->parent->typed_id] : -1);
        }
        return skeleton;
    }

    FbxSkeleton FindFbxSkeleton(const ufbx_scene& scene, const std::string& path)
    {
        FbxSkeleton skeleton = FindFbxJoints(scene);
        skeleton.GeometryToMesh.reserve(scene.nodes.count);
        for (const ufbx_node* node : scene.nodes)
        {
            skeleton.GeometryToMesh.push_back(node->geometry_to_world);
        }
        for (const ufbx_node* node : skeleton.Nodes)
        {
            // A node no skin is bound to keeps its place in the file; the others are set below. Only what it carries is
            // placed by it, so any matrix does when it is scaled to nothing.
            skeleton.InverseBind.push_back(IsInvertible(node->node_to_world) ? ufbx_matrix_invert(&node->node_to_world)
                                                                             : ufbx_identity_matrix);
        }

        BindSkins(scene, path, skeleton);
        if (!skeleton.IsEmpty())
        {
            PlaceMeshesWithoutSkin(scene, skeleton);
        }
        return skeleton;
    }

    uint32_t JointAbove(const ufbx_node& node, const FbxSkeleton& skeleton)
    {
        for (const ufbx_node* above = &node; above != nullptr; above = above->parent)
        {
            if (skeleton.JointOfNode[above->typed_id] >= 0)
            {
                return static_cast<uint32_t>(skeleton.JointOfNode[above->typed_id]);
            }
        }
        return 0;
    }

    ufbx_transform JointLocalTransform(const FbxSkeleton& skeleton, size_t joint)
    {
        const ufbx_node& node = *skeleton.Nodes[joint];
        if (skeleton.Parents[joint] >= 0)
        {
            return node.local_transform;
        }
        ufbx_quat rotation = node.local_transform.rotation;
        for (const ufbx_node* above = node.parent; above != nullptr; above = above->parent)
        {
            rotation = ufbx_quat_mul(above->local_transform.rotation, rotation);
        }
        return ToJointTransform(node.node_to_world, rotation);
    }

    ufbx_transform ToJointTransform(const ufbx_matrix& matrix, const ufbx_quat& rotation)
    {
        ufbx_transform transform = ufbx_matrix_to_transform(&matrix);
        if (!IsInvertible(matrix))
        {
            transform.rotation = rotation;
        }
        return transform;
    }

    LoadedSkin ToLoadedSkin(const FbxSkeleton& skeleton)
    {
        LoadedSkin skin;
        skin.Joints.reserve(skeleton.Nodes.size());
        for (size_t i = 0; i < skeleton.Nodes.size(); ++i)
        {
            const ufbx_node&     node  = *skeleton.Nodes[i];
            const ufbx_transform local = JointLocalTransform(skeleton, i);

            LoadedJoint joint;
            joint.Name              = JointName(node);
            joint.Parent            = skeleton.Parents[i];
            joint.InverseBindMatrix = ToMatrix(skeleton.InverseBind[i]);
            joint.Translation       = ToVector3(local.translation);
            joint.Rotation          = ToQuaternion(local.rotation);
            joint.Scale             = ToVector3(local.scale);
            skin.Joints.push_back(std::move(joint));
        }
        return skin;
    }
}
