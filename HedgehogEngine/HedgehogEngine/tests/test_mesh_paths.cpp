#include "doctest/doctest/doctest.h"

#include "HedgehogEngine/api/Containers/Mesh.hpp"
#include "HedgehogEngine/api/Containers/MeshContainer.hpp"
#include "HedgehogEngine/api/ECS/components/MeshComponent.hpp"
#include "HedgehogEngine/api/ECS/systems/MeshSystem.hpp"
#include "HedgehogEngine/api/ECS/systems/RenderSystem.hpp"
#include "HedgehogEngine/api/EngineContext.hpp"
#include "HedgehogEngine/api/Resource/ResourceCatalog.hpp"
#include "HedgehogEngine/api/Scene/SceneManager.hpp"

#include "ECS/api/ECS.hpp"
#include "FileSystem/api/FileSystem.hpp"
#include "FileSystem/tests/test_helpers.hpp"

#include <memory>
#include <string>
#include <vector>

using namespace HedgehogEngine;

namespace
{
    constexpr const char* TRIANGLE_OBJ =
        "v 0 0 0\nv 1 0 0\nv 0 1 0\nvt 0 0\nvt 1 0\nvt 0 1\nvn 0 0 1\nf 1/1/1 2/2/1 3/3/1\n";

    // An engine context with meshes:// on a temp folder holding Models/a.obj and Models/b.obj.
    struct MeshWorld
    {
        TempDir       Dir;
        EngineContext Context;
        MeshSystem&   Meshes = *Context.GetMeshSystem();
        size_t        Listed = Meshes.GetMeshes().size();

        MeshWorld()
        {
            Dir.WriteFile("Models/a.obj", TRIANGLE_OBJ);
            Dir.WriteFile("Models/b.obj", TRIANGLE_OBJ);
            auto files = std::make_unique<FS::FileSystem>();
            REQUIRE(files->RegisterPath("meshes://", Dir.Path()));
            REQUIRE(Context.GetFileSystem().Register(std::move(files)));
        }

        ECS::Entity MakeEntity(const std::string& path)
        {
            const ECS::Entity entity = Context.GetSceneManager().CreateGameObject();
            MeshComponent     mesh;
            mesh.MeshPath = path;
            Context.GetECS().AddComponent(entity, mesh);
            return entity;
        }

        MeshComponent& Mesh(ECS::Entity entity) { return Context.GetECS().GetComponent<MeshComponent>(entity); }
        void           Update(ECS::Entity entity) { Meshes.Update(Context.GetECS(), entity, Context.GetFileSystem()); }
    };

    const std::vector<std::string> SPELLINGS = { "meshes://Models\\a.obj", "meshes://Models/a.obj",
                                                 "meshes://Models/.//a.obj" };
}

TEST_CASE("Mesh paths - three spellings of one mesh load it once, the components keep their text")
{
    MeshWorld                world;
    std::vector<ECS::Entity> entities;
    for (const std::string& spelling : SPELLINGS)
        entities.push_back(world.MakeEntity(spelling));

    SUBCASE("set by a scene")
    {
        world.Meshes.Update(world.Context.GetECS(), world.Context.GetFileSystem());
    }
    SUBCASE("loaded one by one")
    {
        for (size_t i = 0; i < entities.size(); ++i)
            world.Meshes.LoadMesh(world.Context.GetECS(), entities[i], SPELLINGS[i]);
    }

    const auto index = world.Mesh(entities[0]).MeshIndex;
    REQUIRE(index.has_value());
    for (size_t i = 0; i < entities.size(); ++i)
    {
        CAPTURE(i);
        CHECK(world.Mesh(entities[i]).MeshIndex == index);
        CHECK(world.Mesh(entities[i]).MeshPath == SPELLINGS[i]); // saved as written
    }
    REQUIRE(world.Meshes.GetMeshes().size() == world.Listed + 1);
    CHECK(world.Meshes.GetMeshes()[*index] == "meshes://Models/a.obj");

    // The container loads it once, and finds it by any spelling.
    world.Context.GetResourceCatalog().Update(*world.Context.GetRenderSystem(), world.Meshes);
    const MeshContainer& container = world.Context.GetResourceCatalog().GetMeshContainer();
    CHECK(container.GetMeshCount() == world.Listed + 1);
    CHECK(container.GetMesh(*index).GetIndexCount() == 3);
    for (const std::string& spelling : SPELLINGS)
        CHECK(container.FindMesh(spelling) == static_cast<size_t>(*index));
}

TEST_CASE("Mesh paths - re-spelling a mesh keeps its index, another file changes it")
{
    MeshWorld         world;
    const ECS::Entity entity = world.MakeEntity(SPELLINGS[0]);
    world.Update(entity);
    const auto index = world.Mesh(entity).MeshIndex;
    REQUIRE(index.has_value());

    world.Mesh(entity).MeshPath = SPELLINGS[1];
    world.Update(entity);
    CHECK(world.Mesh(entity).MeshIndex == index);
    CHECK(world.Mesh(entity).MeshPath == SPELLINGS[1]);

    world.Mesh(entity).MeshPath = "meshes://Models\\b.obj";
    world.Update(entity);
    CHECK(world.Mesh(entity).MeshIndex != index);
    CHECK(world.Meshes.GetMeshes().size() == world.Listed + 2);
}

TEST_CASE("Mesh paths - assets:// is dropped, and a missing file falls back to the mesh before it")
{
    MeshWorld         world;
    const ECS::Entity entity = world.MakeEntity("assets://Models\\viking_room.obj");
    world.Update(entity);
    const auto index = world.Mesh(entity).MeshIndex;
    REQUIRE(index.has_value());
    CHECK(world.Meshes.GetMeshes()[*index] == "Models/viking_room.obj");

    world.Mesh(entity).MeshPath = "Models\\missing.obj";
    world.Update(entity);
    CHECK(world.Mesh(entity).MeshPath == "assets://Models\\viking_room.obj");
    CHECK(world.Mesh(entity).MeshIndex == index);
    CHECK(world.Meshes.GetMeshes().size() == world.Listed + 1);
}
