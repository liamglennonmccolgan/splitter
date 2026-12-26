// The software backend for Renderer3D: triangles drawn with SDL_RenderGeometry.
//
// Transforms and lights every vertex on the CPU (per-vertex lighting, no
// shadows), clips against the near plane, sorts triangles back to front
// (painter's algorithm), and draws them. Slow and approximate, but it runs on
// any SDL renderer, including SDL's pure-software one, so a 3D game always
// shows its scene even without a GPU.
#include "render/Backend3D.hpp"
#include "render/Tonemap.hpp"
#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace splitter::detail {

namespace {

/// Above this many triangles per frame the rest are skipped.
constexpr std::size_t kMaxTriangles = 200000;
/// Of those, at most this many are scattered copies (foliage). When there are
/// more, the smallest models (grass) are thinned out evenly.
constexpr std::size_t kMaxScatteredTriangles = 24000;

struct ClipVertex {
    Vec4 clip;
    Vec3 world;
    SDL_FColor color;
    Vec2 uv;
};

struct Triangle {
    SDL_Vertex v[3];
    float depth;
    SDL_Texture* texture;
    bool additive = false; ///< particles that add light
    int layer = 0;         ///< of terrain: higher ones go over lower ones
};

float encode(float linear) {
    return std::pow(clamp(linear, 0.0f, 1.0f), 1.0f / 2.2f);
}

class SoftwareBackend final : public Backend3D {
public:
    explicit SoftwareBackend(SDL_Renderer* renderer) : m_renderer(renderer) {}

    ~SoftwareBackend() override {
        for (auto& [id, texture] : m_textures) {
            SDL_DestroyTexture(texture);
        }
    }

    [[nodiscard]] std::string name() const override { return "software"; }

    bool createMesh(std::uint32_t id, std::shared_ptr<const MeshData> data) override {
        m_meshes[id] = std::move(data);
        return true;
    }

    bool updateMesh(std::uint32_t id, std::shared_ptr<const MeshData> data) override {
        return createMesh(id, std::move(data));
    }

    void destroyMesh(std::uint32_t id) override { m_meshes.erase(id); }

    [[nodiscard]] bool supports(TextureFormat format) const override {
        return format == TextureFormat::Rgba8;
    }

    bool createTexture(std::uint32_t id, const TextureData& data) override {
        SDL_Texture* texture = SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_ABGR8888,
                                                 SDL_TEXTUREACCESS_STATIC, data.width, data.height);
        if (texture == nullptr) {
            return false;
        }
        SDL_UpdateTexture(texture, nullptr, data.levels.front().data(), data.width * 4);
        SDL_SetTextureScaleMode(texture, SDL_SCALEMODE_LINEAR);
        m_textures[id] = texture;
        return true;
    }

    void destroyTexture(std::uint32_t id) override {
        if (const auto it = m_textures.find(id); it != m_textures.end()) {
            SDL_DestroyTexture(it->second);
            m_textures.erase(it);
        }
    }

    bool createEnvironment(std::uint32_t id, std::shared_ptr<const EnvironmentData> data) override {
        m_environments[id] = std::move(data);
        return true;
    }

    void destroyEnvironment(std::uint32_t id) override { m_environments.erase(id); }

    bool createInstances(std::uint32_t, std::shared_ptr<const std::vector<Instance3D>>) override {
        return true; // frames carry the copies with them
    }

    void destroyInstances(std::uint32_t) override {}

    [[nodiscard]] Vec2 outputSize() const override {
        // The viewport, which is the whole output unless Renderer2D narrowed it.
        SDL_Rect area{};
        if (SDL_GetRenderViewport(m_renderer, &area) && area.w > 0 && area.h > 0) {
            return {static_cast<float>(area.w), static_cast<float>(area.h)};
        }
        return {1280.0f, 720.0f};
    }

