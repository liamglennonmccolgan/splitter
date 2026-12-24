#include "splitter/fluid/FluidSystem.hpp"

#include "fluid/FluidSystemState.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/core/Profiler.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

void registerFluidComponents(ComponentRegistry& registry) {
    registry.add<Fluid>("Fluid")
        .field("spacing", &Fluid::spacing)
        .field("size", &Fluid::size)
        .field("density", &Fluid::density)
        .field("viscosity", &Fluid::viscosity)
        .field("cohesion", &Fluid::cohesion)
        .field("friction", &Fluid::friction)
        .field("gravityScale", &Fluid::gravityScale)
        .field("maxParticles", &Fluid::maxParticles)
        .field("lifetime", &Fluid::lifetime)
        .field("range", &Fluid::range)
        .field("joinsWater", &Fluid::joinsWater)
        .field("iterations", &Fluid::iterations);
    registry.add<Water>("Water")
        .field("size", &Water::size)
        .field("depth", &Water::depth)
        .field("rise", &Water::rise)
        .field("cellSize", &Water::cellSize)
        .field("filled", &Water::filled)
        .field("edges", &Water::edges)
        .field("density", &Water::density)
        .field("damping", &Water::damping)
        .field("drag", &Water::drag)
        .field("waveHeight", &Water::waveHeight)
        .field("waveLength", &Water::waveLength)
        .field("waveAngle", &Water::waveAngle);
    registry.add<FluidSource>("FluidSource")
        .field("fluid", &FluidSource::fluid)
        .field("radius", &FluidSource::radius)
        .field("velocity", &FluidSource::velocity)
        .field("enabled", &FluidSource::enabled);
    registry.add<FluidDrain>("FluidDrain")
        .field("fluid", &FluidDrain::fluid)
        .field("size", &FluidDrain::size)
        .field("rate", &FluidDrain::rate)
        .field("enabled", &FluidDrain::enabled);
    registry.add<LiquidSurface>("LiquidSurface")
        .field("color", &LiquidSurface::color)
        .field("clarity", &LiquidSurface::clarity)
        .field("roughness", &LiquidSurface::roughness)
        .field("refraction", &LiquidSurface::refraction)
        .field("foam", &LiquidSurface::foam)
        .field("ripples", &LiquidSurface::ripples)
        .field("emissive", &LiquidSurface::emissive)
        .field("emissiveStrength", &LiquidSurface::emissiveStrength)
        .field("detail", &LiquidSurface::detail)
        .field("layer", &LiquidSurface::layer)
        .field("visible", &LiquidSurface::visible);
}

namespace {

/// Density of water, which components' densities are relative to.
float densityOf(float relative, bool twoD) {
    return std::max(relative, 0.001f) * (twoD ? 1.0f : 1000.0f);
}

/// Where an entity is, whichever world it is in.
std::optional<FluidPlace> placeOf(const World& world, Entity entity) {
    if (const auto* t = world.get<Transform2D>(entity)) {
        return FluidPlace{{t->position.x, t->position.y, 0.0f},
                          Quat::axisAngle({0.0f, 0.0f, 1.0f}, t->rotation),
                          {t->scale.x, t->scale.y, 1.0f},
                          true};
    }
    if (const auto* t = world.get<Transform3D>(entity)) {
        return FluidPlace{t->position, t->rotation, t->scale, false};
    }
    return std::nullopt;
}

/// Most cells along one side of a Water.
constexpr int kMaxCells = 512;
/// Most looks for ground per step, once a Water is running.
constexpr std::size_t kGroundPerStep = 300;

} // namespace

FluidSystem::FluidSystem() = default;
FluidSystem::~FluidSystem() = default;

void FluidSystem::reset() {
    m_pools.clear();
    m_waters.clear();
    m_touches.clear();
    m_events.clear();
    m_sources.clear();
    m_drains.clear();
}

// --- Making liquid -----------------------------------------------------------------------

