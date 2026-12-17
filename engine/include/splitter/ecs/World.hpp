#pragma once

#include "splitter/ecs/Entity.hpp"

#include <cassert>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace splitter {

class ComponentRegistry;

/// Every entity may carry a name. Scene files refer to entities by name, and
/// scripts look them up with World::findByName.
struct Name {
    std::string value;
};

namespace detail {

/// Dense, process-wide id for each component type, assigned on first use.
inline std::size_t nextComponentTypeId() {
    static std::size_t counter = 0;
    return counter++;
}
template <typename T> std::size_t componentTypeId() {
    static const std::size_t id = nextComponentTypeId();
    return id;
}

struct PoolBase {
    virtual ~PoolBase() = default;
    virtual void remove(std::uint32_t index) = 0;
    [[nodiscard]] virtual bool has(std::uint32_t index) const = 0;
    virtual void clear() = 0;
};

/// Sparse set: `sparse[entityIndex]` points into the packed `dense`/`data`
/// arrays, so lookup, insert, and remove are O(1) and iteration is a linear
/// walk over tightly packed components.
template <typename T> struct Pool final : PoolBase {
    static constexpr std::uint32_t kEmpty = 0xFFFFFFFFu;
    std::vector<std::uint32_t> sparse;
    std::vector<std::uint32_t> dense;
    std::vector<T> data;

    [[nodiscard]] bool has(std::uint32_t index) const override {
        return index < sparse.size() && sparse[index] != kEmpty;
    }
    T* find(std::uint32_t index) { return has(index) ? &data[sparse[index]] : nullptr; }

    T& insert(std::uint32_t index, T value) {
        if (has(index)) {
            data[sparse[index]] = std::move(value);
            return data[sparse[index]];
        }
        if (index >= sparse.size()) {
            sparse.resize(static_cast<std::size_t>(index) + 1, kEmpty);
        }
        sparse[index] = static_cast<std::uint32_t>(dense.size());
        dense.push_back(index);
        data.push_back(std::move(value));
        return data.back();
    }

    void remove(std::uint32_t index) override {
        if (!has(index)) {
            return;
        }
        const std::uint32_t slot = sparse[index];
        const std::uint32_t last = static_cast<std::uint32_t>(dense.size() - 1);
        if (slot != last) {
            dense[slot] = dense[last];
            data[slot] = std::move(data[last]);
            sparse[dense[slot]] = slot;
        }
        dense.pop_back();
        data.pop_back();
        sparse[index] = kEmpty;
    }

    void clear() override {
        sparse.clear();
        dense.clear();
        data.clear();
    }
};

/// Parent and children of one entity. Kept by World::setParent; use the
/// World functions rather than this.
struct HierarchyNode {
    Entity parent;
    std::vector<Entity> children;
};

} // namespace detail

/// The ECS world: owns entities and their components.
///
/// Components are plain structs. Any copyable struct can be a component; to
/// appear in scene files, scripts, and the editor it must also be registered
/// in the world's ComponentRegistry (see ecs/Reflection.hpp).
///
/// Rules of thumb:
/// - References returned by add/get stay valid until a component of the same
///   type is added to or removed from any entity. Do not hold them across that.
/// - Inside each(), do not add or remove the component types being iterated;
///   collect the entities and change them after the loop.
class World {
public:
    World();
    ~World();
    World(const World&) = delete;
    World& operator=(const World&) = delete;

    /// Creates an empty entity.
    Entity create();
    /// Creates an entity with a Name component.
    Entity create(std::string name);
    /// Destroys an entity, its components, and its children. Ignores stale handles.
    void destroy(Entity entity);
    [[nodiscard]] bool alive(Entity entity) const;
    /// Destroys every entity. Component registrations are kept.
    void clear();
    /// Number of live entities.
    [[nodiscard]] std::size_t size() const { return m_alive; }

    /// Live entities in slot order (stable across a save/load round trip).
    [[nodiscard]] std::vector<Entity> entities() const;

    /// First live entity whose Name is `name`, or kNullEntity.
    [[nodiscard]] Entity findByName(std::string_view name) const;
    /// The entity's name, or an empty string.
    [[nodiscard]] std::string_view nameOf(Entity entity) const;

    // --- Hierarchy -----------------------------------------------------------------
    // Any entity can be a child of another. A child's Transform2D/3D is still
    // its world transform (what every system reads); its LocalTransform2D/3D
    // says where it sits relative to the parent, and updateTransforms
    // (ecs/Hierarchy.hpp) keeps the two in step. Destroying a parent destroys
    // its children.