    void render(const Frame3D& frame, GpuTimer* /*timer*/) override {
        const Vec2 size = outputSize();
        m_environment = nullptr;
        if (const auto e = m_environments.find(frame.view.environment);
            e != m_environments.end() && !e->second->levels.empty()) {
            m_environment = e->second.get();
        }
        Color clear = frame.view.clearColor;
        if (m_environment != nullptr && frame.view.showSky) {
            // No sky is drawn here: fill with the sky's average color ahead of the camera.
            const Vec3 forward{-frame.view.view.at(2, 0), 0.0f, -frame.view.view.at(2, 2)};
            const Vec3 sky = detail::tonemap(
                sampleEnvironment(*m_environment, forward + Vec3{0.0f, 0.3f, 0.0f},
                                  static_cast<float>(m_environment->levels.size())) *
                    frame.view.environmentIntensity,
                frame.view.post);
            clear = {encode(sky.x), encode(sky.y), encode(sky.z), 1.0f};
        } else {
            // The clear color is a display color: it skips exposure and tone mapping.
            clear = {encode(clear.r), encode(clear.g), encode(clear.b), 1.0f};
        }
        SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColorFloat(m_renderer, clear.r, clear.g, clear.b, 1.0f);
        SDL_RenderFillRect(m_renderer, nullptr);

        m_triangles.clear();
        m_forward = {-frame.view.view.at(2, 0), -frame.view.view.at(2, 1),
                     -frame.view.view.at(2, 2)};
        const Mat4 viewProj = frame.view.projection * frame.view.view;
        const bool hasTerrain = std::ranges::any_of(
            frame.batches, [](const Batch3D& batch) { return batch.surface.groundLayer >= 0; });
        for (const Batch3D& batch : frame.batches) {
            const auto mesh = m_meshes.find(batch.mesh);
            if (mesh == m_meshes.end()) {
                continue;
            }
            SDL_Texture* texture = nullptr;
            if (const auto t = m_textures.find(batch.surface.texture); t != m_textures.end()) {
                texture = t->second;
            }
            m_layer = std::max(batch.surface.groundLayer, 0);
            m_terrain = hasTerrain && batch.surface.groundLayer < 0;
            for (std::size_t i = 0; i < batch.instances.size(); ++i) {
                addInstance(frame, viewProj, *mesh->second, batch.instances[i], batch,
                            batch.palettes.empty() ? -1 : batch.palettes[i], texture, size);
            }
        }
        m_layer = 0;
        m_terrain = false; // the rest is in small pieces
        addScattered(frame, viewProj, size);
        addParticles(frame, viewProj, size);
        // Sorted by reference: triangles are much larger than what decides their order.
        m_order.clear();
        for (std::size_t i = 0; i < m_triangles.size(); ++i) {
            m_order.push_back({m_triangles[i].depth, m_triangles[i].layer, i});
        }
        std::sort(m_order.begin(), m_order.end(), [](const Order& a, const Order& b) {
            if (a.depth != b.depth) {
                return a.depth > b.depth;
            }
            return a.layer != b.layer ? a.layer < b.layer : a.index < b.index;
        });
        submit();
    }

private:
    // The GPU shader's physically based model, per vertex and without maps.
    static float specularLobe(float ndh, float ndl, float ndv, float roughness) {
        const float a = roughness * roughness;
        const float a2 = a * a;
        const float d = ndh * ndh * (a2 - 1.0f) + 1.0f;
        const float gv = ndl * std::sqrt(ndv * ndv * (1.0f - a2) + a2);
        const float gl = ndv * std::sqrt(ndl * ndl * (1.0f - a2) + a2);
        return a2 / (d * d) * 0.5f / std::max(gv + gl, 1e-5f); // times pi, as on the GPU
    }

