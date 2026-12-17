#include "HedgehogEngine/api/ECS/systems/MeshSystem.hpp"
#include "HedgehogEngine/api/Resource/ResourceCatalog.hpp"
#include "FileSystem/api/PathUtils.hpp"
#include "Logger/api/Logger.hpp"

#include <algorithm>
#include <utility>

namespace HedgehogEngine
{
    const std::string MeshSystem::sDefaultMeshPath   = "engine://Content/Models/Default/cube.obj";
    const std::string MeshSystem::sDefaultSpherePath = "engine://Content/Models/Default/sphere.obj";

    MeshSystem::MeshSystem()
    {
        AddMeshPath(sDefaultMeshPath);
        AddMeshPath(sDefaultSpherePath);
    }

    void MeshSystem::OnRegister(ECS::ECS& ecs)
    {
        m_Catalog = ecs.GetServices().Find<ResourceCatalog>();
    }

    void MeshSystem::OnUnregister(ECS::ECS& /*ecs*/)
    {
        m_Catalog = nullptr;
    }

    ECS::SystemPhase MeshSystem::GetPhase() const
    {
        return ECS::SystemPhase::Sync;
    }

    void MeshSystem::OnFrame(ECS::ECS& /*ecs*/, const ECS::FrameContext& /*ctx*/)
    {
        if (m_Catalog)
            m_Catalog->UpdateMeshes(*this);
    }

    void MeshSystem::Update(ECS::ECS& ecs, ECS::Entity entity,
                             const FS::FileSystemManager& fileSystem)
    {
        auto& meshComponent = ecs.GetComponent<MeshComponent>(entity);
        if (meshComponent.MeshIndex.has_value())
        {
            size_t index = meshComponent.MeshIndex.value();
            if (m_MeshPaths[index] != FS::MakeAssetKey(meshComponent.MeshPath))
                CheckMeshPath(meshComponent, meshComponent.CachedMeshPath, fileSystem);
        }
        else
        {
            CheckMeshPath(meshComponent, sDefaultMeshPath, fileSystem);
        }
    }

    void MeshSystem::Update(ECS::ECS& ecs, const FS::FileSystemManager& fileSystem)
    {
        for (auto& entity : m_Entities)
        {
            auto& meshComponent = ecs.GetComponent<MeshComponent>(entity);
            if (meshComponent.MeshIndex.has_value())
            {
                size_t index = meshComponent.MeshIndex.value();
                if (m_MeshPaths[index] != FS::MakeAssetKey(meshComponent.MeshPath))
                    CheckMeshPath(meshComponent, meshComponent.CachedMeshPath, fileSystem);
            }
            else
            {
                CheckMeshPath(meshComponent, sDefaultMeshPath, fileSystem);
            }
        }
    }

    bool MeshSystem::ShouldUpdateMeshContainer() const
    {
        return m_UpdateMeshContainer;
    }

    void MeshSystem::MeshContainerUpdated()
    {
        m_UpdateMeshContainer = false;
    }

    const std::vector<std::string>& MeshSystem::GetMeshes() const
    {
        return m_MeshPaths;
    }

    std::vector<ECS::Entity> MeshSystem::GetEntities() const
    {
        return m_Entities;
    }

    void MeshSystem::AddMeshPath(const std::string& meshPath)
    {
        m_MeshPaths.push_back(FS::MakeAssetKey(meshPath));
    }

    void MeshSystem::LoadMesh(ECS::ECS& ecs, ECS::Entity entity, const std::string& relativePath)
    {
        auto& meshComponent      = ecs.GetComponent<MeshComponent>(entity);
        meshComponent.MeshPath = relativePath;

        std::string key = FS::MakeAssetKey(relativePath);
        auto        it  = std::find(m_MeshPaths.begin(), m_MeshPaths.end(), key);
        if (it == m_MeshPaths.end())
        {
            meshComponent.MeshIndex = static_cast<uint64_t>(m_MeshPaths.size());
            m_MeshPaths.push_back(std::move(key));
            m_UpdateMeshContainer = true;
        }
        else
        {
            meshComponent.MeshIndex = static_cast<uint64_t>(it - m_MeshPaths.begin());
        }
        meshComponent.CachedMeshPath = relativePath;
    }

    void MeshSystem::CheckMeshPath(MeshComponent& meshComponent, const std::string& fallbackPath,
                                    const FS::FileSystemManager& fileSystem)
    {
        std::string key = FS::MakeAssetKey(meshComponent.MeshPath);
        auto        it  = std::find(m_MeshPaths.begin(), m_MeshPaths.end(), key);
        if (it != m_MeshPaths.end())
        {
            uint64_t newIndex              = static_cast<uint64_t>(it - m_MeshPaths.begin());
            meshComponent.MeshIndex      = newIndex;
            meshComponent.CachedMeshPath = meshComponent.MeshPath;
        }
        else
        {
            if (fileSystem.Exists(FS::ToAssetVirtualPath(key)))
            {
                meshComponent.CachedMeshPath = meshComponent.MeshPath;
                meshComponent.MeshIndex      = m_MeshPaths.size();
                m_MeshPaths.push_back(std::move(key));
                m_UpdateMeshContainer = true;
            }
            else
            {
                LOGERROR("Wrong file path: ", meshComponent.MeshPath);
                meshComponent.MeshPath = fallbackPath;
            }
        }
    }
}
