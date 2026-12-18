#include "splitter/ecs/World.hpp"

#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"

namespace splitter {

World::World() : m_registry(std::make_unique<ComponentRegistry>()) {
    registerCoreComponents(*m_registry);
}

void registerCoreComponents(ComponentRegistry& registry) {
    registry.add<Name>("Name").field("value", &Name::value);
    registry.add<Transform2D>("Transform2D")
        .field("position", &Transform2D::position)
        .angle("rotation", &Transform2D::rotation)
        .field("scale", &Transform2D::scale);
    registry.add<Transform3D>("Transform3D")
        .field("position", &Transform3D::position)
        .field("rotation", &Transform3D::rotation)
        .field("scale", &Transform3D::scale);
    registry.add<LocalTransform2D>("LocalTransform2D")
        .field("position", &LocalTransform2D::position)
        .angle("rotation", &LocalTransform2D::rotation)
        .field("scale", &LocalTransform2D::scale);
    registry.add<LocalTransform3D>("LocalTransform3D")
        .field("position", &LocalTransform3D::position)
        .field("rotation", &LocalTransform3D::rotation)
        .field("scale", &LocalTransform3D::scale);
}

World::~World() = default;

Entity World::create() {
    std::uint32_t index = 0;
    if (!m_freeList.empty()) {
        index = m_freeList.back();
        m_freeList.pop_back();
    } else {
        index = static_cast<std::uint32_t>(m_generations.size());
        m_generations.push_back(0);
        m_used.push_back(false);
    }
    m_used[index] = true;
    ++m_alive;
    return {index, m_generations[index]};
}

Entity World::create(std::string name) {
    const Entity entity = create();
    add<Name>(entity, Name{std::move(name)});
    return entity;
}

void World::destroy(Entity entity) {
    if (!alive(entity)) {
        return;
    }
    if (const auto* node = get<detail::HierarchyNode>(entity)) {
        // Children go with their parent. Copy: destroying one edits the list.
        const std::vector<Entity> children = node->children;
        for (const Entity child : children) {
            destroy(child);
        }
        setParent(entity, kNullEntity);
    }
    for (auto& pool : m_pools) {
        if (pool) {
            pool->remove(entity.index);
        }
    }
    m_used[entity.index] = false;
    ++m_generations[entity.index];
    m_freeList.push_back(entity.index);
    --m_alive;
}

bool World::alive(Entity entity) const {
    return entity.index < m_generations.size() && m_used[entity.index] &&
           m_generations[entity.index] == entity.generation;
}

void World::clear() {
    for (auto& pool : m_pools) {
        if (pool) {
            pool->clear();
        }
    }
    for (std::uint32_t i = 0; i < m_generations.size(); ++i) {
        if (m_used[i]) {
            ++m_generations[i];
        }
    }
    m_used.assign(m_used.size(), false);
    m_freeList.clear();
    // Hand out slots from 0 again, in order, so reloading a scene gives the same layout.
    for (std::uint32_t i = static_cast<std::uint32_t>(m_generations.size()); i > 0; --i) {
        m_freeList.push_back(i - 1);
    }
    m_alive = 0;
}

std::vector<Entity> World::entities() const {
    std::vector<Entity> result;
    result.reserve(m_alive);
    for (std::uint32_t i = 0; i < m_generations.size(); ++i) {
        if (m_used[i]) {
            result.push_back({i, m_generations[i]});
        }
    }
    return result;
}

Entity World::findByName(std::string_view name) const {
    const auto* pool = const_cast<World*>(this)->findPool<Name>();
    if (pool == nullptr) {
        return kNullEntity;
    }
    Entity best = kNullEntity;
    for (std::size_t i = 0; i < pool->dense.size(); ++i) {
        if (pool->data[i].value == name) {
            const std::uint32_t index = pool->dense[i];
            if (!best.valid() || index < best.index) {
                best = {index, m_generations[index]};
            }
        }
    }
    return best;
}

Entity World::parentOf(Entity entity) const {
    const auto* node = get<detail::HierarchyNode>(entity);
    return node == nullptr ? kNullEntity : node->parent;
}

const std::vector<Entity>& World::childrenOf(Entity entity) const {
    static const std::vector<Entity> none;
    const auto* node = get<detail::HierarchyNode>(entity);
    return node == nullptr ? none : node->children;
}

bool World::isDescendant(Entity entity, Entity ancestor) const {
    if (!alive(ancestor)) {
        return false;
    }
    for (Entity e = parentOf(entity); e.valid(); e = parentOf(e)) {
        if (e == ancestor) {
            return true;
        }
    }
    return false;
}

std::string_view World::nameOf(Entity entity) const {
    const Name* name = get<Name>(entity);
    return name == nullptr ? std::string_view{} : std::string_view{name->value};
}

} // namespace splitter