    static Vec3 environmentBrdf(Vec3 f0, float roughness, float ndv) {
        const float rx = -roughness + 1.0f;
        const float ry = -0.0275f * roughness + 0.0425f;
        const float rz = -0.572f * roughness + 1.04f;
        const float rw = 0.022f * roughness - 0.04f;
        const float a004 = std::min(rx * rx, std::exp2(-9.28f * ndv)) * rx + ry;
        const float a = -1.04f * a004 + rz;
        const float b = 1.04f * a004 + rw;
        return f0 * a + Vec3{b, b, b};
    }

public:
    /// How much of a spot light's cone reaches along `toLight` (1 for point lights).
    static float spotFactor(const LocalLight3D& light, Vec3 toLight) {
        if (!light.spot()) {
            return 1.0f;
        }
        const float cosAngle = dot(-toLight, light.direction);
        const float cosOuter = std::cos(degreesToRadians(light.outerAngle));
        const float cosInner = std::cos(degreesToRadians(light.innerAngle));
        if (cosInner - cosOuter <= 1e-5f) {
            return cosAngle >= cosOuter ? 1.0f : 0.0f;
        }
        const float t = std::clamp((cosAngle - cosOuter) / (cosInner - cosOuter), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    }

private:
    SDL_FColor shade(const Frame3D& frame, Vec3 position, Vec3 normal, Color base,
                     const Batch3D& batch) const {
        const Surface3D& surface = batch.surface;
        const Vec3 albedo{base.r, base.g, base.b};
        Vec3 lit = albedo;
        if (!surface.unlit) {
            const Vec3 n = normalize(normal);
            const Vec3 v = normalize(frame.view.eye - position);
            const float metallic = std::clamp(surface.pbr.metallic, 0.0f, 1.0f);
            const float roughness = std::clamp(surface.pbr.roughness, 0.045f, 1.0f);
            const float r0 = 0.16f * surface.specular * surface.specular;
            const Vec3 f0 = lerp(Vec3{r0, r0, r0}, albedo, metallic);
            const Vec3 diffuse = albedo * (1.0f - metallic);
            const float ndv = std::max(dot(n, v), 1e-4f);
            const Color& a = frame.view.ambient;
            const Vec3 r = n * (2.0f * dot(n, v)) - v;
            Vec3 ambient;
            Vec3 env;
            if (m_environment != nullptr) {
                const float k = frame.view.environmentIntensity;
                ambient = irradianceAt(m_environment->irradiance, n) * k;
                const float top = static_cast<float>(m_environment->levels.size() - 1);
                env = sampleEnvironment(*m_environment, r, roughness * top) * k;
            } else {
                auto hemisphere = [&](Vec3 d) {
                    const float sky = 0.65f + 0.35f * d.y;
                    return Vec3{a.r * sky, a.g * sky, a.b * sky};
                };
                const Color& c = frame.view.clearColor;
                const Vec3 sky =
                    max(Vec3{std::pow(c.r, 2.2f), std::pow(c.g, 2.2f), std::pow(c.b, 2.2f)},
                        Vec3{a.r, a.g, a.b});
                const float up = std::clamp((r.y + 0.15f) / 0.4f, 0.0f, 1.0f);
                const Vec3 mirror =
                    lerp(Vec3{a.r, a.g, a.b} * 0.5f, sky, up * up * (3.0f - 2.0f * up));
                ambient = hemisphere(n);
                env = lerp(mirror, hemisphere(r), roughness * roughness);
            }
            lit = mul(diffuse, ambient) + mul(environmentBrdf(f0, roughness, ndv), env);
            auto light = [&](Vec3 l, Vec3 radiance) {
                const float ndl = dot(n, l);
                if (ndl <= 0.0f) {
                    return;
                }
                const Vec3 h = normalize(l + v);
                const float vdh = std::max(dot(v, h), 0.0f);
                const float k = std::pow(1.0f - vdh, 5.0f);
                const Vec3 f = f0 + (Vec3{1.0f, 1.0f, 1.0f} - f0) * k;
                const Vec3 spec = f * specularLobe(std::max(dot(n, h), 0.0f), ndl, ndv, roughness);
                lit += mul(mul(Vec3{1.0f, 1.0f, 1.0f} - f, diffuse) + spec, radiance) * ndl;
            };
            const SunLight& sun = frame.sun;
            light(-sun.direction, Vec3{sun.color.r, sun.color.g, sun.color.b} * sun.intensity);
            for (const LocalLight3D& p : frame.lights) {
                const Vec3 toLight = p.position - position;
                const float d = length(toLight);
                if (d >= p.range || d <= 1e-4f) {
                    continue;
                }
                float falloff = 1.0f - d / p.range;
                falloff *= falloff;
                falloff *= spotFactor(p, toLight / d);
                light(toLight / d, Vec3{p.color.r, p.color.g, p.color.b} * (falloff * p.intensity));
            }
        }
        lit += surface.pbr.emissive;
        if (frame.view.fogDensity > 0.0f) {
            const float visibility =
                std::exp(-frame.view.fogDensity * distance(frame.view.eye, position));
            const Color& f = frame.view.fogColor;
            lit = lerp(Vec3{f.r, f.g, f.b}, lit, visibility);
        }
        lit = detail::tonemap(lit, frame.view.post);
        return {encode(lit.x), encode(lit.y), encode(lit.z), base.a};
    }

    void addInstance(const Frame3D& frame, const Mat4& viewProj, const MeshData& mesh,
                     const Instance3D& instance, const Batch3D& batch, int pose,
                     SDL_Texture* texture, Vec2 size) {
        const Mat4 normalMatrix = transpose(inverse(instance.world));
        const ClipRegion3D* region =
            batch.clipRegion != 0 && batch.clipRegion <= frame.clipRegions.size()
                ? &frame.clipRegions[batch.clipRegion - 1]
                : nullptr;
        // Skinned meshes are skinned here on the CPU: blend each vertex's joints.
        const std::vector<Mat4>* palette = nullptr;
        if (pose >= 0 && mesh.skin.size() == mesh.vertices.size()) {
            palette = &frame.palettes[static_cast<std::size_t>(pose)];
        }
        // Morph targets move the vertices before their joints do.
        std::vector<std::pair<const MorphTarget*, float>> morphs;
        if (pose >= 0 && static_cast<std::size_t>(pose) < frame.morphs.size()) {
            const auto& weights = frame.morphs[static_cast<std::size_t>(pose)];
            for (std::size_t t = 0; t < weights.size() && t < mesh.morphs.size(); ++t) {
                if (weights[t] != 0.0f) {
                    morphs.emplace_back(&mesh.morphs[t], weights[t]);
                }
            }
        }
        const bool ground = batch.surface.groundLayer >= 0;
        m_vertices.clear();
        for (std::size_t vi = 0; vi < mesh.vertices.size(); ++vi) {
            const Vertex3D& v = mesh.vertices[vi];
            Vec3 position = v.position;
            Vec3 localNormal = v.normal;
            for (const auto& [target, weight] : morphs) {
                position += target->positions[vi] * weight;
                if (!target->normals.empty()) {
                    localNormal += target->normals[vi] * weight;
                }
            }
            if (palette != nullptr) {
                const SkinWeights& w = mesh.skin[vi];
                Vec3 p;
                Vec3 n;
                for (std::size_t k = 0; k < 4; ++k) {
                    if (w.weights[k] > 0.0f && w.joints[k] < palette->size()) {
                        const Mat4& joint = (*palette)[w.joints[k]];
                        p += transformPoint(joint, position) * w.weights[k];
                        n += transformDirection(joint, localNormal) * w.weights[k];
                    }
                }
                position = p;
                localNormal = n;
            }
            const Vec3 world = transformPoint(instance.world, position);
            const Vec3 normal = transformDirection(normalMatrix, localNormal);
            // Terrain is textured from above, and its texture coordinate is its opacity.
            const Vec2 uv = ground ? Vec2{v.position.x, v.position.z} : v.uv;
            Color color = instance.color;
            color.a *= ground ? v.uv.x : 1.0f;
            if (batch.liquid()) {
                color.a = 0.5f + 0.5f / (1.0f + batch.surface.liquid->clarity);
            }
            m_vertices.push_back(
                {viewProj * Vec4{world.x, world.y, world.z, 1.0f}, world,
                 shade(frame, world, normal, color, batch),
                 Vec2{uv.x * batch.surface.uvScale.x, uv.y * batch.surface.uvScale.y}});
        }
        const bool sides = ground && batch.surface.groundSides && texture != nullptr;
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            if (m_triangles.size() >= kMaxTriangles) {
                return;
            }
            ClipVertex tri[3] = {m_vertices[mesh.indices[i]], m_vertices[mesh.indices[i + 1]],
                                 m_vertices[mesh.indices[i + 2]]};
            if (batch.surface.groundLayer > 0 &&
                tri[0].color.a + tri[1].color.a + tri[2].color.a <= 0.0f) {
                continue; // this layer is not here
            }
            if (sides) {
                layFromSide(mesh, &mesh.indices[i], instance.world, batch.surface.uvScale, tri);
            }
            clipAndAdd(tri, region,
                       batch.transparent || batch.liquid() || batch.surface.pbr.twoSided, texture,
                       size);
        }
    }

