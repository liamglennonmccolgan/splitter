// FluidSystem: questions about liquids, changes to them, and saved games.

#include "fluid/FluidSystemState.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/fluid/WaterSurface.hpp"
#include "json/Json.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <span>

namespace splitter {

const ParticleFluid* FluidSystem::particles(Entity entity) const {
    const auto found = m_pools.find(entity.toBits());
    return found != m_pools.end() ? &found->second->particles : nullptr;
}

const WaterBody* FluidSystem::water(Entity entity) const {
    const auto found = m_waters.find(entity.toBits());
    return found != m_waters.end() ? &found->second->water : nullptr;
}

// --- Questions ---------------------------------------------------------------------------

std::optional<FluidAt> FluidSystem::at(Vec3 point, bool twoD) const {
    if (twoD) {
        point.z = 0.0f;
    }
    std::optional<FluidAt> best;
    for (const auto& [bits, entry] : m_waters) {
        const WaterBody& body = entry->water;
        const Vec2 at = body.toGrid(point);
        if (body.twoD != twoD) {
            continue;
        }
        const WaterGrid::Sample s = body.grid.sample(at.x, body.twoD ? 0.0f : at.y);
        const float surface = s.surface + body.swell(at.x, at.y, s.depth);
        if (s.wet && point.y <= surface && point.y >= surface - s.depth - 0.01f &&
            (!best || surface > best->surface)) {
            best = {Entity::fromBits(bits), surface - point.y, surface,
                    body.axisX * s.flowX + body.axisZ * s.flowZ};
        }
    }
    for (const auto& [bits, pool] : m_pools) {
        const ParticleFluid& fluid = pool->particles;
        if (fluid.twoD() != twoD) {
            continue;
        }
        // The liquid around the point, and the column of it straight above.
        const float d = fluid.settings().spacing;
        Vec3 velocity;
        float around = 0.0f;
        std::vector<float> column;
        for (std::size_t i = 0; i < fluid.size(); ++i) {
            const Vec3 to = fluid.positions()[i] - point;
            if (to.x * to.x + to.z * to.z > d * d || to.y < -d) {
                continue;
            }
            if (lengthSquared(to) < 1.44f * d * d) {
                velocity += fluid.velocities()[i];
                around += 1.0f;
            }
            column.push_back(to.y);
        }
        if (around == 0.0f) {
            continue;
        }
        std::ranges::sort(column);
        float top = -d;
        for (const float y : column) {
            if (y > top + 1.5f * d) {
                break; // a gap: the rest is a splash, or another layer
            }
            top = y;
        }
        const float surface = point.y + top + 0.5f * d;
        if (surface >= point.y && (!best || surface > best->surface)) {
            best = {Entity::fromBits(bits), surface - point.y, surface, velocity / around};
        }
    }
    return best;
}

double FluidSystem::volume(Entity fluid, const Aabb* box) const {
    double total = 0.0;
    const bool every = fluid == kNullEntity;
    for (const auto& [bits, pool] : m_pools) {
        if (!every && bits != fluid.toBits()) {
            continue;
        }
        const ParticleFluid& particles = pool->particles;
        std::size_t inside = particles.size();
        if (box != nullptr) {
            inside = static_cast<std::size_t>(std::ranges::count_if(
                particles.positions(), [&](Vec3 p) { return box->contains(p); }));
        }
        total += static_cast<double>(inside) * static_cast<double>(particles.particleVolume());
    }
    for (const auto& [bits, entry] : m_waters) {
        if (!every && bits != fluid.toBits()) {
            continue;
        }
        const WaterBody& body = entry->water;
        const WaterGrid& grid = body.grid;
        if (box == nullptr) {
            total += grid.volume();
            continue;
        }
        const float cell = grid.cellSize();
        const auto nx = static_cast<std::size_t>(grid.cellsX());
        for (std::size_t c = 0; c < grid.cellCount(); ++c) {
            Vec3 p = body.toWorld((static_cast<float>(c % nx) + 0.5f) * cell,
                                  (static_cast<float>(c / nx) + 0.5f) * cell, box->min.y);
            p.z = body.twoD ? box->min.z : p.z;
            if (box->contains(p)) {
                const float low = std::max(grid.ground(c), box->min.y);
                const float high = std::min(grid.surface(c), box->max.y);
                total += static_cast<double>(std::max(high - low, 0.0f) * cell *
                                             (body.twoD ? 1.0f : cell));
            }
        }
    }
    return total;
}

namespace {

/// Where along a ray it goes under a Water's surface.
std::optional<float> meetWater(const WaterBody& water, Vec3 origin, Vec3 direction,
                               float distance) {
    Aabb box = waterSurfaceBounds(water);
    if (box.empty()) {
        return std::nullopt;
    }
    if (water.twoD) {
        box.min.z = -1.0f;
        box.max.z = 1.0f;
    }
    const auto enters = intersect(Ray{origin, direction}, box); // 0 from inside
    if (!enters || *enters > distance) {
        return std::nullopt;
    }
    float along = *enters;
    const auto under = [&](float t) {
        const Vec3 p = origin + direction * t;
        const Vec2 at = water.toGrid(p);
        const WaterGrid::Sample s = water.grid.sample(at.x, water.twoD ? 0.0f : at.y);
        return s.wet && p.y >= s.surface - s.depth &&
               p.y <= s.surface + water.swell(at.x, at.y, s.depth);
    };
    // Through the box at most, in steps too short to miss a wave.
    const float step = 0.25f * water.grid.cellSize();
    const float end = std::min(distance, along + 2.0f * length(box.extents()));
    for (; along <= end; along += step) {
        if (!under(along)) {
            continue;
        }
        float before = std::max(along - step, 0.0f);
        for (int i = 0; i < 8; ++i) {
            const float middle = 0.5f * (before + along);
            (under(middle) ? along : before) = middle;
        }
        return along;
    }
    return std::nullopt;
}

/// Where along a ray it comes within `radius` of a particle.
std::optional<float> meetParticles(std::span<const Vec3> particles, float radius, Vec3 origin,
                                   Vec3 direction, float distance) {
    std::optional<float> nearest;
    for (const Vec3 p : particles) {
        const Vec3 to = p - origin;
        const float middle = dot(to, direction);
        const float inside = radius * radius - (lengthSquared(to) - middle * middle);
        if (inside < 0.0f) {
            continue;
        }
        const float half = std::sqrt(inside);
        const float t = std::max(middle - half, 0.0f);
        if (middle + half >= 0.0f && t <= distance && (!nearest || t < *nearest)) {
            nearest = t;
        }
    }
    return nearest;
}

} // namespace

std::optional<FluidHit> FluidSystem::raycast(Vec3 origin, Vec3 direction, float distance,
                                             bool twoD) const {
    std::optional<FluidHit> best;
    const auto keep = [&](std::uint64_t bits, std::optional<float> t) {
        if (t && (!best || *t < best->distance)) {
            best = {Entity::fromBits(bits), origin + direction * *t, *t};
        }
    };
    for (const auto& [bits, entry] : m_waters) {
        if (entry->water.twoD == twoD) {
            keep(bits, meetWater(entry->water, origin, direction, distance));
        }
    }
    for (const auto& [bits, pool] : m_pools) {
        const ParticleFluid& fluid = pool->particles;
        if (fluid.twoD() == twoD) {
            // Wide enough that liquid at rest has no gaps to look through.
            keep(bits, meetParticles(fluid.positions(), 0.75f * fluid.settings().spacing, origin,
                                     direction, distance));
        }
    }
    return best;
}

std::optional<FluidShape> FluidSystem::shape(Entity fluid) const {
    FluidShape out;
    float total = 0.0f;
    const auto add = [&](Vec3 low, Vec3 high, Vec3 velocity, float share) {
        const float speed = length(velocity);
        out.bounds.add(low);
        out.bounds.add(high);
        out.center += (low + high) * (0.5f * share);
        out.averageSpeed += speed * share;
        out.topSpeed = std::max(out.topSpeed, speed);
        total += share;
    };
    if (const ParticleFluid* pool = particles(fluid)) {
        out.volume = volume(fluid);
        out.particles = pool->size();
        for (std::size_t i = 0; i < pool->size(); ++i) {
            const Vec3 p = pool->positions()[i];
            add(p, p, pool->velocities()[i], 1.0f);
        }
        out.lowest = out.bounds.min.y;
        out.highest = out.bounds.max.y;
    } else if (const WaterBody* body = water(fluid)) {
        const WaterGrid& grid = body->grid;
        out.volume = grid.volume();
        out.lowest = INFINITY;
        out.highest = -INFINITY;
        for (int z = 0; z < grid.cellsZ(); ++z) {
            for (int x = 0; x < grid.cellsX(); ++x) {
                const std::size_t c = grid.index(x, z);
                if (!grid.wet(c)) {
                    continue;
                }
                const float gx = (static_cast<float>(x) + 0.5f) * grid.cellSize();
                const float gz = (static_cast<float>(z) + 0.5f) * grid.cellSize();
                Vec3 low = body->toWorld(gx, gz, grid.ground(c));
                low.z = body->twoD ? 0.0f : low.z;
                const Vec3 high{low.x, grid.surface(c), low.z};
                add(low, high, body->axisX * grid.flowX(c) + body->axisZ * grid.flowZ(c),
                    grid.depth(c));
                out.lowest = std::min(out.lowest, high.y);
                out.highest = std::max(out.highest, high.y);
            }
        }
    } else {
        return std::nullopt;
    }
    if (total <= 0.0f) {
        out.lowest = 0.0f;
        out.highest = 0.0f;
        return out;
    }
    out.center = out.center / total;
    out.averageSpeed /= total;
    return out;
}

// --- Changes -----------------------------------------------------------------------------

float FluidSystem::add(World& world, Entity fluid, Vec3 point, float volume, Vec3 velocity) {
    if (!(volume > 0.0f)) {
        return 0.0f;
    }
    sync(world); // it may have been made this very step
    if (const auto found = m_waters.find(fluid.toBits()); found != m_waters.end()) {
        WaterBody& body = found->second->water;
        const Vec2 at = body.toGrid(point);
        const float radius = body.twoD ? std::sqrt(volume) : std::cbrt(volume);
        const float added = body.grid.addVolume(at.x, at.y, radius, volume);
        body.grid.push(at.x, at.y, radius, dot(velocity, body.axisX), dot(velocity, body.axisZ));
        return added;
    }
    const auto found = m_pools.find(fluid.toBits());
    const Fluid* settings = world.get<Fluid>(fluid);
    if (found == m_pools.end() || settings == nullptr) {
        return 0.0f;
    }
    ParticleFluid& particles = found->second->particles;
    const float each = particles.particleVolume();
    const auto most = static_cast<float>(std::max(settings->maxParticles, 0));
    const auto count = static_cast<std::size_t>(std::min(std::round(volume / each), most));
    // The places on a grid nearest to the point: a ball.
    const float d = particles.settings().spacing;
    const auto wanted = static_cast<float>(count);
    const int reach = 1 + static_cast<int>(particles.twoD() ? std::sqrt(wanted / kPi)
                                                            : std::cbrt(wanted * 0.24f));
    std::vector<Vec3> places;
    const int depth = particles.twoD() ? 0 : reach;
    for (int z = -depth; z <= depth; ++z) {
        for (int y = -reach; y <= reach; ++y) {
            for (int x = -reach; x <= reach; ++x) {
                places.push_back(
                    Vec3{static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)} * d);
            }
        }
    }
    std::ranges::stable_sort(places, {}, [](Vec3 p) { return lengthSquared(p); });
    places.resize(std::min(places.size(), count));
    for (const Vec3 place : places) {
        particles.add(point + place, velocity);
    }
    found->second->started = true;
    return static_cast<float>(places.size()) * each;
}

