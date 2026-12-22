#pragma once
// Private: how Scene.cpp and SplineCopies.cpp share prefab loading.

#include "splitter/ecs/Entity.hpp"

#include <functional>
#include <string>
#include <string_view>

namespace splitter {

class World;

/// Creates an entity from a prefab, without the copies that SplineCopies in it
/// call for. Returns kNullEntity and fills `error` if it cannot.
using PrefabMaker = std::function<Entity(World& world, std::string_view path, std::string& error)>;

/// syncSplineCopies with a given way to make prefabs.
void syncSplineCopies(World& world, const PrefabMaker& make);

} // namespace splitter