    /// Terrain textures come from above, or for a steep triangle from the side it
    /// faces most. The GPU backend blends the three.
    static void layFromSide(const MeshData& mesh, const std::uint32_t* indices, const Mat4& world,
                            Vec2 uvScale, ClipVertex (&tri)[3]) {
        const Vec3 up{world.at(0, 1), world.at(1, 1), world.at(2, 1)};
        const Vec3 along{world.at(0, 0), world.at(1, 0), world.at(2, 0)};
        const float tall = length(up) / std::max(length(along), 1e-6f);
        Vec3 p[3];
        for (int k = 0; k < 3; ++k) {
            p[k] = mesh.vertices[indices[k]].position;
            p[k].y *= tall;
        }
        const Vec3 n = cross(p[1] - p[0], p[2] - p[0]);
        const float x = std::abs(n.x);
        const float z = std::abs(n.z);
        if (std::abs(n.y) >= std::max(x, z)) {
            return;
        }
        for (int k = 0; k < 3; ++k) {
            tri[k].uv = {(x > z ? p[k].z : p[k].x) * uvScale.x, -p[k].y * uvScale.y};
        }
    }

    /// The scene's light on a particle, as in particle_scene.frag but without
    /// shadows and for all of it at once.
    [[nodiscard]] Vec3 lightOnParticle(const Frame3D& frame, Vec3 position) const {
        const Vec3 n = normalize(frame.view.eye - position);
        const auto wrapped = [](float ndl) { return std::max(ndl + 0.5f, 0.0f) / 2.25f; };
        const Color& a = frame.view.ambient;
        Vec3 light = m_environment != nullptr ? irradianceAt(m_environment->irradiance, n) *
                                                    frame.view.environmentIntensity
                                              : Vec3{a.r, a.g, a.b} * (0.65f + 0.35f * n.y);
        const SunLight& sun = frame.sun;
        light += Vec3{sun.color.r, sun.color.g, sun.color.b} *
                 (sun.intensity * wrapped(-dot(n, sun.direction)));
        for (const LocalLight3D& p : frame.lights) {
            const Vec3 toLight = p.position - position;
            const float d = length(toLight);
            if (d >= p.range || d <= 1e-4f) {
                continue;
            }
            const float fade = 1.0f - d / p.range;
            light += Vec3{p.color.r, p.color.g, p.color.b} *
                     (p.intensity * fade * fade * spotFactor(p, toLight / d) *
                      wrapped(dot(n, toLight / d)));
        }
        return light;
    }

