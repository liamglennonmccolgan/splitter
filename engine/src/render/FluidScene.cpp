#include "splitter/render/FluidScene.hpp"

#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/fluid/FluidSystem.hpp"
#include "splitter/render/Mesh.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

namespace {

/// Seconds between simulation steps, for what lies between them.
constexpr float kStep = 1.0f / 60.0f;

/// The height of the surface at every column that shows some: wet ones, and those
/// beside them, where it goes on into the shore or comes down to lower ground.
struct Heights {
    std::vector<float> height;
    std::vector<std::uint8_t> shown;
};

Heights surfaceHeights(const WaterBody& water, float ahead) {
    const WaterGrid& grid = water.grid;
    const int nx = grid.cellsX();
    const int nz = grid.cellsZ();
    const float cell = grid.cellSize();
    Heights out;
    out.height.resize(grid.cellCount(), 0.0f);
    out.shown.resize(grid.cellCount(), 0);
    for (int z = 0; z < nz; ++z) {
        for (int x = 0; x < nx; ++x) {
            const std::size_t c = grid.index(x, z);
            if (grid.wet(c)) {
                out.height[c] = grid.surface(c) + water.swell((static_cast<float>(x) + 0.5f) * cell,
                                                              (static_cast<float>(z) + 0.5f) * cell,
                                                              grid.depth(c), ahead);
                out.shown[c] = 1;
            }
        }
    }
    if (water.twoD) {
        return out;
    }
    for (int z = 0; z < nz; ++z) {
        for (int x = 0; x < nx; ++x) {
            const std::size_t c = grid.index(x, z);
            if (out.shown[c] == 1) {
                continue;
            }
            float sum = 0.0f;
            int count = 0;
            for (int dz = std::max(z - 1, 0); dz <= std::min(z + 1, nz - 1); ++dz) {
                for (int dx = std::max(x - 1, 0); dx <= std::min(x + 1, nx - 1); ++dx) {
                    const std::size_t n = grid.index(dx, dz);
                    if (out.shown[n] == 1) {
                        sum += out.height[n];
                        ++count;
                    }
                }
            }
            if (count > 0) {
                out.height[c] =
                    std::min(sum / static_cast<float>(count), grid.ground(c) + 2.0f * cell);
                // Over lower ground it ends there instead of in the air.
                if (grid.ground(c) < out.height[c] - 0.5f * cell) {
                    out.height[c] = grid.ground(c) - 0.02f * cell;
                }
                out.shown[c] = 2;
            }
        }
    }
    return out;
}

/// The liquid's look as a material.
Material3D materialOf(const LiquidSurface& look, bool water, double seconds) {
    Material3D m;
    m.color = {look.color.r, look.color.g, look.color.b, 1.0f};
    m.roughness = look.roughness;
    m.emissive = Vec3{look.emissive.r, look.emissive.g, look.emissive.b} * look.emissiveStrength;
    m.castShadows = look.clarity <= 0.0f;
    Liquid3D liquid;
    liquid.clarity = std::max(look.clarity, 0.0f);
    liquid.refraction = look.refraction;
    liquid.ripples = look.ripples;
    liquid.shoreFoam = water ? look.foam : 0.0f; // particles end where they touch something
    liquid.foam = look.foam;
    liquid.time = static_cast<float>(std::fmod(seconds, 10000.0));
    m.liquid = liquid;
    return m;
}

MeshData meshDataOf(const FluidMesh& mesh) {
    MeshData data;
    data.vertices.reserve(mesh.positions.size());
    for (std::size_t i = 0; i < mesh.positions.size(); ++i) {
        data.vertices.push_back(
            {mesh.positions[i], mesh.normals[i], {mesh.flows[i].x, mesh.flows[i].z}});
    }
    data.indices = mesh.indices;
    data.computeBounds();
    return data;
}

const LiquidSurface* lookOf(World& world, Entity e) {
    const auto* look = world.get<LiquidSurface>(e);
    return look != nullptr && look->visible ? look : nullptr;
}

} // namespace