namespace {

ParticleFluidSettings settingsOf(const Fluid& fluid, bool twoD) {
    ParticleFluidSettings s;
    s.spacing = std::max(fluid.spacing, 0.005f);
    s.density = densityOf(fluid.density, twoD);
    s.viscosity = fluid.viscosity;
    s.cohesion = fluid.cohesion;
    s.friction = fluid.friction;
    s.iterations = fluid.iterations;
    return s;
}

/// Fills the block a Fluid starts as.
void fillBlock(ParticleFluid& particles, const Fluid& fluid, const FluidPlace& place) {
    particles.clear();
    const float d = particles.settings().spacing;
    const auto along = [&](float size, float scale) {
        return static_cast<int>(std::min(std::floor(std::abs(size * scale) / d + 0.01f), 4096.0f));
    };
    const int nx = along(fluid.size.x, place.scale.x);
    const int ny = along(fluid.size.y, place.scale.y);
    const int nz = place.twoD ? 1 : along(fluid.size.z, place.scale.z);
    const auto offset = [&](int i, int count) {
        return (static_cast<float>(i) + 0.5f - 0.5f * static_cast<float>(count)) * d;
    };
    // From the bottom up, so that too large a block is a full floor rather than a wall.
    const auto most = static_cast<std::size_t>(std::max(fluid.maxParticles, 0));
    for (int y = 0; y < ny; ++y) {
        for (int z = 0; z < nz; ++z) {
            for (int x = 0; x < nx && particles.size() < most; ++x) {
                const Vec3 local{offset(x, nx), offset(y, ny), place.twoD ? 0.0f : offset(z, nz)};
                particles.add(place.position + rotate(place.rotation, local), {});
            }
        }
    }
}

/// Puts a grid's corner so that the grid is centered on the entity, and turned with it.
void placeGrid(WaterBody& body, const FluidPlace& place) {
    Vec3 x = rotate(place.rotation, kRight);
    x.y = 0.0f;
    body.twoD = place.twoD;
    body.axisX = place.twoD || length(x) < 1e-3f ? kRight : normalize(x);
    body.axisZ = {-body.axisX.z, 0.0f, body.axisX.x};
    const float cell = body.grid.cellSize();
    const float halfX = 0.5f * cell * static_cast<float>(body.grid.cellsX());
    const float halfZ = place.twoD ? 0.0f : 0.5f * cell * static_cast<float>(body.grid.cellsZ());
    body.corner = place.position - body.axisX * halfX - body.axisZ * halfZ;
}

void layOut(WaterBody& body, const Water& water, const FluidPlace& place) {
    const float width = std::max(std::abs(water.size.x * place.scale.x), 0.01f);
    const float breadth =
        place.twoD ? 0.0f : std::max(std::abs(water.size.y * place.scale.z), 0.01f);
    // Cells are square, so they are as large as makes them fit one side exactly.
    const float wanted = std::max({water.cellSize, width / kMaxCells, breadth / kMaxCells, 0.01f});
    const float cell = width / std::max(std::round(width / wanted), 1.0f);
    const auto count = [&](float size) {
        return std::clamp(static_cast<int>(std::lround(size / cell)), 1, kMaxCells);
    };
    body.grid.resize(count(width), place.twoD ? 1 : count(breadth), cell,
                     place.position.y - std::max(water.depth, 0.0f));
    placeGrid(body, place);
}

/// The height a Water starts filled to.
float startLevel(const Water& water, float surface) {
    return surface - std::max(water.depth, 0.0f) * (1.0f - std::clamp(water.filled, 0.0f, 1.0f));
}

WaterEdges edgesOf(const Water& water) {
    return water.edges == "open"    ? WaterEdges::Open
           : water.edges == "level" ? WaterEdges::Level
                                    : WaterEdges::Walls;
}

} // namespace

