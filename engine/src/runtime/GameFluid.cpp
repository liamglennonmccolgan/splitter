// The Game's side of liquids: the `fluid` Lua module, moving them, and telling
// scripts about what goes in and comes out.

#include "splitter/ecs/World.hpp"
#include "splitter/fluid/FluidSystem.hpp"
#include "splitter/physics/Physics.hpp"
#include "splitter/physics/Physics2D.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/script/ScriptEngine.hpp"
#include "json/Json.hpp"

namespace splitter {

namespace {

json::Value vectorJson(Vec3 v, bool use3D) {
    json::Value out{{"x", v.x}, {"y", v.y}};
    if (use3D) {
        out["z"] = v.z;
    }
    return out;
}

/// {x, y, z} in 3D games, {x, y} in 2D ones.
void setVector(ScriptTable& out, const char* key, Vec3 v, bool use3D) {
    if (use3D) {
        out.set(key, v);
    } else {
        out.set(key, Vec2{v.x, v.y});
    }
}

/// An entity as scripts see it.
std::int64_t scriptId(Entity e) {
    return static_cast<std::int64_t>(e.toBits());
}

} // namespace

void Game::stepFluids(float dt) {
    FluidWorlds worlds;
    if (m_physics) {
        worlds.solids3D = &m_physics->fluidSolids();
        worlds.gravity3D = m_physics->gravity();
    }
    if (m_physics2D) {
        worlds.solids2D = &m_physics2D->fluidSolids();
        worlds.gravity2D = m_physics2D->gravity();
    }
    m_fluids->step(m_world, worlds, dt);
    const std::vector<FluidEvent> events = m_fluids->events(); // handlers may change liquids
    for (const FluidEvent& event : events) {
        // A handler may destroy either entity.
        if (!m_world.alive(event.body)) {
            continue;
        }
        json::Value fields{{"speed", event.speed},
                           {"point", vectorJson(event.point, m_settings.use3D)}};
        if (m_world.alive(event.fluid)) {
            fields["fluid"] = scriptId(event.fluid);
            fields["name"] = m_world.nameOf(event.fluid);
        }
        m_scripts->sendJson(event.body, event.entered ? "onFluidEnter" : "onFluidExit",
                            fields.dump());
    }
}

void Game::bindFluidScripts() {
    ScriptEngine& s = *m_scripts;
    // An entity that is a liquid.
    const auto fluidArg = [this](ScriptCall& call, int index) {
        const Entity e = call.entity(index);
        if (!call.failed() && !m_world.has<Fluid>(e) && !m_world.has<Water>(e)) {
            call.fail("this needs an entity with a Fluid or a Water");
        }
        return e;
    };
    // fluid.at(point): {fluid, depth, surface, velocity}, or nil outside of liquids.
    s.bind("fluid", "at", [this](ScriptCall& call) {
        const Vec3 point = call.vec3(1);
        if (call.failed()) {
            return;
        }
        const auto found = m_fluids->at(point, !m_settings.use3D);
        if (!found) {
            call.pushNil();
            return;
        }
        ScriptTable out = call.pushTable();
        out.set("fluid", found->fluid);
        out.set("depth", found->depth);
        out.set("surface", found->surface);
        setVector(out, "velocity", found->velocity, m_settings.use3D);
    });
    // fluid.volume([entity [, center, size]]): of one liquid or all, everywhere or in a box.
    s.bind("fluid", "volume", [this, fluidArg](ScriptCall& call) {
        const Entity e = call.isNil(1) ? kNullEntity : fluidArg(call, 1);
        if (call.isNil(2)) {
            if (!call.failed()) {
                call.push(m_fluids->volume(e));
            }
            return;
        }
        Vec3 center = call.vec3(2);
        Vec3 half = call.vec3(3) * 0.5f;
        if (!m_settings.use3D) {
            center.z = 0.0f;
            half.z = 1e6f;
        }
        const Aabb box{center - half, center + half};
        if (!call.failed()) {
            call.push(m_fluids->volume(e, &box));
        }
    });
    // fluid.raycast(origin, direction [, distance]): entity, point, distance of the
    // first liquid that a ray meets, or nil.
    s.bind("fluid", "raycast", [this](ScriptCall& call) {
        const Vec3 origin = call.vec3(1);
        const Vec3 direction = call.vec3(2);
        const float distance = call.isNil(3) ? 1000.0f : static_cast<float>(call.number(3));
        if (call.failed()) {
            return;
        }
        const bool twoD = !m_settings.use3D;
        const float size = length(direction);
        const auto hit = size > 0.0f ? m_fluids->raycast(origin, direction / size, distance, twoD)
                                     : std::nullopt;
        if (!hit) {
            call.pushNil();
            return;
        }
        call.push(hit->fluid);
        if (twoD) {
            call.push(Vec2{hit->point.x, hit->point.y});
        } else {
            call.push(hit->point);
        }
        call.push(static_cast<double>(hit->distance));
    });
    // fluid.shape(entity): {volume, min, max, center, lowest, highest, averageSpeed,
    // topSpeed, particles}. No min, max, and center when it is empty.
    s.bind("fluid", "shape", [this, fluidArg](ScriptCall& call) {
        const Entity e = fluidArg(call, 1);
        if (call.failed()) {
            return;
        }
        const auto shape = m_fluids->shape(e);
        if (!shape) {
            call.pushNil();
            return;
        }
        ScriptTable out = call.pushTable();
        out.set("volume", shape->volume);
        out.set("lowest", shape->lowest);
        out.set("highest", shape->highest);
        out.set("averageSpeed", shape->averageSpeed);
        out.set("topSpeed", shape->topSpeed);
        out.set("particles", shape->particles);
        if (!shape->bounds.empty()) {
            setVector(out, "min", shape->bounds.min, m_settings.use3D);
            setVector(out, "max", shape->bounds.max, m_settings.use3D);
            setVector(out, "center", shape->center, m_settings.use3D);
        }
    });
    // fluid.add(entity, point, volume [, velocity]): how much was added.
    s.bind("fluid", "add", [this, fluidArg](ScriptCall& call) {
        const Entity e = fluidArg(call, 1);
        const Vec3 point = call.vec3(2);
        const auto volume = static_cast<float>(call.number(3));
        const Vec3 velocity = call.isNil(4) ? Vec3{} : call.vec3(4);
        if (!call.failed()) {
            call.push(static_cast<double>(m_fluids->add(m_world, e, point, volume, velocity)));
        }
    });
    // fluid.remove(entity, point, radius): how much was removed.
    s.bind("fluid", "remove", [this, fluidArg](ScriptCall& call) {
        const Entity e = fluidArg(call, 1);
        const Vec3 point = call.vec3(2);
        const auto radius = static_cast<float>(call.number(3));
        if (!call.failed()) {
            call.push(static_cast<double>(m_fluids->remove(e, point, radius)));
        }
    });
    // fluid.push(point, radius, velocity): speeds up liquid there.
    s.bind("fluid", "push", [this](ScriptCall& call) {
        const Vec3 point = call.vec3(1);
        const auto radius = static_cast<float>(call.number(2));
        const Vec3 velocity = call.vec3(3);
        if (!call.failed()) {
            m_fluids->push(point, radius, velocity, !m_settings.use3D);
        }
    });
    // fluid.burst(point, radius, speed): away from the point; toward it below 0.
    s.bind("fluid", "burst", [this](ScriptCall& call) {
        const Vec3 point = call.vec3(1);
        const auto radius = static_cast<float>(call.number(2));
        const auto speed = static_cast<float>(call.number(3));
        if (!call.failed()) {
            m_fluids->burst(point, radius, speed, !m_settings.use3D);
        }
    });
    s.bind("fluid", "clear", [this, fluidArg](ScriptCall& call) {
        const Entity e = fluidArg(call, 1);
        if (!call.failed()) {
            m_fluids->clear(e);
        }
    });
}

} // namespace splitter