void buildWaterSurface(const WaterBody& water, float ahead, FluidMesh& mesh) {
    mesh.clear();
    const WaterGrid& grid = water.grid;
    const int nx = grid.cellsX();
    const int nz = grid.cellsZ();
    const float cell = grid.cellSize();
    const Heights heights = surfaceHeights(water, ahead);

    // A vertex at every corner of a shown column, at the average height around it.
    constexpr std::uint32_t kNone = ~0u;
    std::vector<std::uint32_t> corner(
        static_cast<std::size_t>(nx + 1) * static_cast<std::size_t>(nz + 1), kNone);
    const auto cornerIndex = [&](int x, int z) {
        return static_cast<std::size_t>(z) * static_cast<std::size_t>(nx + 1) +
               static_cast<std::size_t>(x);
    };
    for (int z = 0; z <= nz; ++z) {
        for (int x = 0; x <= nx; ++x) {
            float sum = 0.0f;
            float flowX = 0.0f;
            float flowZ = 0.0f;
            int count = 0;
            for (int dz = std::max(z - 1, 0); dz <= std::min(z, nz - 1); ++dz) {
                for (int dx = std::max(x - 1, 0); dx <= std::min(x, nx - 1); ++dx) {
                    const std::size_t c = grid.index(dx, dz);
                    if (heights.shown[c] != 0) {
                        sum += heights.height[c];
                        flowX += grid.flowX(c);
                        flowZ += grid.flowZ(c);
                        ++count;
                    }
                }
            }
            if (count == 0) {
                continue;
            }
            const float share = 1.0f / static_cast<float>(count);
            corner[cornerIndex(x, z)] = static_cast<std::uint32_t>(mesh.positions.size());
            mesh.positions.push_back(water.toWorld(static_cast<float>(x) * cell,
                                                   static_cast<float>(z) * cell, sum * share));
            mesh.flows.push_back((water.axisX * flowX + water.axisZ * flowZ) * share);
        }
    }
    mesh.normals.assign(mesh.positions.size(), kUp);
    for (int z = 0; z <= nz; ++z) {
        for (int x = 0; x <= nx; ++x) {
            const std::uint32_t at = corner[cornerIndex(x, z)];
            if (at == kNone) {
                continue;
            }
            const auto slope = [&](int dx, int dz) {
                float low = mesh.positions[at].y;
                float high = low;
                float cells = 0.0f;
                if (x - dx >= 0 && z - dz >= 0) {
                    if (const auto i = corner[cornerIndex(x - dx, z - dz)]; i != kNone) {
                        low = mesh.positions[i].y;
                        cells += 1.0f;
                    }
                }
                if (x + dx <= nx && z + dz <= nz) {
                    if (const auto i = corner[cornerIndex(x + dx, z + dz)]; i != kNone) {
                        high = mesh.positions[i].y;
                        cells += 1.0f;
                    }
                }
                return cells > 0.0f ? (high - low) / (cells * cell) : 0.0f;
            };
            mesh.normals[at] =
                normalize(kUp - water.axisX * slope(1, 0) - water.axisZ * slope(0, 1));
        }
    }
    // axisZ x axisX is up, so these wind counter-clockwise from above.
    for (int z = 0; z < nz; ++z) {
        for (int x = 0; x < nx; ++x) {
            if (heights.shown[grid.index(x, z)] == 0) {
                continue;
            }
            const std::uint32_t a = corner[cornerIndex(x, z)];
            const std::uint32_t b = corner[cornerIndex(x, z + 1)];
            const std::uint32_t c = corner[cornerIndex(x + 1, z + 1)];
            const std::uint32_t d = corner[cornerIndex(x + 1, z)];
            mesh.indices.insert(mesh.indices.end(), {a, b, c, a, c, d});
        }
    }
}

