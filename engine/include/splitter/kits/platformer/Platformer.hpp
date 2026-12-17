#pragma once

#include "splitter/core/Math.hpp"
#include "splitter/ecs/Entity.hpp"

#include <string>

namespace splitter {

class ComponentRegistry;
class World;
class Input;
class ScriptEngine;
struct Tilemap;

/// Optional genre kit for 2D platformers: tile collision and a tunable
/// run-and-jump controller. Nothing in the core engine depends on it.
namespace platformer {

/// An axis-aligned box centered on the entity's Transform2D position.
struct TileCollider {
    Vec2 size{1.0f, 1.0f};
};

/// Moves by `velocity` each step and stops against solid tiles (see
/// Tilemap::solid). Uses the entity's TileCollider as its shape.
struct TileBody {
    Vec2 velocity;
    /// Set by moveBodies: standing on a solid tile after this step.
    bool grounded = false;
    /// Set by moveBodies: blocked horizontally this step.
    bool onWall = false;
};

/// Run-and-jump movement for a TileBody, driven by input actions. All speeds
/// are in units per second, accelerations in units per second squared.
struct PlatformerController {
    float moveSpeed = 7.0f;
    float groundAcceleration = 60.0f;
    float airAcceleration = 35.0f;
    float jumpSpeed = 13.0f;
    float gravity = 38.0f;
    /// Extra gravity while falling, for a snappier arc.
    float fallGravityScale = 1.5f;
    /// Upward speed is multiplied by this when jump is released early.
    float jumpCutScale = 0.45f;
    float maxFallSpeed = 20.0f;
    /// Seconds after walking off a ledge during which a jump still works.
    float coyoteTime = 0.1f;
    /// Seconds a jump press is remembered before landing.
    float jumpBufferTime = 0.12f;
    std::string leftAction = "left";
    std::string rightAction = "right";
    std::string jumpAction = "jump";
    /// Set for the one step in which a jump started (scripts use it for sounds).
    bool jumped = false;

    // Runtime state, not saved.
    float coyoteTimer = 0.0f;
    float jumpBufferTimer = 0.0f;
};

void registerComponents(ComponentRegistry& registry);

/// Adds `platformer.overlaps(a, b)` to Lua: true if the two entities'
/// TileCollider boxes overlap.
void bindScripts(ScriptEngine& scripts, World& world);

/// Applies input, gravity, and jumping to every PlatformerController, moving
/// its TileBody (tile collision) or its CharacterController2D (Box2D physics).
void updateControllers(World& world, const Input& input, float dt);

/// Moves every TileBody and resolves collisions with solid tilemap tiles.
void moveBodies(World& world, float dt);

/// True if the tile at (column, row) exists and its character is in `solid`.
bool isSolid(const Tilemap& map, int column, int row);

/// World-space box of an entity's TileCollider (x, y = bottom-left).
/// Returns a zero rect if the entity has no TileCollider or Transform2D.
Rect boundsOf(World& world, Entity entity);

bool overlaps(Rect a, Rect b);

} // namespace platformer
} // namespace splitter