float FluidSystem::remove(Entity fluid, Vec3 point, float radius) {
    if (const auto found = m_pools.find(fluid.toBits()); found != m_pools.end()) {
        ParticleFluid& particles = found->second->particles;
        const std::size_t gone = particles.removeIf([&](std::size_t i) {
            return lengthSquared(particles.positions()[i] - point) < radius * radius;
        });
        return static_cast<float>(gone) * particles.particleVolume();
    }
    float taken = 0.0f;
    if (const auto found = m_waters.find(fluid.toBits()); found != m_waters.end()) {
        WaterBody& body = found->second->water;
        WaterGrid& grid = body.grid;
        const Vec2 at = body.toGrid(point);
        const float cell = grid.cellSize();
        const auto nx = static_cast<std::size_t>(grid.cellsX());
        for (std::size_t c = 0; c < grid.cellCount(); ++c) {
            const float dx = (static_cast<float>(c % nx) + 0.5f) * cell - at.x;
            const float dz = body.twoD ? 0.0f : (static_cast<float>(c / nx) + 0.5f) * cell - at.y;
            const float half2 = radius * radius - dx * dx - dz * dz;
            if (half2 <= 0.0f) {
                continue;
            }
            const float half = std::sqrt(half2);
            const float inside = std::min(grid.surface(c), point.y + half) -
                                 std::max(grid.ground(c), point.y - half);
            const float take = std::clamp(inside, 0.0f, grid.depth(c));
            if (take > 0.0f) {
                grid.setDepth(c, grid.depth(c) - take);
                taken += take * cell * (body.twoD ? 1.0f : cell);
            }
        }
    }
    return taken;
}