void buildWaterSection(const WaterBody& water, float ahead, FluidMesh& mesh) {
    mesh.clear();
    const WaterGrid& grid = water.grid;
    const int nx = grid.cellsX();
    const float cell = grid.cellSize();
    const Heights heights = surfaceHeights(water, ahead);
    const float rim = 0.35f * cell;
    for (int x = 0; x < nx; ++x) {
        const std::size_t c = grid.index(x, 0);
        if (heights.shown[c] == 0) {
            continue;
        }
        const float bottom = grid.ground(c);
        const Vec3 flow = water.axisX * grid.flowX(c);
        const auto first = static_cast<std::uint32_t>(mesh.positions.size());
        for (int side = 0; side < 2; ++side) {
            // The surface joins that of the next column, if it has water too.
            const int next = x + (side == 0 ? -1 : 1);
            float top = heights.height[c];
            if (next >= 0 && next < nx) {
                const std::size_t n = grid.index(next, 0);
                if (heights.shown[n] != 0) {
                    top = 0.5f * (top + heights.height[n]);
                }
            }
            top = std::max(top, bottom);
            const float at = static_cast<float>(x + side) * cell;
            for (const auto& [height, inside] :
                 {std::pair{top, 0.0f}, std::pair{std::max(top - rim, bottom), 1.0f},
                  std::pair{bottom, 1.0f}}) {
                Vec3 p = water.toWorld(at, 0.0f, height);
                p.z = water.corner.z;
                mesh.positions.push_back(p);
                mesh.normals.push_back({0.0f, 0.0f, inside});
                mesh.flows.push_back(flow);
            }
        }
        for (const std::uint32_t row : {0u, 1u}) {
            const std::uint32_t a = first + row;
            mesh.indices.insert(mesh.indices.end(), {a, a + 1, a + 4, a, a + 4, a + 3});
        }
    }
}

void FluidScene::blend(const ParticleFluid& particles, float alpha) {
    const auto now = particles.positions();
    const auto before = particles.previousPositions();
    m_positions.resize(now.size());
    for (std::size_t i = 0; i < now.size(); ++i) {
        m_positions[i] = lerp(before[i], now[i], alpha);
    }
}

void FluidScene::draw3D(World& world, const FluidSystem& fluids, Renderer3D& renderer, float alpha,
                        double seconds) {
    for (auto& [id, built] : m_built) {
        built.seen = false;
    }
    const auto draw = [&](const Built& built, const LiquidSurface& look, bool water) {
        renderer.draw(built.mesh, Mat4::identity(), materialOf(look, water, seconds));
    };
    const auto keep = [&](Built& built) {
        if (m_mesh.indices.empty()) {
            built.mesh = {};
        } else {
            built.mesh = renderer.createMesh(meshDataOf(m_mesh));
        }
    };
    for (const Entity e : world.query<Fluid>()) {
        const LiquidSurface* look = lookOf(world, e);
        const ParticleFluid* particles = fluids.particles(e);
        if (look == nullptr || particles == nullptr || particles->twoD()) {
            continue;
        }
        blend(*particles, alpha);
        Built& built = m_built[e.toBits()];
        built.seen = true;
        if (built.positions != m_positions || built.detail != look->detail) {
            buildFluidSurface(m_positions, particles->velocities(), particles->settings().spacing,
                              look->detail, false, m_mesh);
            keep(built);
            built.positions = m_positions;
            built.detail = look->detail;
        }
        draw(built, *look, false);
    }
    for (const Entity e : world.query<Water>()) {
        const LiquidSurface* look = lookOf(world, e);
        const WaterBody* water = fluids.water(e);
        if (look == nullptr || water == nullptr || water->twoD) {
            continue;
        }
        Built& built = m_built[~e.toBits()]; // an entity may have both
        const bool fresh = !built.seen && !built.mesh.valid();
        built.seen = true;
        if (fresh || water->waveHeight > 0.0f || built.revision != water->grid.revision() ||
            built.corner != water->corner || built.axisX != water->axisX) {
            buildWaterSurface(*water, (alpha - 1.0f) * kStep, m_mesh);
            keep(built);
            built.revision = water->grid.revision();
            built.corner = water->corner;
            built.axisX = water->axisX;
        }
        draw(built, *look, true);
    }
    std::erase_if(m_built, [](const auto& item) { return !item.second.seen; });

    const View3D& view = renderer.view();
    const auto around = fluids.at(view.eye, false);
    const LiquidSurface* look = around ? lookOf(world, around->fluid) : nullptr;
    if (look != nullptr) {
        // As far as one can see into it, one can see in it.
        const SunLight& sun = renderer.frame().sun;
        const auto lit = [&](float color, float ambient, float light, float glow) {
            return color * (ambient + 0.4f * sun.intensity * light) + glow * look->emissiveStrength;
        };
        renderer.setFog({lit(look->color.r, view.ambient.r, sun.color.r, look->emissive.r),
                         lit(look->color.g, view.ambient.g, sun.color.g, look->emissive.g),
                         lit(look->color.b, view.ambient.b, sun.color.b, look->emissive.b), 1.0f},
                        std::max(view.fogDensity, 1.5f / std::max(look->clarity, 0.05f)));
    }
}

