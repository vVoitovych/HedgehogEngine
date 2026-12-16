#include "FbxSkin.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <cmath>

namespace ContentLoader
{
    namespace
    {
        HM::Quaternion ToQuaternion(const ufbx_quat& q)
        {
            return HM::Quaternion(static_cast<float>(q.x), static_cast<float>(q.y), static_cast<float>(q.z),
                                  static_cast<float>(q.w))
                .Normalize();
        }

        HM::Vector3 ToVector3(const ufbx_vec3& v)
        {
            return HM::Vector3(static_cast<float>(v.x), static_cast<float>(v.y), static_cast<float>(v.z));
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
                    joints[cluster->bone_node->typed_id] = true;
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

        // Sets each bound joint's inverse bind from the first mesh that has it, and places the later meshes by it.
        void BindSkins(const ufbx_scene& scene, const std::string& path, FbxSkeleton& skeleton)
        {
            std::vector<bool> seen(skeleton.Nodes.size(), false);
            bool              warned = false;
            for (const ufbx_node* node : scene.nodes)
            {
                const ufbx_skin_deformer* const skin = node->mesh != nullptr ? FindFbxSkin(*node->mesh) : nullptr;
                if (skin == nullptr)
                {
                    continue;
                }
                for (const ufbx_skin_cluster* cluster : skin->clusters)
                {
                    const auto joint = static_cast<size_t>(skeleton.JointOfNode[cluster->bone_node->typed_id]);
                    if (seen[joint])
                    {
                        const ufbx_matrix jointToMesh = ufbx_matrix_invert(&skeleton.InverseBind[joint]);
                        skeleton.GeometryToMesh[node->typed_id] = ufbx_matrix_mul(&jointToMesh, &cluster->geometry_to_bone);
                        break;
                    }
                }
                const ufbx_matrix meshToGeometry = ufbx_matrix_invert(&skeleton.GeometryToMesh[node->typed_id]);
                for (const ufbx_skin_cluster* cluster : skin->clusters)
                {
                    const auto        joint = static_cast<size_t>(skeleton.JointOfNode[cluster->bone_node->typed_id]);
                    const ufbx_matrix inverseBind = ufbx_matrix_mul(&cluster->geometry_to_bone, &meshToGeometry);
                    if (!seen[joint])
                    {
                        seen[joint]                 = true;
                        skeleton.InverseBind[joint] = inverseBind;
                    }
                    else if (!warned && !IsNear(skeleton.InverseBind[joint], inverseBind))
                    {
                        warned = true;
                        LOGWARNING("FBX [", path, "] binds joint ", cluster->bone_node->name.data,
                                   " differently in two meshes; the first is used, so the other may be deformed.");
                    }
                }
            }
        }

        void PlaceMeshesWithoutSkin(const ufbx_scene& scene, FbxSkeleton& skeleton)
        {
            for (const ufbx_node* node : scene.nodes)
            {
                if (node->mesh == nullptr || FindFbxSkin(*node->mesh) != nullptr)
                {
                    continue;
                }
                // Where the node would be with its joint in the bind pose, so that the joint carries it from there.
                const uint32_t    joint        = JointAbove(*node, skeleton);
                const ufbx_matrix jointToMesh  = ufbx_matrix_invert(&skeleton.InverseBind[joint]);
                const ufbx_matrix worldToJoint = ufbx_matrix_invert(&skeleton.Nodes[joint]->node_to_world);
                const ufbx_matrix worldToMesh  = ufbx_matrix_mul(&jointToMesh, &worldToJoint);
                skeleton.GeometryToMesh[node->typed_id] = ufbx_matrix_mul(&worldToMesh, &node->geometry_to_world);
            }
        }
    }

    const ufbx_skin_deformer* FindFbxSkin(const ufbx_mesh& mesh)
    {
        if (mesh.skin_deformers.count == 0 || mesh.skin_deformers.data[0]->clusters.count == 0)
        {
            return nullptr;
        }
        return mesh.skin_deformers.data[0];
    }

    FbxSkeleton FindFbxSkeleton(const ufbx_scene& scene, const std::string& path)
    {
        FbxSkeleton skeleton;
        skeleton.GeometryToMesh.reserve(scene.nodes.count);
        for (const ufbx_node* node : scene.nodes)
        {
            skeleton.GeometryToMesh.push_back(node->geometry_to_world);
        }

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
            // A node no skin is bound to keeps its place in the file; the others are set below.
            skeleton.InverseBind.push_back(ufbx_matrix_invert(&node->node_to_world));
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
        return skeleton.Parents[joint] >= 0 ? node.local_transform : ufbx_matrix_to_transform(&node.node_to_world);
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
            joint.Name              = std::string(node.name.data, node.name.length);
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
