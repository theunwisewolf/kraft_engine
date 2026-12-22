#include "kraft_world.h"

// TODO: REMOVE
#include <kraft_includes.h>

#include <containers/kraft_array.h>
#include <renderer/kraft_renderer_frontend.h>
#include <renderer/kraft_renderer_types.h>
#include <world/kraft_components.h>
#include <world/kraft_entity.h>

// static entt::basic_registry<kraft::EntityHandleT> Registry = entt::basic_registry<kraft::EntityHandleT>();
// static kraft::Entity                              WorldRoot = kraft::Entity();

namespace kraft {

World::World() {
    EntityCount = 0;
    Entity WorldRootEntity = this->CreateEntity(S("WorldRoot"), EntityHandleInvalid);
    this->Root = WorldRootEntity.EntityHandle;
    this->Camera = kraft::Camera();
}

World::~World() {
    this->Registry.clear();
}

Entity World::GetRoot() const {
    return this->Entities.at(this->Root);
}

Entity World::CreateEntity() {
    EntityHandleT EntityHandle = Registry.create();
    Entity NewEntity = Entity(EntityHandle, this);
    this->Entities[EntityHandle] = NewEntity;
    this->EntityCount++;

    return NewEntity;
}

Entity World::CreateEntity(String8 name, EntityHandleT parent, Vec3f position, Vec3f rotation, Vec3f scale) {
    EntityHandleT EntityHandle = Registry.create();
    Entity NewEntity = Entity(EntityHandle, this);
    this->Entities[EntityHandle] = NewEntity;
    this->EntityCount++;

    Registry.emplace<MetadataComponent>(EntityHandle, name);
    Registry.emplace<RelationshipComponent>(EntityHandle, parent);
    Registry.emplace<TransformComponent>(EntityHandle, position, rotation, scale);
    if (parent != EntityHandleInvalid) {
        RelationshipComponent& Relationship = Registry.get<RelationshipComponent>(parent);
        Relationship.Children.Push(EntityHandle);
    }

    return NewEntity;
}

Entity World::CreateEntity(String8 name, const Entity& parent, Vec3f position, Vec3f rotation, Vec3f scale) {
    return this->CreateEntity(name, parent.EntityHandle, position, rotation, scale);
}

void World::DestroyEntity(Entity entity) {
    // RelationshipComponent& Relationship = Registry.get<RelationshipComponent>(Entity.EntityHandle);
    RelationshipComponent& ParentRelationship = Registry.get<RelationshipComponent>(entity.GetParent());

    for (int i = 0; i < ParentRelationship.Children.Length; i++) {
        if (ParentRelationship.Children[i] == entity.EntityHandle) {
            ParentRelationship.Children.Pop(i);
            break;
        }
    }

    Registry.destroy(entity.EntityHandle);
}

Entity World::GetEntity(EntityHandleT handle) const {
    KASSERT(handle != EntityHandleInvalid);
    return Entities.at(handle);
}

bool World::IsValidEntity(EntityHandleT handle) const {
    return Entities.contains(handle);
}

void World::Render() {
    g_Renderer->Camera = &this->Camera;
    // kraft::r::Renderer->CurrentWorld = this;

    auto Group = Registry.group<MeshComponent, TransformComponent>();
    for (auto EntityHandle : Group) {
        auto [Transform, Mesh] = Group.get<TransformComponent, MeshComponent>(EntityHandle);
        // g_Renderer->AddRenderable(kraft::r::Renderable{
        //     .ModelMatrix = Transform.ModelMatrix, // GetWorldSpaceTransformMatrix(Entity(EntityHandle, this)),
        //     .MaterialInstance = Mesh.MaterialInstance,
        //     .DrawData = Mesh.DrawData,
        //     .EntityId = (u32)EntityHandle,
        // });
    }
}

Mat4f World::GetWorldSpaceTransformMatrix(Entity E) {
    TransformComponent Transform = E.GetComponent<TransformComponent>();
    EntityHandleT ParentEntityHandle = E.GetParent();
    if (ParentEntityHandle == EntityHandleInvalid) {
        return Transform.ModelMatrix;
    }

    Entity ParentEntity = this->Entities[ParentEntityHandle];
    Mat4f ParentTransformMatrix = GetWorldSpaceTransformMatrix(ParentEntity);

    return Transform.ModelMatrix * ParentTransformMatrix;
    // return ParentTransformMatrix * Transform.ModelMatrix;
}

} // namespace kraft