void FluidSystem::sync(World& world) {
    for (auto& [bits, pool] : m_pools) {
        pool->seen = false;
    }
    for (auto& [bits, body] : m_waters) {
        body->seen = false;
    }
    world.each<Fluid>([&](Entity e, Fluid& fluid) {
        const auto place = placeOf(world, e);
        if (!place) {
            return;
        }
        auto& pool = m_pools[e.toBits()];
        if (!pool || pool->particles.twoD() != place->twoD) {
            pool = std::make_unique<Pool>(place->twoD);
        }
        pool->seen = true;
        pool->particles.configure(settingsOf(fluid, place->twoD));
        const Pool::Key key{*place, fluid.size, fluid.spacing, fluid.maxParticles};
        if (!pool->started && !(pool->key == key)) {
            pool->key = key;
            fillBlock(pool->particles, fluid, *place);
        }
    });
    world.each<Water>([&](Entity e, Water& water) {
        const auto place = placeOf(world, e);
        if (!place) {
            return;
        }
        auto& body = m_waters[e.toBits()];
        if (!body) {
            body = std::make_unique<Body>();
        }
        body->seen = true;
        const Body::Key key{*place, water.size, water.depth, water.cellSize, water.filled};
        if (body->started) {
            // Moved while running: the water goes along, and finds new ground.
            if (!(key.place == body->key.place) && key.place.scale == body->key.place.scale) {
                body->move(*place, edgesOf(water) == WaterEdges::Level);
            }
            body->key.place =
                key.place.scale == body->key.place.scale ? key.place : body->key.place;
        }
        if (!(body->key == key)) {
            body->key = key;
            body->started = false;
            body->fresh = true;
            layOut(body->water, water, *place);
            body->water.grid.fillTo(startLevel(water, place->position.y));
        }
        WaterGrid& grid = body->water.grid;
        const WaterEdges edges = edgesOf(water);
        if (grid.edges != edges ||
            (edges == WaterEdges::Level && grid.level != place->position.y)) {
            grid.wake();
        }
        grid.edges = edges;
        grid.level = place->position.y;
        grid.damping = std::max(water.damping, 0.0f);
        body->water.waveHeight = std::max(water.waveHeight, 0.0f);
        body->water.waveLength = std::max(water.waveLength, 0.1f);
        body->water.waveAngle = degreesToRadians(water.waveAngle);
    });
    std::erase_if(m_pools, [](const auto& entry) { return !entry.second->seen; });
    std::erase_if(m_waters, [](const auto& entry) { return !entry.second->seen; });
}

void FluidSystem::Body::move(const FluidPlace& place, bool level) {
    // A tide rises over the ground it has. Anything else takes its height along.
    if (!level) {
        water.grid.lift(place.position.y - key.place.position.y);
    }
    placeGrid(water, place);
    water.grid.wake();
    groundState.reset();
}

// --- Sources and drains ------------------------------------------------------------------

namespace {

/// The liquid that a source or drain on `e` names.
Entity fluidNamed(World& world, Entity e, const std::string& name) {
    if (!name.empty()) {
        return world.findByName(name);
    }
    for (Entity at = e; at != kNullEntity; at = world.parentOf(at)) {
        if (world.has<Fluid>(at) || world.has<Water>(at)) {
            return at;
        }
    }
    return kNullEntity;
}

/// Columns of a grid, both ends included. Empty if x0 > x1 or z0 > z1.
struct CellRange {
    int x0, x1, z0, z1;
};

/// The columns that a box at `place` can reach, and a few around them.
CellRange cellsUnder(const WaterBody& water, const FluidPlace& place, Vec3 half) {
    const Vec2 middle = water.toGrid(place.position);
    const Vec3 sides[] = {rotate(place.rotation, {half.x, 0.0f, 0.0f}),
                          rotate(place.rotation, {0.0f, half.y, 0.0f}),
                          rotate(place.rotation, {0.0f, 0.0f, half.z})};
    const auto range = [&](float center, Vec3 axis, int count) {
        float reach = 0.0f;
        for (const Vec3& side : sides) {
            reach += std::abs(dot(side, axis));
        }
        const float cell = water.grid.cellSize();
        const auto most = static_cast<float>(count);
        return std::pair{
            static_cast<int>(std::clamp((center - reach) / cell - 1.0f, 0.0f, most)),
            static_cast<int>(std::clamp((center + reach) / cell + 1.0f, -1.0f, most - 1.0f))};
    };
    const auto [x0, x1] = range(middle.x, water.axisX, water.grid.cellsX());
    if (water.twoD) {
        return {x0, x1, 0, 0};
    }
    const auto [z0, z1] = range(middle.y, water.axisZ, water.grid.cellsZ());
    return {x0, x1, z0, z1};
}

/// The space a Water can fill.
Aabb boundsOf(const WaterBody& water, float bottom, float top) {
    const WaterGrid& grid = water.grid;
    const float width = static_cast<float>(grid.cellsX()) * grid.cellSize();
    const float breadth = water.twoD ? 0.0f : static_cast<float>(grid.cellsZ()) * grid.cellSize();
    Aabb box;
    for (const Vec2 corner : {Vec2{0, 0}, Vec2{width, 0}, Vec2{0, breadth}, Vec2{width, breadth}}) {
        box.add(water.toWorld(corner.x, corner.y, bottom));
        box.add(water.toWorld(corner.x, corner.y, top));
    }
    if (water.twoD) {
        box.min.z = -1.0f;
        box.max.z = 1.0f;
    }
    return box;
}

} // namespace