void FluidSystem::push(Vec3 point, float radius, Vec3 velocity, bool twoD) {
    radius = std::max(radius, 1e-3f);
    for (auto& [bits, pool] : m_pools) {
        if (pool->particles.twoD() == twoD) {
            pool->particles.push([&](Vec3 p, Vec3) {
                const float near = 1.0f - lengthSquared(p - point) / (radius * radius);
                return near > 0.0f ? velocity * near : Vec3{};
            });
        }
    }
    for (auto& [bits, entry] : m_waters) {
        WaterBody& body = entry->water;
        const Vec2 at = body.toGrid(point);
        const WaterGrid::Sample s = body.grid.sample(at.x, at.y);
        if (body.twoD == twoD && s.wet && point.y - radius < s.surface &&
            point.y + radius > s.surface - s.depth) {
            body.grid.push(at.x, at.y, radius, dot(velocity, body.axisX),
                           dot(velocity, body.axisZ));
        }
    }
}

void FluidSystem::burst(Vec3 point, float radius, float speed, bool twoD) {
    radius = std::max(radius, 1e-3f);
    for (auto& [bits, pool] : m_pools) {
        if (pool->particles.twoD() == twoD) {
            pool->particles.push([&](Vec3 p, Vec3) {
                const Vec3 away = p - point;
                const float far = length(away);
                return far < radius && far > 1e-5f ? away * (speed * (1.0f - far / radius) / far)
                                                   : Vec3{};
            });
        }
    }
    for (auto& [bits, entry] : m_waters) {
        WaterBody& body = entry->water;
        const Vec2 at = body.toGrid(point);
        const WaterGrid::Sample s = body.grid.sample(at.x, at.y);
        if (body.twoD != twoD || !s.wet || point.y - radius > s.surface ||
            point.y + radius < s.surface - s.depth) {
            continue;
        }
        // Four pushes outward leave a hollow with a ring of high water around it.
        const float off = 0.5f * radius;
        for (const Vec2 way : {Vec2{1, 0}, Vec2{-1, 0}, Vec2{0, 1}, Vec2{0, -1}}) {
            if (!twoD || way.x != 0.0f) {
                body.grid.push(at.x + way.x * off, at.y + way.y * off, radius, way.x * speed,
                               way.y * speed);
            }
        }
    }
}

