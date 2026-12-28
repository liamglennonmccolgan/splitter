#include "splitter/render/FluidScene.hpp"

#include "render/FluidMeshData.hpp"
#include "splitter/core/Profiler.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/fluid/FluidSystem.hpp"
#include "splitter/fluid/WaterSurface.hpp"
#include "splitter/render/Mesh.hpp"

#include <algorithm>
#include <cmath>

namespace splitter {

namespace {

/// Seconds between simulation steps, for what lies between them.
constexpr float kStep = 1.0f / 60.0f;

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

const LiquidSurface* lookOf(World& world, Entity e) {
    const auto* look = world.get<LiquidSurface>(e);
    return look != nullptr && look->visible ? look : nullptr;
}

} // namespace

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
        const ProfileScope profile("Upload");
        if (m_mesh.indices.empty()) {
            built.mesh = {};
        } else {
            detail::toMeshData(m_mesh, built.spare);
            renderer.updateMesh(built.mesh, built.spare);
        }
    };
    const Frustum frustum = Frustum::fromMatrix(renderer.viewProjection());
    for (const Entity e : world.query<Fluid>()) {
        const LiquidSurface* look = lookOf(world, e);
        const ParticleFluid* particles = fluids.particles(e);
        if (look == nullptr || particles == nullptr || particles->twoD()) {
            continue;
        }
        blend(*particles, alpha);
        Built& built = m_built[e.toBits()];
        built.seen = true;
        if (look->clarity > 0.0f) { // else it casts a shadow, perhaps into view
            Aabb box;
            for (const Vec3 p : m_positions) {
                box.add(p);
            }
            const float around = 2.0f * particles->settings().spacing;
            box.min = box.min - Vec3{around, around, around};
            box.max = box.max + Vec3{around, around, around};
            if (m_positions.empty() || !frustum.intersects(box)) {
                continue;
            }
        }
        if (built.positions != m_positions || built.detail != look->detail) {
            {
                const ProfileScope profile("Particles to surface");
                buildFluidSurface(m_positions, particles->velocities(),
                                  particles->settings().spacing, look->detail, false, m_mesh);
            }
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
        // Running water changes every step. Do not build what nobody sees, unless it
        // could still cast a shadow into view.
        if (look->clarity > 0.0f && !frustum.intersects(waterSurfaceBounds(*water))) {
            built.seen = true;
            continue;
        }
        const bool fresh = !built.seen && !built.mesh.valid();
        built.seen = true;
        if (fresh || water->waveHeight > 0.0f || built.revision != water->grid.revision() ||
            built.corner != water->corner || built.axisX != water->axisX) {
            {
                const ProfileScope profile("Water to surface");
                buildWaterSurface(*water, (alpha - 1.0f) * kStep, m_mesh);
            }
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