void FluidSystem::stepSources(World& world, bool twoD, float dt) {
    world.each<FluidSource>([&](Entity e, FluidSource& source) {
        const auto place = placeOf(world, e);
        if (!source.enabled || !place || place->twoD != twoD) {
            return;
        }
        const Entity target = fluidNamed(world, e, source.fluid);
        const Vec3 velocity = rotate(place->rotation, source.velocity);
        const float speed = length(velocity);
        const float radius = std::max(source.radius, 0.0f);
        const float opening = twoD ? 2.0f * radius : kPi * radius * radius;
        if (const auto water = m_waters.find(target.toBits());
            water != m_waters.end() && water->second->water.twoD == twoD) {
            WaterBody& body = water->second->water;
            const Vec2 at = body.toGrid(place->position);
            const float added = body.grid.addVolume(at.x, at.y, radius, speed * opening * dt);
            if (added > 0.0f) {
                body.grid.push(at.x, at.y, radius, dot(velocity, body.axisX) * dt * 4.0f,
                               dot(velocity, body.axisZ) * dt * 4.0f);
            }
            return;
        }
        const auto found = m_pools.find(target.toBits());
        if (found == m_pools.end() || found->second->particles.twoD() != twoD || speed <= 0.0f) {
            return;
        }
        // A sheet of particles across the opening for every spacing the liquid moves.
        ParticleFluid& particles = found->second->particles;
        const float d = particles.settings().spacing;
        const Vec3 out = velocity / speed;
        const Vec3 side = twoD ? Vec3{-out.y, out.x, 0.0f}
                               : normalize(cross(out, std::abs(out.y) < 0.9f ? kUp : kRight));
        const Vec3 other = cross(out, side);
        const int reach = static_cast<int>(radius / d);
        float& progress = m_sources[e.toBits()];
        progress += speed * dt;
        for (; progress >= d; progress -= d) {
            const Vec3 center = place->position + out * (progress - d);
            for (int a = -reach; a <= reach; ++a) {
                for (int b = twoD ? 0 : -reach; b <= (twoD ? 0 : reach); ++b) {
                    const Vec3 off =
                        (side * static_cast<float>(a) + other * static_cast<float>(b)) * d;
                    if (length(off) <= radius + 0.01f * d) {
                        particles.add(center + off, velocity);
                    }
                }
            }
        }
        found->second->started = true;
    });
}