void FluidSystem::clear(Entity fluid) {
    if (const auto found = m_pools.find(fluid.toBits()); found != m_pools.end()) {
        found->second->particles.clear();
        found->second->started = true;
    }
    if (const auto found = m_waters.find(fluid.toBits()); found != m_waters.end()) {
        WaterGrid& grid = found->second->water.grid;
        for (std::size_t c = 0; c < grid.cellCount(); ++c) {
            grid.setDepth(c, 0.0f);
        }
        found->second->fresh = false;
    }
}

// --- Saved games -------------------------------------------------------------------------

namespace {

constexpr std::string_view kDigits =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/// Numbers between two limits, as 16 bits each in Base64. Thousands of positions
/// written out as JSON would make saved games huge.
class Packed {
public:
    void put(float value, float low, float high) {
        const float share = high > low ? (value - low) / (high - low) : 0.0f;
        const auto bits =
            static_cast<std::uint32_t>(std::lround(std::clamp(share, 0.0f, 1.0f) * 65535.0f));
        byte(bits & 0xFF);
        byte(bits >> 8);
    }
    [[nodiscard]] std::string finish() {
        if (m_held > 0) {
            m_text += kDigits[(m_bits << (6 - m_held)) & 63];
        }
        return std::move(m_text);
    }

private:
    void byte(std::uint32_t value) {
        m_bits = (m_bits << 8) | value;
        m_held += 8;
        while (m_held >= 6) {
            m_held -= 6;
            m_text += kDigits[(m_bits >> m_held) & 63];
        }
        m_bits &= 0xFF;
    }
    std::string m_text;
    std::uint32_t m_bits = 0;
    int m_held = 0;
};

std::vector<std::uint16_t> unpack(std::string_view text) {
    std::vector<std::uint16_t> out;
    out.reserve(text.size() * 3 / 8);
    std::uint32_t bits = 0;
    int held = 0;
    std::uint32_t low = 0;
    bool half = false;
    for (const char c : text) {
        const std::size_t digit = kDigits.find(c);
        if (digit == std::string_view::npos) {
            return {};
        }
        bits = ((bits << 6) | static_cast<std::uint32_t>(digit)) & 0xFFFFF;
        held += 6;
        if (held >= 8) {
            held -= 8;
            const std::uint32_t byte = (bits >> held) & 0xFF;
            if (half) {
                out.push_back(static_cast<std::uint16_t>(low | (byte << 8)));
            }
            low = byte;
            half = !half;
        }
    }
    return out;
}

float unpackOne(std::uint16_t value, float low, float high) {
    return low + (high - low) * static_cast<float>(value) / 65535.0f;
}

float largest(std::span<const float> values) {
    float most = 0.0f;
    for (const float v : values) {
        most = std::max(most, std::abs(v));
    }
    return most;
}

constexpr float kOldest = 3600.0f;

} // namespace

