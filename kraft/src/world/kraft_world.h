#pragma once

#include <entt/entt.h>

namespace entt {
template<typename, typename>
class basic_registry;
}

namespace kraft {

struct Entity;
struct Material;

struct World
{
    using RegistryType = entt::basic_registry<kraft::EntityHandleT>;
    friend struct Entity;
    u64           EntityCount = 0;
    EntityHandleT Root;
    EntityHandleT GlobalLight = EntityHandleInvalid;
    Camera        Camera;

    World();
    ~World();

    Entity GetRoot() const;
    Entity GetEntity(EntityHandleT handle) const;
    bool   IsValidEntity(EntityHandleT handle) const;

    Entity CreateEntity();
    Entity CreateEntity(String8 name, EntityHandleT parent, Vec3f position = Vec3fZero, Vec3f rotation = Vec3fZero, Vec3f scale = Vec3fOne);
    Entity CreateEntity(String8 name, const Entity& parent, Vec3f position = Vec3fZero, Vec3f rotation = Vec3fZero, Vec3f scale = Vec3fOne);
    void   DestroyEntity(Entity entity);

    void                       Render();
    Mat4f                      GetWorldSpaceTransformMatrix(Entity E);
    KRAFT_INLINE RegistryType& GetRegistry()
    {
        return Registry;
    }

private:
    RegistryType Registry;

    FlatHashMap<EntityHandleT, Entity> Entities;
};

} // namespace kraft