// The Game's side of terrain: the `terrain` Lua module, and keeping changes to
// the ground in saved games.

#include "json/Json.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/script/ScriptEngine.hpp"
#include "splitter/terrain/TerrainBrush.hpp"
#include "splitter/terrain/TerrainFile.hpp"
#include "splitter/terrain/TerrainSystem.hpp"

#include <algorithm>
#include <cmath>
#include <functional>

namespace splitter {

namespace {

/// A brush in one terrain's own space, and how that space is scaled.
struct LocalBrush {
    TerrainBrush brush;
    /// The brush's middle in the terrain's space.
    Vec3 point;
    /// World meters per terrain meter, upward.
    float up = 1.0f;
};

} // namespace

std::string Game::terrainChanges(Entity entity) {
    const auto* ground = m_world.get<TerrainGround>(entity);
    const TerrainData* file = ground != nullptr ? m_terrains->file(ground->file) : nullptr;
    return file != nullptr ? saveTerrainChanges(*file, ground->base) : std::string();
}

void Game::restoreTerrain(Entity entity, const std::string& changes) {
    const bool found = m_terrains->edit(m_world, entity, [&](TerrainData& data) {
        if (!applyTerrainChanges(data, changes)) {
            log::warn("Saved changes to terrain '{}' do not fit it any more; it is as in its file",
                      m_world.nameOf(entity));
        }
    });
    if (!found) {
        log::warn("The saved game changes a terrain that is not there any more");
    }
}

void Game::bindTerrainScripts() {
    ScriptEngine& s = *m_scripts;
    // terrain.at(point) -> position, normal, entity: the ground straight above or below, or nil.
    s.bind("terrain", "at", [this](ScriptCall& call) {
        const Vec3 point = call.vec3(1);
        if (call.failed()) {
            return;
        }
        if (const auto hit = terrainAt(m_world, point)) {
            call.push(hit->position);
            call.push(hit->normal);
            call.push(hit->terrain);
        } else {
            call.pushNil();
        }
    });
    s.bind("terrain", "height", [this](ScriptCall& call) {
        const Vec3 point = call.vec3(1);
        if (call.failed()) {
            return;
        }
        if (const auto hit = terrainAt(m_world, point)) {
            call.push(static_cast<double>(hit->position.y));
        } else {
            call.pushNil();
        }
    });
    // terrain.mask(point, name) -> 0 to 1: how strongly a mask is painted there.
    s.bind("terrain", "mask", [this](ScriptCall& call) {
        const Vec3 point = call.vec3(1);
        const std::string name = call.string(2);
        if (call.failed()) {
            return;
        }
        double value = 0.0;
        if (const auto hit = terrainAt(m_world, point)) {
            const TerrainData& data = m_world.get<TerrainGround>(hit->terrain)->data;
            const Vec3 local = transformPoint(
                inverse(m_world.get<Transform3D>(hit->terrain)->matrix()), hit->position);
            value = static_cast<double>(data.maskAt(data.maskIndex(name), local.x, local.z));
        }
        call.push(value);
    });

    // The brushes: terrain.raise(point, radius, ...). Each works on every terrain it
    // reaches and returns whether there was one. The options table (argument `last`)
    // may set `hardness`, 0 to 1. Asking about the ground shows a change from the next
    // step on.
    using Change = std::function<void(TerrainData&, const LocalBrush&)>;
    const auto brush = [this](ScriptCall& call, int last, const Change& change) {
        const Vec3 point = call.vec3(1);
        const auto radius = static_cast<float>(call.number(2));
        TerrainBrush settings;
        settings.hardness =
            static_cast<float>(call.optNumber(last, "hardness").value_or(settings.hardness));
        if (call.failed()) {
            return;
        }
        bool any = false;
        for (const Entity e : m_world.query<TerrainGround, Transform3D>()) {
            const Transform3D& t = *m_world.get<Transform3D>(e);
            LocalBrush local;
            local.brush = settings;
            local.point = transformPoint(inverse(t.matrix()), point);
            local.brush.center = {local.point.x, local.point.z};
            const float across = (std::abs(t.scale.x) + std::abs(t.scale.z)) * 0.5f;
            local.brush.radius = radius / std::max(across, 1e-6f);
            local.up = std::max(std::abs(t.scale.y), 1e-6f);
            const Vec2 half = m_world.get<TerrainGround>(e)->base.size() * 0.5f;
            if (std::abs(local.point.x) > half.x + local.brush.radius ||
                std::abs(local.point.z) > half.y + local.brush.radius) {
                continue;
            }
            any = m_terrains->edit(m_world, e,
                                   [&](TerrainData& data) { change(data, local); }) ||
                  any;
        }
        call.push(any);
    };
    const auto number = [](ScriptCall& call, int index, double fallback) {
        return static_cast<float>(call.isNil(index) ? fallback : call.number(index));
    };
    // terrain.raise(point, radius, meters [, options]): a hill, or a crater below 0.
    s.bind("terrain", "raise", [brush](ScriptCall& call) {
        const auto amount = static_cast<float>(call.number(3));
        brush(call, 4, [amount](TerrainData& data, const LocalBrush& b) {
            terrain::raise(data, b.brush, amount / b.up);
        });
    });
    // terrain.level(point, radius [, strength [, options]]): toward the point's own height.
    s.bind("terrain", "level", [brush, number](ScriptCall& call) {
        const float strength = number(call, 3, 1.0);
        brush(call, 4, [strength](TerrainData& data, const LocalBrush& b) {
            terrain::level(data, b.brush, b.point.y, strength);
        });
    });
    s.bind("terrain", "smooth", [brush, number](ScriptCall& call) {
        const float strength = number(call, 3, 1.0);
        brush(call, 4, [strength](TerrainData& data, const LocalBrush& b) {
            terrain::smooth(data, b.brush, strength);
        });
    });
    // terrain.roughen(point, radius, meters [, bumpSize [, options]])
    s.bind("terrain", "roughen", [brush, number](ScriptCall& call) {
        const auto amount = static_cast<float>(call.number(3));
        const float size = number(call, 4, 4.0);
        brush(call, 5, [amount, size](TerrainData& data, const LocalBrush& b) {
            terrain::roughen(data, b.brush, amount / b.up, size);
        });
    });
    // terrain.paint(point, radius, mask [, value [, options]]): value 1 paints, 0 wipes.
    s.bind("terrain", "paint", [brush, number](ScriptCall& call) {
        const std::string mask = call.string(3);
        const float value = number(call, 4, 1.0);
        brush(call, 5, [mask, value](TerrainData& data, const LocalBrush& b) {
            terrain::paint(data, mask, b.brush, value, 1.0f);
        });
    });
}

} // namespace splitter