std::string FluidSystem::save(Entity entity) const {
    json::Value doc = json::Value::object();
    if (const ParticleFluid* fluid = particles(entity);
        fluid != nullptr && m_pools.at(entity.toBits())->started) {
        Aabb box;
        float speed = 0.0f;
        for (std::size_t i = 0; i < fluid->size(); ++i) {
            box.add(fluid->positions()[i]);
            speed = std::max(speed, length(fluid->velocities()[i]));
        }
        if (fluid->size() == 0) {
            box = {{}, {}};
        }
        Packed data;
        for (std::size_t i = 0; i < fluid->size(); ++i) {
            const Vec3 p = fluid->positions()[i];
            const Vec3 v = fluid->velocities()[i];
            data.put(p.x, box.min.x, box.max.x);
            data.put(p.y, box.min.y, box.max.y);
            data.put(p.z, box.min.z, box.max.z);
            data.put(v.x, -speed, speed);
            data.put(v.y, -speed, speed);
            data.put(v.z, -speed, speed);
            data.put(fluid->ages()[i], 0.0f, kOldest);
        }
        doc["low"] = {json::cleanFloat(box.min.x), json::cleanFloat(box.min.y),
                      json::cleanFloat(box.min.z)};
        doc["high"] = {json::cleanFloat(box.max.x), json::cleanFloat(box.max.y),
                       json::cleanFloat(box.max.z)};
        doc["speed"] = json::cleanFloat(speed);
        doc["particles"] = data.finish();
    }
    if (const WaterBody* body = water(entity);
        body != nullptr && m_waters.at(entity.toBits())->started) {
        const WaterGrid& grid = body->grid;
        const float deepest = largest(grid.depths());
        const float fastest = std::max(largest(grid.flowsX()), largest(grid.flowsZ()));
        Packed data;
        for (const float depth : grid.depths()) {
            data.put(depth, 0.0f, deepest);
        }
        for (const float flow : grid.flowsX()) {
            data.put(flow, -fastest, fastest);
        }
        for (const float flow : grid.flowsZ()) {
            data.put(flow, -fastest, fastest);
        }
        doc["cells"] = {grid.cellsX(), grid.cellsZ()};
        doc["deepest"] = json::cleanFloat(deepest);
        doc["fastest"] = json::cleanFloat(fastest);
        doc["time"] = body->time;
        doc["water"] = data.finish();
    }
    return doc.empty() ? std::string() : doc.dump();
}

