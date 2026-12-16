#include "FbxMeshLoader.hpp"

#include "FbxScene.hpp"
#include "FbxSkin.hpp"
#include "api/Tangents.hpp"

#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace ContentLoader
{
    namespace
    {
        // A mesh is added once per node that draws it, so a small file may ask for any number of triangles.
        // More than this is refused; it keeps the indices far inside 32 bits.
        constexpr uint64_t MAX_TRIANGLES = 20'000'000;

        // ufbx_generate_indices compares vertices byte by byte, so this has no padding to differ in.
        struct FbxVertex
        {
            float Position[3];
            float Normal[3];
            float Uv[2];
            // All zero in a file without skins.
            uint32_t Joints[4];
            float    Weights[4];
        };
        static_assert(sizeof(FbxVertex) == 16 * sizeof(float));

        // Adding zero turns -0 into +0, which are equal and differ in their bytes.
        float ToFloat(ufbx_real value) { return static_cast<float>(value) + 0.0f; }

        // The file's material a node's face is drawn with, as an index into ufbx_scene::materials, or -1.
        int32_t MaterialOfFace(const ufbx_node& node, const ufbx_mesh& mesh, size_t face)
        {
            // ufbx leaves face_material out when the mesh's first instance has no materials.
            const uint32_t slot = face < mesh.face_material.count ? mesh.face_material.data[face] : 0;
            // An instance may have materials of its own.
            const ufbx_material_list& materials = node.materials.count > 0 ? node.materials : mesh.materials;
            return slot < materials.count ? static_cast<int32_t>(materials.data[slot]->typed_id) : -1;
        }

        // Binds a corner to the four strongest joints of its skin, their weights summing to 1, or to joint 0 when it
        // has none. Returns whether it had to leave any out.
        bool BindToSkin(const ufbx_skin_deformer& skin, const FbxSkeleton& skeleton, uint32_t vertex, FbxVertex& corner)
        {
            corner.Weights[0] = 1.0f;
            if (vertex >= skin.vertices.count)
            {
                return false;
            }
            // ufbx sorts a vertex's weights, strongest first.
            const ufbx_skin_vertex& influences = skin.vertices.data[vertex];
            const auto weight = [&](uint32_t i) -> const ufbx_skin_weight&
            { return skin.weights.data[influences.weight_begin + i]; };

            uint32_t  count = 0;
            ufbx_real sum   = 0.0f;
            while (count < influences.num_weights && weight(count).weight > 0.0f)
            {
                sum += count < 4 ? weight(count).weight : 0.0f;
                ++count;
            }
            for (uint32_t i = 0; i < std::min(count, 4u); ++i)
            {
                const ufbx_node& bone = *skin.clusters.data[weight(i).cluster_index]->bone_node;
                corner.Joints[i]      = static_cast<uint32_t>(skeleton.JointOfNode[bone.typed_id]);
                corner.Weights[i]     = ToFloat(weight(i).weight / sum);
            }
            return count > 4;
        }

        // The mesh of one node as a triangle list one entry per corner. Sets droppedInfluences
        // when a vertex is bound to more than four joints.
        std::vector<FbxVertex> ReadCorners(const ufbx_node& node, const ufbx_mesh& mesh, const FbxSkeleton& skeleton,
                                           bool& droppedInfluences)
        {
            const ufbx_skin_deformer* const skin         = FindFbxSkin(mesh);
            const uint32_t                  joint        = skeleton.IsEmpty() ? 0 : JointAbove(node, skeleton);
            const ufbx_matrix&              toMesh       = skeleton.GeometryToMesh[node.typed_id];
            const ufbx_matrix               normalToMesh = ufbx_matrix_for_normals(&toMesh);
            const bool                      mirrored     = ufbx_matrix_determinant(&toMesh) < 0.0f;

            std::vector<uint32_t>  triangles(mesh.max_face_triangles * 3);
            std::vector<FbxVertex> corners;
            corners.reserve(mesh.num_triangles * 3);
            for (size_t i = 0; i < mesh.faces.count; ++i)
            {
                const uint32_t triangleCount =
                    ufbx_triangulate_face(triangles.data(), triangles.size(), &mesh, mesh.faces.data[i]);
                for (uint32_t triangle = 0; triangle < triangleCount; ++triangle)
                {
                    uint32_t* const corner = &triangles[triangle * 3];
                    if (mirrored)
                    {
                        std::swap(corner[1], corner[2]);
                    }
                    for (size_t slot = 0; slot < 3; ++slot)
                    {
                        const uint32_t  index    = corner[slot];
                        const ufbx_vec3 position = ufbx_transform_position(
                            &toMesh, ufbx_get_vertex_vec3(&mesh.vertex_position, index));
                        const ufbx_vec3 normal = ufbx_vec3_normalize(ufbx_transform_direction(
                            &normalToMesh, ufbx_get_vertex_vec3(&mesh.vertex_normal, index)));
                        // FBX's v goes up, the engine's down.
                        const ufbx_vec2 uv = mesh.vertex_uv.exists ? ufbx_get_vertex_vec2(&mesh.vertex_uv, index)
                                                                   : ufbx_vec2{ 0.0f, 1.0f };
                        FbxVertex& vertex = corners.emplace_back(
                            FbxVertex{ { ToFloat(position.x), ToFloat(position.y), ToFloat(position.z) },
                                       { ToFloat(normal.x), ToFloat(normal.y), ToFloat(normal.z) },
                                       { ToFloat(uv.x), ToFloat(1.0f - uv.y) } });
                        if (skin != nullptr)
                        {
                            droppedInfluences |= BindToSkin(*skin, skeleton, mesh.vertex_indices.data[index], vertex);
                        }
                        else if (!skeleton.IsEmpty())
                        {
                            vertex.Joints[0]  = joint;
                            vertex.Weights[0] = 1.0f;
                        }
                    }
                }
            }
            return corners;
        }

        // Appends one node's mesh, its equal corners welded. Logs and returns false on failure.
        bool AppendNode(const ufbx_node& node, const FbxSkeleton& skeleton, const std::string& path, LoadedMesh& loaded,
                        bool& droppedInfluences)
        {
            std::vector<FbxVertex> corners = ReadCorners(node, *node.mesh, skeleton, droppedInfluences);
            if (corners.empty())
            {
                return true;
            }

            std::vector<uint32_t>    indices(corners.size());
            const ufbx_vertex_stream stream{ corners.data(), corners.size(), sizeof(FbxVertex) };
            ufbx_error               error{};
            const size_t             vertexCount =
                ufbx_generate_indices(&stream, 1, indices.data(), indices.size(), nullptr, &error);
            if (error.type != UFBX_ERROR_NONE)
            {
                LOGERROR("Failed to index FBX [", path,
                         "]: ", std::string(error.description.data, error.description.length));
                return false;
            }

            const auto baseVertex = static_cast<uint32_t>(loaded.vertices.size());
            for (size_t i = 0; i < vertexCount; ++i)
            {
                const FbxVertex& corner = corners[i];
                LoadedVertexData vertex;
                vertex.position = HM::Vector3(corner.Position[0], corner.Position[1], corner.Position[2]);
                vertex.normal   = HM::Vector3(corner.Normal[0], corner.Normal[1], corner.Normal[2]);
                vertex.uv       = HM::Vector2(corner.Uv[0], corner.Uv[1]);
                loaded.vertices.push_back(vertex);
                if (!skeleton.IsEmpty())
                {
                    loaded.Joints.push_back(
                        HM::Vector4u(corner.Joints[0], corner.Joints[1], corner.Joints[2], corner.Joints[3]));
                    loaded.Weights.push_back(
                        HM::Vector4(corner.Weights[0], corner.Weights[1], corner.Weights[2], corner.Weights[3]));
                }
            }
            for (const uint32_t index : indices)
            {
                loaded.indices.push_back(baseVertex + index);
            }
            return true;
        }

        // The first drawn face's material, with one warning when other faces use another.
        int32_t FindMaterial(const ufbx_scene& scene, const std::string& path)
        {
            bool    seen  = false;
            int32_t first = -1;
            for (const ufbx_node* node : scene.nodes)
            {
                if (node->mesh == nullptr)
                {
                    continue;
                }
                for (size_t face = 0; face < node->mesh->faces.count; ++face)
                {
                    if (node->mesh->faces.data[face].num_indices < 3)
                    {
                        continue;
                    }
                    const int32_t material = MaterialOfFace(*node, *node->mesh, face);
                    if (!seen)
                    {
                        seen  = true;
                        first = material;
                    }
                    else if (material != first)
                    {
                        LOGWARNING("FBX [" + path + "] uses more than one material; the mesh is drawn with its first, "
                                   "material " + std::to_string(first) + ".");
                        return first;
                    }
                }
            }
            return first;
        }
    }

    std::optional<LoadedMesh> LoadFbxMesh(const std::string& path)
    {
        const FbxScene scene = LoadFbxScene(path);
        if (!scene)
        {
            return std::nullopt;
        }

        uint64_t triangles = 0;
        for (const ufbx_node* node : scene->nodes)
        {
            triangles += node->mesh != nullptr ? node->mesh->num_triangles : 0;
        }
        if (triangles > MAX_TRIANGLES)
        {
            LOGERROR("FBX [", path, "] has ", triangles, " triangles, instances included; the most is ", MAX_TRIANGLES);
            return std::nullopt;
        }

        const FbxSkeleton skeleton          = FindFbxSkeleton(*scene, path);
        bool              droppedInfluences = false;
        LoadedMesh        loaded;
        for (const ufbx_node* node : scene->nodes)
        {
            if (node->mesh != nullptr && !AppendNode(*node, skeleton, path, loaded, droppedInfluences))
            {
                return std::nullopt;
            }
        }
        if (loaded.indices.empty())
        {
            LOGERROR("FBX [", path, "] has no mesh");
            return std::nullopt;
        }
        if (!skeleton.IsEmpty())
        {
            loaded.Skin = ToLoadedSkin(skeleton);
        }
        if (droppedInfluences)
        {
            LOGWARNING("FBX [", path, "] binds vertices to more than 4 joints; the strongest 4 are kept.");
        }
        loaded.MaterialIndex = FindMaterial(*scene, path);
        GenerateTangents(loaded.vertices, loaded.indices);

        LOGINFO("Model [", path, "] loaded with ", loaded.vertices.size(), " vertices and ", loaded.indices.size(),
                " indices!");
        return loaded;
    }
}
