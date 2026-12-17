#pragma once

#include "splitter/ecs/Entity.hpp"

namespace splitter {

/// A pair of entities that started touching (or overlapping, for triggers)
/// during the last physics step. Shared by the 2D and 3D physics worlds.
struct ContactEvent {
    Entity a;
    Entity b;
};

} // namespace splitter
