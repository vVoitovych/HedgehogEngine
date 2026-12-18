#include "api/MeshLoader.hpp"

#include "api/AssetPrefetch.hpp"
#include "api/MeshLods.hpp"
#include "api/ModelFormat.hpp"

#include "FbxMeshLoader.hpp"
#include "ObjLoader.hpp"
#include "GltfMeshLoader.hpp"

#include "FileSystem/api/PathUtils.hpp"
#include "Logger/api/Logger.hpp"

namespace ContentLoader
{
    std::optional<LoadedMesh> LoadMesh(const std::string& fileName,
                                        const FS::FileSystemManager& fileSystem)
    {
        if (std::optional<LoadedMesh> prefetched = TakeMesh(fileName))
            return prefetched;
        const std::string virtualPath = FS::ToAssetVirtualPath(fileName);

        std::optional<LoadedMesh> mesh;
        switch (GetModelFormat(virtualPath))
        {
        case ModelFormat::Obj:  mesh = LoadObj(virtualPath, fileSystem); break;
        case ModelFormat::Gltf: mesh = LoadGltfMesh(virtualPath, fileSystem); break;
        case ModelFormat::Fbx:  mesh = LoadFbxMesh(virtualPath, fileSystem); break;
        default:
            LOGERROR("Unsupported mesh file format: ", virtualPath);
            return std::nullopt;
        }
        if (mesh)
        {
            std::vector<HM::Vector3> positions;
            positions.reserve(mesh->vertices.size());
            for (const LoadedVertexData& vertex : mesh->vertices)
                positions.push_back(vertex.position);
            mesh->LodIndices = GenerateMeshLods(positions, mesh->indices);
        }
        return mesh;
    }
}