    /// Makes `child` a child of `parent` (the last of its children), or a root
    /// when `parent` is kNullEntity. With `keepWorldTransform` the child stays
    /// where it is; without, its current transform is taken as relative to
    /// the parent (how scene files are read). Returns false, changing
    /// nothing, if either entity is dead or `parent` is `child` or one of its
    /// descendants. Setting the same parent again keeps the child's place
    /// among its siblings.
    bool setParent(Entity child, Entity parent, bool keepWorldTransform = true);
    /// The entity's parent, or kNullEntity for a root.
    [[nodiscard]] Entity parentOf(Entity entity) const;
    /// The entity's children, in order. Empty for none.
    [[nodiscard]] const std::vector<Entity>& childrenOf(Entity entity) const;
    /// True if `ancestor` is the entity's parent, grandparent, and so on.
    [[nodiscard]] bool isDescendant(Entity entity, Entity ancestor) const;

    template <typename T> T& add(Entity entity, T value = {}) {
        assert(alive(entity));
        return pool<T>().insert(entity.index, std::move(value));
    }

    template <typename T> [[nodiscard]] T* get(Entity entity) {
        if (!alive(entity)) {
            return nullptr;
        }
        auto* p = findPool<T>();
        return p == nullptr ? nullptr : p->find(entity.index);
    }
    template <typename T> [[nodiscard]] const T* get(Entity entity) const {
        return const_cast<World*>(this)->get<T>(entity);
    }

    template <typename T> [[nodiscard]] bool has(Entity entity) const {
        return get<T>(entity) != nullptr;
    }

    template <typename T> void remove(Entity entity) {
        if (auto* p = findPool<T>(); p != nullptr && alive(entity)) {
            p->remove(entity.index);
        }
    }

    /// Calls `fn(Entity, First&, Rest&...)` for every entity that has all the
    /// listed components. Iterates the First pool, so list the rarest first.
    template <typename First, typename... Rest, typename Fn> void each(Fn&& fn) {
        auto* first = findPool<First>();
        if (first == nullptr) {
            return;
        }
        auto rest = std::make_tuple(findPool<Rest>()...);
        for (std::size_t i = 0; i < first->dense.size(); ++i) {
            const std::uint32_t index = first->dense[i];
            const Entity entity{index, m_generations[index]};
            const bool all = std::apply(
                [&](auto*... pools) { return ((pools != nullptr && pools->has(index)) && ...); },
                rest);
            if (all) {
                std::apply(
                    [&](auto*... pools) { fn(entity, first->data[i], *pools->find(index)...); },
                    rest);
            }
        }
    }

    /// Entities with all the listed components, as a snapshot that is safe to
    /// iterate while adding, removing, or destroying.
    template <typename First, typename... Rest> [[nodiscard]] std::vector<Entity> query() {
        std::vector<Entity> result;
        each<First, Rest...>([&](Entity e, First&, Rest&...) { result.push_back(e); });
        return result;
    }

    /// Number of entities with component T.
    template <typename T> [[nodiscard]] std::size_t count() const {
        const auto* p = const_cast<World*>(this)->findPool<T>();
        return p == nullptr ? 0 : p->dense.size();
    }

    /// Reflection data for components that can be saved, scripted, and inspected.
    [[nodiscard]] ComponentRegistry& registry() { return *m_registry; }
    [[nodiscard]] const ComponentRegistry& registry() const { return *m_registry; }

private:
    template <typename T> detail::Pool<T>& pool() {
        const std::size_t id = detail::componentTypeId<T>();
        if (id >= m_pools.size()) {
            m_pools.resize(id + 1);
        }
        if (!m_pools[id]) {
            m_pools[id] = std::make_unique<detail::Pool<T>>();
        }
        return static_cast<detail::Pool<T>&>(*m_pools[id]);
    }

    template <typename T> detail::Pool<T>* findPool() {
        const std::size_t id = detail::componentTypeId<T>();
        if (id >= m_pools.size() || !m_pools[id]) {
            return nullptr;
        }
        return static_cast<detail::Pool<T>*>(m_pools[id].get());
    }

    std::vector<std::unique_ptr<detail::PoolBase>> m_pools;
    std::vector<std::uint32_t> m_generations;
    std::vector<bool> m_used;
    std::vector<std::uint32_t> m_freeList;
    std::size_t m_alive = 0;
    std::unique_ptr<ComponentRegistry> m_registry;
};

} // namespace splitter