void FluidSystem::stepDrains(World& world, bool twoD, float dt) {
    world.each<FluidDrain>([&](Entity e, FluidDrain& drain) {
        const auto place = placeOf(world, e);
        if (!drain.enabled || !place || place->twoD != twoD) {
            return;
        }
        const std::uint64_t only = drain.fluid.empty() ? 0 : world.findByName(drain.fluid).toBits();
        const bool limited = drain.rate > 0.0f;
        float& left = m_drains[e.toBits()];
        // Saves up for a whole particle, but no more than a second's worth beyond that.
        float particle = 0.0f;
        for (const auto& [bits, pool] : m_pools) {
            particle = std::max(particle, pool->particles.particleVolume());
        }
        left = limited ? std::min(left + drain.rate * dt, drain.rate + particle) : 0.0f;
        const Vec3 half = Vec3{drain.size.x * place->scale.x, drain.size.y * place->scale.y,
                               drain.size.z * place->scale.z} *
                          0.5f;
        const Quat back = conjugate(place->rotation);
        const auto inside = [&](Vec3 p) {
            const Vec3 local = rotate(back, p - place->position);
            return std::abs(local.x) <= std::abs(half.x) && std::abs(local.y) <= std::abs(half.y) &&
                   (twoD || std::abs(local.z) <= std::abs(half.z));
        };
        for (auto& [bits, pool] : m_pools) {
            ParticleFluid& particles = pool->particles;
            if (particles.twoD() != twoD || (!drain.fluid.empty() && bits != only)) {
                continue;
            }
            const float each = particles.particleVolume();
            particles.removeIf([&](std::size_t i) {
                if ((limited && left < each) || !inside(particles.positions()[i])) {
                    return false;
                }
                left -= limited ? each : 0.0f;
                return true;
            });
        }
        for (auto& [bits, entry] : m_waters) {
            WaterBody& body = entry->water;
            if (body.twoD != twoD || (!drain.fluid.empty() && bits != only)) {
                continue;
            }
            WaterGrid& grid = body.grid;
            const float area = grid.cellSize() * (twoD ? 1.0f : grid.cellSize());
            // Takes the water above the lowest part of the box.
            const float bottom = place->position.y - std::abs(half.y);
            const CellRange cells = cellsUnder(body, *place, half);
            for (int cz = cells.z0; cz <= cells.z1; ++cz) {
                for (int cx = cells.x0; cx <= cells.x1; ++cx) {
                    const std::size_t c = grid.index(cx, cz);
                    if (grid.depth(c) <= 0.0f || grid.surface(c) <= bottom) {
                        continue;
                    }
                    Vec3 at = body.toWorld((static_cast<float>(cx) + 0.5f) * grid.cellSize(),
                                           (static_cast<float>(cz) + 0.5f) * grid.cellSize(),
                                           place->position.y);
                    at.z = twoD ? 0.0f : at.z;
                    if (!inside(at)) {
                        continue;
                    }
                    float take = std::min(grid.depth(c), grid.surface(c) - bottom);
                    if (limited) {
                        take = std::min(take, left / area);
                        left -= take * area;
                    }
                    if (take > 0.0f) {
                        grid.setDepth(c, grid.depth(c) - take);
                    }
                }
            }
        }
    });
}

/// Particles that fall into water become part of it.
void FluidSystem::joinWater(World& world) {
    for (auto& [bits, pool] : m_pools) {
        const Fluid* fluid = world.get<Fluid>(Entity::fromBits(bits));
        if (fluid == nullptr || !fluid->joinsWater) {
            continue;
        }
        ParticleFluid& particles = pool->particles;
        for (auto& [other, entry] : m_waters) {
            WaterBody& body = entry->water;
            if (body.twoD != particles.twoD() || !entry->started) {
                continue;
            }
            const float ground = 0.5f * particles.settings().spacing;
            particles.removeIf([&](std::size_t i) {
                const Vec3 p = particles.positions()[i];
                const Vec2 at = body.toGrid(p);
                const WaterGrid::Sample here = body.grid.sample(at.x, at.y);
                // A step later than it goes in, so that streams are seen to reach the water.
                const float high = std::max(p.y, particles.previousPositions()[i].y);
                if (!here.wet || high > here.surface || p.y < here.surface - here.depth - ground) {
                    return false;
                }
                const Vec3 v = particles.velocities()[i];
                const float volume = particles.particleVolume();
                const float r = particles.settings().spacing;
                body.grid.addVolume(at.x, at.y, r, volume);
                // It brings its momentum along, shared with the water it lands in.
                const float cell = body.grid.cellSize();
                const float share = std::min(
                    volume / (std::max(here.depth, 0.1f * cell) * cell * (body.twoD ? 1.0f : cell)),
                    1.0f);
                body.grid.push(at.x, at.y, r, dot(v, body.axisX) * share,
                               dot(v, body.axisZ) * share);
                return true;
            });
        }
    }
}

// --- Bodies in water ---------------------------------------------------------------------