    /// Scattered copies, without wind, and each lit as one piece facing up.
    void addScattered(const Frame3D& frame, const Mat4& viewProj, Vec2 size) {
        struct Copy {
            const Instance3D* instance;
            const Batch3D* batch;
            Mat4 model;
        };
        // By mesh, in sight and near enough only.
        std::unordered_map<std::uint32_t, std::vector<Copy>> byMesh;
        for (const Batch3D& batch : frame.batches) {
            const auto mesh = m_meshes.find(batch.mesh);
            if (batch.scatter < 0 || mesh == m_meshes.end()) {
                continue;
            }
            const ScatterDraw3D& draw = frame.scatters[static_cast<std::size_t>(batch.scatter)];
            for (const Instance3D& copy : *draw.copies) {
                const Mat4 model = draw.look.root * copy.world;
                const Vec3 origin = transformPoint(model, {});
                const Vec4 clip = viewProj * Vec4{origin.x, origin.y, origin.z, 1.0f};
                const float edge = std::abs(clip.w) * 1.3f;
                if (std::abs(clip.x) > edge || std::abs(clip.y) > edge ||
                    (draw.look.fadeEnd > 0.0f &&
                     distance(origin, frame.view.eye) >= draw.look.fadeEnd)) {
                    continue;
                }
                byMesh[batch.mesh].push_back({&copy, &batch, model});
            }
        }
        std::vector<std::uint32_t> order;
        for (const auto& [mesh, copies] : byMesh) {
            order.push_back(mesh);
        }
        const auto sizeOf = [&](std::uint32_t mesh) {
            const Aabb& box = m_meshes.at(mesh)->bounds;
            return length(box.max - box.min);
        };
        std::sort(order.begin(), order.end(), [&](std::uint32_t a, std::uint32_t b) {
            return sizeOf(a) != sizeOf(b) ? sizeOf(a) > sizeOf(b) : a < b;
        });
        std::size_t left = std::min(kMaxScatteredTriangles,
                                    kMaxTriangles - std::min(m_triangles.size(), kMaxTriangles));
        for (const std::uint32_t id : order) {
            const MeshData& mesh = *m_meshes.at(id);
            const std::vector<Copy>& copies = byMesh.at(id);
            const std::size_t each = std::max<std::size_t>(mesh.triangleCount(), 1);
            const std::size_t count = std::min(copies.size(), left / each);
            for (std::size_t n = 0; n < count; ++n) {
                addCopy(frame, viewProj, size, mesh, copies[n * copies.size() / count]);
            }
            left -= count * each;
        }
    }