void FluidScene::draw2D(World& world, const FluidSystem& fluids, Renderer2D& renderer,
                        float alpha) {
    std::vector<Vertex2D> vertices;
    const auto submit = [&](const LiquidSurface& look) {
        if (m_mesh.indices.empty()) {
            return;
        }
        // Colors of liquids are linear light, and those of 2D what the screen shows.
        const auto shown = [&](float color, float glow) {
            return std::pow(std::clamp(color + glow * look.emissiveStrength, 0.0f, 1.0f),
                            1.0f / 2.2f);
        };
        const Color deep{shown(look.color.r, look.emissive.r), shown(look.color.g, look.emissive.g),
                         shown(look.color.b, look.emissive.b),
                         0.6f + 0.4f / (1.0f + std::max(look.clarity, 0.0f))};
        vertices.clear();
        vertices.reserve(m_mesh.positions.size());
        for (std::size_t i = 0; i < m_mesh.positions.size(); ++i) {
            const Vec3 p = m_mesh.positions[i];
            const float edge = 1.0f - m_mesh.normals[i].z;
            const float fast =
                look.foam * std::clamp((length(m_mesh.flows[i]) - 2.0f) / 6.0f, 0.0f, 1.0f);
            const float white = std::min(0.35f * edge + 0.5f * fast, 0.8f);
            const Color color{lerp(deep.r, 1.0f, white), lerp(deep.g, 1.0f, white),
                              lerp(deep.b, 1.0f, white), lerp(deep.a, 1.0f, 0.5f * white)};
            vertices.push_back({renderer.worldToScreen({p.x, p.y}), color, {}});
        }
        const std::vector<int> indices(m_mesh.indices.begin(), m_mesh.indices.end());
        renderer.drawScreenGeometry(nullptr, vertices, indices, {}, std::nullopt, look.layer);
    };
    for (const Entity e : world.query<Fluid>()) {
        const LiquidSurface* look = lookOf(world, e);
        const ParticleFluid* particles = fluids.particles(e);
        if (look != nullptr && particles != nullptr && particles->twoD()) {
            blend(*particles, alpha);
            buildFluidSurface(m_positions, particles->velocities(), particles->settings().spacing,
                              look->detail, true, m_mesh);
            submit(*look);
        }
    }
    for (const Entity e : world.query<Water>()) {
        const LiquidSurface* look = lookOf(world, e);
        const WaterBody* water = fluids.water(e);
        if (look != nullptr && water != nullptr && water->twoD) {
            buildWaterSection(*water, (alpha - 1.0f) * kStep, m_mesh);
            submit(*look);
        }
    }
}

} // namespace splitter