bool FluidSystem::restore(World& world, Entity entity, std::string_view state) {
    sync(world);
    const auto doc = json::parse(state);
    if (!doc || !doc->is_object()) {
        return false;
    }
    const auto number = [&](const char* name) {
        const auto it = doc->find(name);
        return it != doc->end() && it->is_number() ? it->get<float>() : 0.0f;
    };
    const auto text = [&](const char* name) {
        const auto it = doc->find(name);
        return it != doc->end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    const auto corner = [&](const char* name) {
        const auto it = doc->find(name);
        const bool good = it != doc->end() && it->is_array() && it->size() == 3 &&
                          std::ranges::all_of(*it, [](const auto& v) { return v.is_number(); });
        return good ? Vec3{(*it)[0].template get<float>(), (*it)[1].template get<float>(),
                           (*it)[2].template get<float>()}
                    : Vec3{};
    };
    bool restored = false;
    if (const auto found = m_pools.find(entity.toBits());
        found != m_pools.end() && doc->contains("particles")) {
        const std::vector<std::uint16_t> data = unpack(text("particles"));
        const Vec3 low = corner("low");
        const Vec3 high = corner("high");
        const float speed = number("speed");
        ParticleFluid& fluid = found->second->particles;
        fluid.clear();
        for (std::size_t i = 0; i + 7 <= data.size(); i += 7) {
            fluid.add({unpackOne(data[i], low.x, high.x), unpackOne(data[i + 1], low.y, high.y),
                       unpackOne(data[i + 2], low.z, high.z)},
                      {unpackOne(data[i + 3], -speed, speed), unpackOne(data[i + 4], -speed, speed),
                       unpackOne(data[i + 5], -speed, speed)},
                      unpackOne(data[i + 6], 0.0f, kOldest));
        }
        found->second->started = true;
        restored = true;
    }
    if (const auto found = m_waters.find(entity.toBits());
        found != m_waters.end() && doc->contains("water")) {
        Body& body = *found->second;
        const std::vector<std::uint16_t> data = unpack(text("water"));
        const std::size_t cells = body.water.grid.cellCount();
        const std::size_t faces = body.water.grid.flowsX().size();
        if (data.size() < cells + faces) {
            return false;
        }
        std::vector<float> depths;
        std::vector<float> flows;
        for (std::size_t i = 0; i < data.size(); ++i) {
            if (i < cells) {
                depths.push_back(unpackOne(data[i], 0.0f, number("deepest")));
            } else {
                const float fastest = number("fastest");
                flows.push_back(unpackOne(data[i], -fastest, fastest));
            }
        }
        const std::span<const float> all(flows);
        if (!body.water.grid.restore(depths, all.first(faces), all.subspan(faces))) {
            return false;
        }
        body.water.time = static_cast<double>(number("time"));
        body.fresh = false; // finds its ground, but is not filled again
        restored = true;
    }
    return restored;
}

} // namespace splitter