    template <typename Copy>
    void addCopy(const Frame3D& frame, const Mat4& viewProj, Vec2 size, const MeshData& mesh,
                 const Copy& copy) {
        const Batch3D& batch = *copy.batch;
        const Color& tint = frame.scatters[static_cast<std::size_t>(batch.scatter)].tint;
        const Color& own = copy.instance->color;
        const Color base{own.r * tint.r, own.g * tint.g, own.b * tint.b, own.a * tint.a};
        SDL_Texture* texture = nullptr;
        if (const auto t = m_textures.find(batch.surface.texture); t != m_textures.end()) {
            texture = t->second;
        }
        const SDL_FColor color = shade(frame, transformPoint(copy.model, {}), kUp, base, batch);
        m_vertices.clear();
        for (const Vertex3D& v : mesh.vertices) {
            const Vec3 world = transformPoint(copy.model, v.position);
            m_vertices.push_back(
                {viewProj * Vec4{world.x, world.y, world.z, 1.0f}, world, color,
                 Vec2{v.uv.x * batch.surface.uvScale.x, v.uv.y * batch.surface.uvScale.y}});
        }
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            const ClipVertex tri[3] = {m_vertices[mesh.indices[i]], m_vertices[mesh.indices[i + 1]],
                                       m_vertices[mesh.indices[i + 2]]};
            clipAndAdd(tri, nullptr, batch.surface.pbr.twoSided, texture, size);
        }
    }

    /// Particles become two triangles each, sorted with the scene's triangles.
    void addParticles(const Frame3D& frame, const Mat4& viewProj, Vec2 size) {
        const View3D& view = frame.view;
        const Vec3 right{view.view.at(0, 0), view.view.at(0, 1), view.view.at(0, 2)};
        const Vec3 up{view.view.at(1, 0), view.view.at(1, 1), view.view.at(1, 2)};
        const Color& fog = view.fogColor;
        for (const ParticleBatch3D& batch : frame.particles) {
            SDL_Texture* texture = nullptr;
            if (const auto t = m_textures.find(batch.texture); t != m_textures.end()) {
                texture = t->second;
            }
            for (const ParticleInstance& p : batch.particles) {
                if (m_triangles.size() + 2 > kMaxTriangles) {
                    return;
                }
                Vec3 lit = Vec3{p.color.r, p.color.g, p.color.b} * batch.emissive;
                if (batch.lighting > 0.0f) {
                    lit = lerp(lit, mul(lit, lightOnParticle(frame, p.position)), batch.lighting);
                }
                float alpha = p.color.a;
                if (view.fogDensity > 0.0f) {
                    const float visibility =
                        std::exp(-view.fogDensity * length(view.eye - p.position));
                    lit = batch.additive ? lit * visibility
                                         : lerp(Vec3{fog.r, fog.g, fog.b}, lit, visibility);
                }
                lit = detail::tonemap(lit, view.post);
                const SDL_FColor color{encode(lit.x), encode(lit.y), encode(lit.z), alpha};
                Vec3 axisX;
                Vec3 axisY;
                const float half = p.size * 0.5f;
                const float stretch = length(p.stretch);
                if (stretch > 1e-4f) {
                    const Vec3 along = p.stretch / stretch;
                    Vec3 side = cross(along, view.eye - p.position);
                    const float sideLength = length(side);
                    side = sideLength > 1e-5f ? side / sideLength : right;
                    axisX = side * half;
                    axisY = along * (stretch * 0.5f);
                } else {
                    const float c = std::cos(p.rotation);
                    const float s = std::sin(p.rotation);
                    axisX = (right * c + up * s) * half;
                    axisY = (up * c - right * s) * half;
                }
                const Vec2 corners[4] = {
                    {-1.0f, -1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f}, {-1.0f, 1.0f}};
                ClipVertex quad[4];
                for (int i = 0; i < 4; ++i) {
                    const Vec2 k = corners[i];
                    const Vec3 world = p.position + axisX * k.x + axisY * k.y;
                    quad[i] = {viewProj * Vec4{world.x, world.y, world.z, 1.0f}, world, color,
                               Vec2{p.frame.x + (k.x * 0.5f + 0.5f) * p.frame.z,
                                    p.frame.y + (0.5f - k.y * 0.5f) * p.frame.w}};
                }
                const std::size_t before = m_triangles.size();
                const ClipVertex first[3] = {quad[0], quad[1], quad[2]};
                const ClipVertex second[3] = {quad[0], quad[2], quad[3]};
                clipAndAdd(first, nullptr, true, texture, size);
                clipAndAdd(second, nullptr, true, texture, size);
                for (std::size_t i = before; i < m_triangles.size(); ++i) {
                    m_triangles[i].additive = batch.additive;
                }
            }
        }
    }

    static ClipVertex between(const ClipVertex& a, const ClipVertex& b, float t) {
        ClipVertex c;
        c.clip = {lerp(a.clip.x, b.clip.x, t), lerp(a.clip.y, b.clip.y, t),
                  lerp(a.clip.z, b.clip.z, t), lerp(a.clip.w, b.clip.w, t)};
        c.world = a.world + (b.world - a.world) * t;
        c.color = {lerp(a.color.r, b.color.r, t), lerp(a.color.g, b.color.g, t),
                   lerp(a.color.b, b.color.b, t), lerp(a.color.a, b.color.a, t)};
        c.uv = lerp(a.uv, b.uv, t);
        return c;
    }

    /// Keeps the part of polygon `in` where `distance` is >= 0 (one
    /// Sutherland-Hodgman step).
    template <typename Distance>
    static void clipPolygon(std::vector<ClipVertex>& in, std::vector<ClipVertex>& out,
                            Distance distance) {
        out.clear();
        for (std::size_t i = 0; i < in.size(); ++i) {
            const ClipVertex& a = in[i];
            const ClipVertex& b = in[(i + 1) % in.size()];
            const float da = distance(a);
            const float db = distance(b);
            if (da >= 0.0f) {
                out.push_back(a);
            }
            if ((da >= 0.0f) != (db >= 0.0f)) {
                out.push_back(between(a, b, da / (da - db)));
            }
        }
        std::swap(in, out);
    }

    /// Clips a triangle against the clip region's planes and the near plane
    /// (clip z >= 0), and queues the pieces.
    void clipAndAdd(const ClipVertex (&tri)[3], const ClipRegion3D* region, bool twoSided,
                    SDL_Texture* texture, Vec2 size) {
        m_poly.assign(std::begin(tri), std::end(tri));
        if (region != nullptr) {
            for (const Plane& p : region->planes) {
                clipPolygon(m_poly, m_scratch,
                            [&](const ClipVertex& v) { return p.distanceTo(v.world); });
                if (m_poly.size() < 3) {
                    return;
                }
            }
        }
        clipPolygon(m_poly, m_scratch, [](const ClipVertex& v) { return v.clip.z; });
        for (std::size_t i = 1; i + 1 < m_poly.size(); ++i) {
            addPieces(m_poly[0], m_poly[i], m_poly[i + 1], twoSided, texture, size, 12);
        }
    }

    [[nodiscard]] float away(const ClipVertex& v) const { return dot(v.world, m_forward); }

    /// Cuts triangles that reach far into the picture, such as a long wall's,
    /// where they have to be sorted among a terrain's small ones.
    void addPieces(const ClipVertex& a, const ClipVertex& b, const ClipVertex& c, bool twoSided,
                   SDL_Texture* texture, Vec2 size, int cuts) {
        constexpr float kPiece = 1.0f; // meters
        const float ab = std::abs(away(a) - away(b));
        const float bc = std::abs(away(b) - away(c));
        const float ca = std::abs(away(c) - away(a));
        if (!m_terrain || cuts == 0 || std::max({ab, bc, ca}) <= kPiece) {
            addTriangle(a, b, c, twoSided, texture, size);
        } else if (ab >= bc && ab >= ca) {
            const ClipVertex m = between(a, b, 0.5f);
            addPieces(a, m, c, twoSided, texture, size, cuts - 1);
            addPieces(m, b, c, twoSided, texture, size, cuts - 1);
        } else if (bc >= ca) {
            const ClipVertex m = between(b, c, 0.5f);
            addPieces(a, b, m, twoSided, texture, size, cuts - 1);
            addPieces(a, m, c, twoSided, texture, size, cuts - 1);
        } else {
            const ClipVertex m = between(c, a, 0.5f);
            addPieces(a, b, m, twoSided, texture, size, cuts - 1);
            addPieces(m, b, c, twoSided, texture, size, cuts - 1);
        }
    }

    void addTriangle(const ClipVertex& a, const ClipVertex& b, const ClipVertex& c, bool twoSided,
                     SDL_Texture* texture, Vec2 size) {
        const ClipVertex* in[3] = {&a, &b, &c};
        Vec2 ndc[3];
        for (int i = 0; i < 3; ++i) {
            const float w = std::max(in[i]->clip.w, 1e-6f);
            ndc[i] = {in[i]->clip.x / w, in[i]->clip.y / w};
        }
        const float area = (ndc[1].x - ndc[0].x) * (ndc[2].y - ndc[0].y) -
                           (ndc[2].x - ndc[0].x) * (ndc[1].y - ndc[0].y);
        if (!twoSided && area <= 0.0f) {
            return; // back-facing (front faces wind counter-clockwise)
        }
        Triangle t;
        t.texture = texture;
        t.layer = m_layer;
        // Sort by the farthest corner: large floor triangles then draw before the
        // objects standing on them, which an average depth often gets wrong.
        // Measured along the view, which clip.w is only in perspective.
        t.depth = std::max({away(a), away(b), away(c)});
        for (int i = 0; i < 3; ++i) {
            t.v[i].position = {(ndc[i].x * 0.5f + 0.5f) * size.x,
                               (0.5f - ndc[i].y * 0.5f) * size.y};
            t.v[i].color = in[i]->color;
            t.v[i].tex_coord = {in[i]->uv.x, in[i]->uv.y};
        }
        m_triangles.push_back(t);
    }

    void submit() {
        SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderTextureAddressMode(m_renderer, SDL_TEXTURE_ADDRESS_WRAP,
                                        SDL_TEXTURE_ADDRESS_WRAP);
        std::vector<SDL_Vertex> run;
        SDL_Texture* current = nullptr;
        bool additive = false;
        auto flush = [&] {
            if (!run.empty()) {
                const SDL_BlendMode blend = additive ? SDL_BLENDMODE_ADD : SDL_BLENDMODE_BLEND;
                SDL_SetRenderDrawBlendMode(m_renderer, blend);
                if (current != nullptr) {
                    SDL_SetTextureBlendMode(current, blend);
                }
                SDL_RenderGeometry(m_renderer, current, run.data(), static_cast<int>(run.size()),
                                   nullptr, 0);
                if (current != nullptr && additive) {
                    SDL_SetTextureBlendMode(current, SDL_BLENDMODE_BLEND);
                }
                run.clear();
            }
        };
        for (const Order& next : m_order) {
            const Triangle& t = m_triangles[next.index];
            if (t.texture != current || t.additive != additive) {
                flush();
                current = t.texture;
                additive = t.additive;
            }
            run.insert(run.end(), t.v, t.v + 3);
        }
        flush();
        SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_BLEND);
        SDL_SetRenderTextureAddressMode(m_renderer, SDL_TEXTURE_ADDRESS_AUTO,
                                        SDL_TEXTURE_ADDRESS_AUTO);
    }

    SDL_Renderer* m_renderer;
    std::unordered_map<std::uint32_t, std::shared_ptr<const MeshData>> m_meshes;
    std::unordered_map<std::uint32_t, SDL_Texture*> m_textures;
    std::unordered_map<std::uint32_t, std::shared_ptr<const EnvironmentData>> m_environments;
    /// This frame's sky, or null.
    const EnvironmentData* m_environment = nullptr;
    std::vector<ClipVertex> m_vertices;
    std::vector<ClipVertex> m_poly;
    std::vector<ClipVertex> m_scratch;
    std::vector<Triangle> m_triangles;
    struct Order {
        float depth;
        int layer;
        std::size_t index;
    };
    std::vector<Order> m_order;
    /// The direction the camera looks.
    Vec3 m_forward;
    /// Terrain layer of the triangles being added.
    int m_layer = 0;
    /// Whether the triangles being added stand among terrain.
    bool m_terrain = false;
};

} // namespace

std::unique_ptr<Backend3D> createSoftwareBackend(SDL_Renderer* renderer) {
    return std::make_unique<SoftwareBackend>(renderer);
}

} // namespace splitter::detail