/// Looks for the ground under all of a Water's cells, or under some of them each step
/// after something there has changed. Rays are slow, above all in Debug builds, so
/// water over ground that stays as it is casts none.
void FluidSystem::findGround(Body& body, FluidSolids& solids, float rise, bool all) {
    WaterGrid& grid = body.water.grid;
    const std::size_t count = grid.cellCount();
    const float top = body.key.place.position.y + std::max(rise, 0.01f);
    const float bottom = body.key.place.position.y - std::max(body.key.depth, 0.0f);
    const auto state = solids.groundState(boundsOf(body.water, bottom, top));
    if (all || !state || state != body.groundState || top != body.groundTop) {
        body.groundLeft = count;
    }
    body.groundState = state;
    body.groundTop = top;
    // The whole of a small Water within half a second.
    const std::size_t looks =
        all ? count : std::min({count / 30 + 1, kGroundPerStep, body.groundLeft});
    body.groundLeft -= looks;
    const auto nx = static_cast<std::size_t>(grid.cellsX());
    for (std::size_t i = 0; i < looks; ++i) {
        const std::size_t c = body.nextGround;
        body.nextGround = (c + 1) % count;
        const float x = (static_cast<float>(c % nx) + 0.5f) * grid.cellSize();
        const float z = (static_cast<float>(c / nx) + 0.5f) * grid.cellSize();
        Vec3 from = body.water.toWorld(x, z, top);
        from.z = body.water.twoD ? 0.0f : from.z;
        const auto ground = solids.groundBelow(from, top - bottom);
        grid.setGround(c, ground ? std::max(*ground, bottom) : bottom);
    }
}

