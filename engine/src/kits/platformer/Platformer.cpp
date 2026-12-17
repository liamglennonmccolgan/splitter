#include "splitter/kits/platformer/Platformer.hpp"

#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/physics/Physics2D.hpp"
#include "splitter/platform/Input.hpp"
#include "splitter/render/Components.hpp"
#include "splitter/script/ScriptEngine.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace splitter::platformer {

namespace {
/// Gap kept between a body and the tile it rests against, so the next step's
/// overlap test does not count the contact as a collision.
constexpr float kSkin = 0.001f;
} // namespace

void registerComponents(ComponentRegistry& registry) {
    registry.add<TileCollider>("TileCollider").field("size", &TileCollider::size);
    registry.add<TileBody>("TileBody")
        .field("velocity", &TileBody::velocity)
        .field("grounded", &TileBody::grounded)
        .field("onWall", &TileBody::onWall);
    registry.add<PlatformerController>("PlatformerController")
        .field("moveSpeed", &PlatformerController::moveSpeed)
        .field("groundAcceleration", &PlatformerController::groundAcceleration)
        .field("airAcceleration", &PlatformerController::airAcceleration)
        .field("jumpSpeed", &PlatformerController::jumpSpeed)
        .field("gravity", &PlatformerController::gravity)
        .field("fallGravityScale", &PlatformerController::fallGravityScale)
        .field("jumpCutScale", &PlatformerController::jumpCutScale)
        .field("maxFallSpeed", &PlatformerController::maxFallSpeed)
        .field("coyoteTime", &PlatformerController::coyoteTime)
        .field("jumpBufferTime", &PlatformerController::jumpBufferTime)
        .field("leftAction", &PlatformerController::leftAction)
        .field("rightAction", &PlatformerController::rightAction)
        .field("jumpAction", &PlatformerController::jumpAction)
        .field("jumped", &PlatformerController::jumped);
}

bool isSolid(const Tilemap& map, int column, int row) {
    if (row < 0 || column < 0 || static_cast<std::size_t>(row) >= map.rows.size()) {
        return false;
    }
    const std::string& line = map.rows[static_cast<std::size_t>(row)];
    if (static_cast<std::size_t>(column) >= line.size()) {
        return false;
    }
    return map.solid.find(line[static_cast<std::size_t>(column)]) != std::string::npos;
}

Rect boundsOf(World& world, Entity entity) {
    const auto* t = world.get<Transform2D>(entity);
    const auto* c = world.get<TileCollider>(entity);
    if (t == nullptr || c == nullptr) {
        return {};
    }
    return {t->position.x - c->size.x * 0.5f, t->position.y - c->size.y * 0.5f, c->size.x,
            c->size.y};
}

bool overlaps(Rect a, Rect b) {
    return a.w > 0.0f && b.w > 0.0f && a.x < b.x + b.w && b.x < a.x + a.w && a.y < b.y + b.h &&
           b.y < a.y + a.h;
}

namespace {

/// Input, jumping, and gravity for one controller, on whichever body moves it.
void control(World& world, Entity e, const Input& input, float dt, PlatformerController& pc,
             Vec2& velocity, bool grounded) {
    pc.jumped = false;

    // Horizontal: accelerate toward the target speed.
    const float move = input.actionAxis(pc.leftAction, pc.rightAction);
    const float accel = grounded ? pc.groundAcceleration : pc.airAcceleration;
    velocity.x = approach(velocity.x, move * pc.moveSpeed, accel * dt);
    if (auto* sprite = world.get<Sprite>(e); sprite != nullptr && move != 0.0f) {
        sprite->flipX = move < 0.0f;
    }

    // Jump with coyote time and input buffering, so it feels fair.
    pc.coyoteTimer = grounded ? pc.coyoteTime : std::max(0.0f, pc.coyoteTimer - dt);
    pc.jumpBufferTimer = input.actionPressed(pc.jumpAction)
                             ? pc.jumpBufferTime
                             : std::max(0.0f, pc.jumpBufferTimer - dt);
    if (pc.jumpBufferTimer > 0.0f && pc.coyoteTimer > 0.0f) {
        velocity.y = pc.jumpSpeed;
        pc.jumped = true;
        pc.jumpBufferTimer = 0.0f;
        pc.coyoteTimer = 0.0f;
    }
    // Releasing jump early cuts the jump short.
    if (velocity.y > 0.0f && !input.actionDown(pc.jumpAction) && !pc.jumped) {
        velocity.y *= pc.jumpCutScale;
    }

    if (!grounded || pc.jumped) {
        const float gravity = pc.gravity * (velocity.y < 0.0f ? pc.fallGravityScale : 1.0f);
        velocity.y = std::max(velocity.y - gravity * dt, -pc.maxFallSpeed);
    } else if (velocity.y < 0.0f) {
        velocity.y = 0.0f;
    }
}

} // namespace

