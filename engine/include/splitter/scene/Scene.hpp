#pragma once

#include "splitter/ecs/Entity.hpp"

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class ComponentRegistry;
class World;

/// Marks an entity as an instance of a prefab: a JSON file holding one entity
/// (name and components) to reuse across scenes. When a scene loads, the
/// prefab's components are applied first, then the instance's own, so the
/// instance overrides any field; `"Sprite": null` removes a prefab's
/// component. A prefab can itself name a Prefab (a variant of another).
/// Saving writes only what an instance changed, so editing the prefab file
/// updates every instance.
struct Prefab {
    /// Asset path of the prefab file, e.g. "prefabs/coin.json".
    std::string path;
};

/// Reads a prefab file's text by asset path.
using PrefabReader = std::function<std::optional<std::string>(std::string_view assetPath)>;

namespace scene {

struct LoadOptions {
    /// Needed for scenes that use prefabs.
    PrefabReader prefabs;
    /// If set, receives the created entities in file order.
    std::vector<Entity>* created = nullptr;
    /// If set, receives the path of every prefab read (for hot reload).
    std::vector<std::string>* prefabsUsed = nullptr;
    /// Makes the copies that SplineCopies call for.
    bool copies = true;
};

} // namespace scene

/// Registers Prefab.
void registerSceneComponents(ComponentRegistry& registry);

/// Scene files are JSON lists of entities with their components, using the
/// names registered in the world's ComponentRegistry:
///
///     {
///       "entities": [
///         {
///           "name": "player",
///           "Transform2D": {"position": {"x": 2.0, "y": 3.0}},
///           "Sprite": {"texture": "textures/sprites.png", "layer": 5}
///         }
///       ]
///     }
///
/// Fields left out keep their default values. Angles are in degrees.
///
/// Saving writes only fields that differ from their defaults, with components
/// and fields in registration order. A saved file therefore loads and saves
/// back to exactly the same bytes, which keeps diffs readable.
namespace scene {

/// Adds the scene's entities to `world`. On error returns false, fills
/// `error`, and leaves the world unchanged.
bool load(World& world, std::string_view json, std::string* error = nullptr,
          const LoadOptions& options = {});

/// Prefabs that were read and parsed before, so that a game that makes many copies of
/// one (bullets, sparks, a crowd) reads its file only once. For one world.
class PrefabCache {
public:
    PrefabCache();
    ~PrefabCache();
    PrefabCache(const PrefabCache&) = delete;
    PrefabCache& operator=(const PrefabCache&) = delete;

    /// Reads all of them again when they are next used. Call when a file changed.
    void clear();

    struct Impl;
    [[nodiscard]] Impl& impl() { return *m_impl; }

private:
    std::unique_ptr<Impl> m_impl;
};

/// Creates one entity from a prefab file (with a Prefab component naming it).
/// Returns kNullEntity and fills `error` if the prefab cannot be used. `prefabs` is not
/// asked for what is in `cache`.
Entity instantiate(World& world, std::string_view prefabPath, const PrefabReader& prefabs,
                   std::string* error = nullptr, PrefabCache* cache = nullptr);

/// Serializes every entity in `world` that has at least one registered
/// component. With `prefabs`, prefab instances save only their changes.
/// `written`, if given, receives the saved entities in file order.
std::string save(const World& world, const PrefabReader& prefabs = {},
                 std::vector<Entity>* written = nullptr);

} // namespace scene
} // namespace splitter