void FluidSystem::floatBodies(World& world, Entity entity, Body& body, FluidSolids& solids,
                              float gravity, float dt) {
    const Water& settings = *world.get<Water>(entity);
    WaterBody& water = body.water;
    WaterGrid& grid = water.grid;
    const float y = body.key.place.position.y;
    const Aabb box = boundsOf(water, y - settings.depth,
                              y + std::max(settings.rise, 0.0f) + settings.waveHeight);
    grid.clearDisplaced();
    const auto surfaceAt = [&](const WaterGrid::Sample& s, float x, float z) {
        return s.surface + water.swell(x, z, s.depth);
    };
    for (const FloatingBody& thing : solids.bodiesIn(box)) {
        // The box around it, in cells.
        const Vec3 half = thing.bounds.extents();
        const Vec2 at = water.toGrid(thing.bounds.center());
        const float hx = std::abs(water.axisX.x) * half.x + std::abs(water.axisX.z) * half.z;
        const float hz = std::abs(water.axisZ.x) * half.x + std::abs(water.axisZ.z) * half.z;
        // It would be thrown about by the water that it pushes aside itself, or that
        // something next to it does, so look past those.
        const auto pastThem = [&](Vec2 way, float across) {
            const float cell = grid.cellSize();
            const float first = across + 0.75f * cell;
            for (float d = first; d <= first + 2.0f * across + 2.0f * cell; d += cell) {
                const Vec2 p = at + way * d;
                const int cx = static_cast<int>(std::floor(p.x / cell));
                const int cz = static_cast<int>(std::floor(p.y / cell));
                if (cx < 0 || cz < 0 || cx >= grid.cellsX() || cz >= grid.cellsZ()) {
                    break;
                }
                if (grid.displaced(grid.index(cx, cz)) <= grid.dryDepth()) {
                    return d;
                }
            }
            return first;
        };
        const float reach[] = {pastThem({-1, 0}, hx), pastThem({1, 0}, hx), pastThem({0, -1}, hz),
                               pastThem({0, 1}, hz)};
        const Vec2 around[] = {{at.x - reach[0], at.y},
                               {at.x + reach[1], at.y},
                               {at.x, at.y - reach[2]},
                               {at.x, at.y + reach[3]}};
        float heights[4]{};
        float sum = 0.0f;
        float found = 0.0f;
        Vec3 flow;
        const int sides = water.twoD ? 2 : 4;
        for (int i = 0; i < sides; ++i) {
            const WaterGrid::Sample s = grid.sample(around[i].x, around[i].y);
            heights[i] = s.wet ? surfaceAt(s, around[i].x, around[i].y) : NAN;
            if (s.wet) {
                sum += heights[i];
                found += 1.0f;
                flow += water.axisX * s.flowX + water.axisZ * s.flowZ;
            }
        }
        if (found == 0.0f) {
            // Too close to the sides, or as large as the pool: only the middle is left.
            const WaterGrid::Sample s = grid.sample(at.x, at.y);
            if (!s.wet) {
                continue;
            }
            sum = surfaceAt(s, at.x, at.y);
            found = 1.0f;
            flow = water.axisX * s.flowX + water.axisZ * s.flowZ;
        }
        const float height = sum / found;
        if (thing.bounds.min.y > height) {
            continue;
        }
        const auto slope = [&](int low) {
            const float rise = heights[low + 1] - heights[low];
            return std::isfinite(rise)
                       ? std::clamp(rise / (reach[low] + reach[low + 1]), -1.0f, 1.0f)
                       : 0.0f;
        };
        const Vec3 normal = normalize(kUp - water.axisX * slope(0) -
                                      (water.twoD ? Vec3{} : water.axisZ * slope(2)));
        Vec3 middle = water.toWorld(at.x, at.y, height);
        middle.z = water.twoD ? 0.0f : middle.z;
        Buoyancy buoyancy;
        buoyancy.surface = Plane::fromPointNormal(middle, normal);
        buoyancy.flow = flow / found;
        buoyancy.density = densityOf(settings.density, water.twoD);
        buoyancy.drag = std::max(settings.drag, 0.0f);
        buoyancy.angularDrag = 0.2f * buoyancy.drag;
        // Only of what reaches through the surface; its own rhythm sets the pace.
        const float tall = std::max(thing.bounds.max.y - thing.bounds.min.y, 1e-3f);
        const float draft = std::clamp(height - thing.bounds.min.y, 0.1f * tall, tall);
        const float out = std::clamp(4.0f * (thing.bounds.max.y - height) / tall, 0.0f, 1.0f);
        buoyancy.bobbing = 0.8f * out * std::sqrt(std::max(gravity, 0.0f) / draft);
        buoyancy.flow.y += (water.swell(at.x, at.y, settings.depth, dt) -
                            water.swell(at.x, at.y, settings.depth)) /
                           dt;
        const float volume = solids.applyBuoyancy(thing.id, buoyancy, dt);
        if (volume <= 0.0f) {
            continue;
        }
        touch(thing.entity, entity, length(thing.velocity - buoyancy.flow),
              {thing.center.x, height, thing.center.z});
        // It pushes that much water aside.
        const float cell = grid.cellSize();
        const auto range = [&](float middleCell, float across, int count) {
            return std::pair{
                std::clamp(static_cast<int>((middleCell - across) / cell), 0, count - 1),
                std::clamp(static_cast<int>((middleCell + across) / cell), 0, count - 1)};
        };
        const auto [x0, x1] = range(at.x, hx * 0.9f, grid.cellsX());
        const auto [z0, z1] = water.twoD ? std::pair{0, 0} : range(at.y, hz * 0.9f, grid.cellsZ());
        const float cells = static_cast<float>((x1 - x0 + 1) * (z1 - z0 + 1));
        const float share = volume / (cells * cell * (water.twoD ? 1.0f : cell));
        for (int z = z0; z <= z1; ++z) {
            for (int x = x0; x <= x1; ++x) {
                grid.displace(grid.index(x, z), share);
            }
        }
    }
}

// --- Stepping ----------------------------------------------------------------------------

void FluidSystem::touch(Entity body, Entity fluid, float speed, Vec3 point) {
    const auto [found, fresh] = m_touches.try_emplace({body.toBits(), fluid.toBits()});
    found->second.age = 0.0f;
    if (fresh) {
        m_events.push_back({body, fluid, true, speed, point});
    }
    found->second.speed = speed;
    found->second.point = point;
}