void updateControllers(World& world, const Input& input, float dt) {
    world.each<PlatformerController, TileBody>(
        [&](Entity e, PlatformerController& pc, TileBody& body) {
            control(world, e, input, dt, pc, body.velocity, body.grounded);
            if (pc.jumped) {
                body.grounded = false;
            } else if (body.grounded) {
                // Keep pressing into the floor so moveBodies still detects it.
                const float gravity = pc.gravity;
                body.velocity.y = std::max(body.velocity.y - gravity * dt, -pc.maxFallSpeed);
            }
        });
    world.each<PlatformerController, CharacterController2D>(
        [&](Entity e, PlatformerController& pc, CharacterController2D& cc) {
            cc.gravityScale = 0.0f; // the controller's own gravity applies instead
            control(world, e, input, dt, pc, cc.velocity, cc.onGround);
        });
}

namespace {

struct SolidMap {
    const Tilemap* map;
    Vec2 origin;
};

/// Moves `pos` along one axis by `delta`, stopping at the first solid tile.
/// Returns true if it hit something.
bool sweepAxis(const std::vector<SolidMap>& maps, Vec2& pos, Vec2 half, float delta, bool xAxis) {
    if (delta == 0.0f) {
        return false;
    }
    if (xAxis) {
        pos.x += delta;
    } else {
        pos.y += delta;
    }
    bool hit = false;
    for (const auto& [map, origin] : maps) {
        const float ts = map->tileSize;
        // Shrink the box slightly on the other axis so resting contact is not a hit.
        const float minX = pos.x - half.x + (xAxis ? 0.0f : kSkin);
        const float maxX = pos.x + half.x - (xAxis ? 0.0f : kSkin);
        const float minY = pos.y - half.y + (xAxis ? kSkin : 0.0f);
        const float maxY = pos.y + half.y - (xAxis ? kSkin : 0.0f);
        const int c0 = static_cast<int>(std::floor((minX - origin.x) / ts));
        const int c1 = static_cast<int>(std::floor((maxX - origin.x) / ts));
        const int r0 = static_cast<int>(std::floor((origin.y - maxY) / ts));
        const int r1 = static_cast<int>(std::floor((origin.y - minY) / ts));
        for (int r = r0; r <= r1; ++r) {
            for (int c = c0; c <= c1; ++c) {
                if (!isSolid(*map, c, r)) {
                    continue;
                }
                const float left = origin.x + static_cast<float>(c) * ts;
                const float top = origin.y - static_cast<float>(r) * ts;
                if (xAxis) {
                    pos.x = delta > 0.0f ? std::min(pos.x, left - half.x - kSkin)
                                         : std::max(pos.x, left + ts + half.x + kSkin);
                } else {
                    pos.y = delta > 0.0f ? std::min(pos.y, top - ts - half.y - kSkin)
                                         : std::max(pos.y, top + half.y + kSkin);
                }
                hit = true;
            }
        }
    }
    return hit;
}

} // namespace

void moveBodies(World& world, float dt) {
    std::vector<SolidMap> maps;
    world.each<Tilemap, Transform2D>([&](Entity, Tilemap& map, Transform2D& t) {
        if (!map.solid.empty() && map.tileSize > 0.0f) {
            maps.push_back({&map, t.position});
        }
    });

    world.each<TileBody, Transform2D>([&](Entity e, TileBody& body, Transform2D& t) {
        const auto* collider = world.get<TileCollider>(e);
        const Vec2 half = collider != nullptr ? collider->size * 0.5f : Vec2{0.5f, 0.5f};
        body.onWall = sweepAxis(maps, t.position, half, body.velocity.x * dt, true);
        if (body.onWall) {
            body.velocity.x = 0.0f;
        }
        const float dy = body.velocity.y * dt;
        const bool hitY = sweepAxis(maps, t.position, half, dy, false);
        body.grounded = hitY && dy < 0.0f;
        if (hitY) {
            body.velocity.y = 0.0f;
        }
    });
}

void bindScripts(ScriptEngine& scripts, World& world) {
    scripts.bind("platformer", "overlaps", [&world](ScriptCall& call) {
        const Entity a = call.entity(1);
        const Entity b = call.entity(2);
        call.push(!call.failed() && overlaps(boundsOf(world, a), boundsOf(world, b)));
    });
}

} // namespace splitter::platformer