void FluidSystem::endTouches(World& world, float dt) {
    // Bobbing in and out does not count as leaving.
    constexpr float kPatience = 0.25f;
    std::erase_if(m_touches, [&](auto& entry) {
        auto& [who, touched] = entry;
        const Entity body = Entity::fromBits(who.first);
        const Entity fluid = Entity::fromBits(who.second);
        if (!world.alive(body) || !world.alive(fluid)) {
            return true;
        }
        touched.age += dt;
        if (touched.age <= kPatience) {
            return false;
        }
        m_events.push_back({body, fluid, false, touched.speed, touched.point});
        return true;
    });
}

void FluidSystem::step(World& world, const FluidWorlds& worlds, float dt) {
    m_events.clear();
    sync(world);
    if (dt <= 0.0f) {
        return;
    }
    // Enough particles to be a splash rather than a drop.
    constexpr std::uint32_t kEnough = 3;
    for (const bool twoD : {false, true}) {
        FluidSolids* solids = twoD ? worlds.solids2D : worlds.solids3D;
        if (solids == nullptr) {
            continue;
        }
        const Vec3 gravity =
            twoD ? Vec3{worlds.gravity2D.x, worlds.gravity2D.y, 0.0f} : worlds.gravity3D;
        for (auto& [bits, body] : m_waters) {
            if (body->water.twoD != twoD) {
                continue;
            }
            const Water& water = *world.get<Water>(Entity::fromBits(bits));
            const ProfileScope scope("Water: ground");
            findGround(*body, *solids, water.rise, !body->started);
            if (!body->started && body->fresh) {
                body->water.grid.fillTo(startLevel(water, body->key.place.position.y));
            }
            body->started = true;
            body->fresh = false;
        }
        stepSources(world, twoD, dt);
        stepDrains(world, twoD, dt);
        for (auto& [bits, pool] : m_pools) {
            if (pool->particles.twoD() != twoD) {
                continue;
            }
            const Entity e = Entity::fromBits(bits);
            const Fluid& fluid = *world.get<Fluid>(e);
            pool->started = true;
            const ProfileScope scope("Fluid: particles");
            pool->trim(fluid, placeOf(world, e)->position);
            pool->particles.step(dt, gravity * fluid.gravityScale, solids);
            for (const FluidBody& body : pool->particles.touched()) {
                if (body.touching >= kEnough) {
                    touch(body.entity, e, length(body.velocity), body.center);
                }
            }
        }
        joinWater(world);
        for (auto& [bits, body] : m_waters) {
            if (body->water.twoD == twoD) {
                body->water.time += static_cast<double>(dt);
                {
                    const ProfileScope scope("Water: floating");
                    floatBodies(world, Entity::fromBits(bits), *body, *solids, -gravity.y, dt);
                }
                const ProfileScope scope("Water: waves");
                body->water.grid.step(dt, -gravity.y);
            }
        }
        solids->endStep();
    }
    endTouches(world, dt);
    std::erase_if(m_sources,
                  [&](const auto& s) { return !world.alive(Entity::fromBits(s.first)); });
    std::erase_if(m_drains, [&](const auto& d) { return !world.alive(Entity::fromBits(d.first)); });
}

/// Removes particles that are too many, too old, or too far away.
void FluidSystem::Pool::trim(const Fluid& fluid, Vec3 center) {
    const auto most = static_cast<std::size_t>(std::max(fluid.maxParticles, 0));
    float oldest = fluid.lifetime > 0.0f ? fluid.lifetime : INFINITY;
    std::size_t extra = 0; // of those exactly as old as the oldest that stay
    if (particles.size() > most) {
        std::vector<float> ages(particles.ages().begin(), particles.ages().end());
        const auto cut = ages.begin() + static_cast<std::ptrdiff_t>(most);
        std::ranges::nth_element(ages, cut);
        if (*cut <= oldest) {
            oldest = *cut;
            const auto older = std::ranges::count_if(ages, [&](float a) { return a > oldest; });
            extra = particles.size() - most - static_cast<std::size_t>(older);
        }
    }
    const float range = std::max(fluid.range, 0.0f);
    particles.removeIf([&](std::size_t i) {
        const float age = particles.ages()[i];
        if (age == oldest && extra > 0) {
            --extra;
            return true;
        }
        return age > oldest || lengthSquared(particles.positions()[i] - center) > range * range;
    });
}

} // namespace splitter
