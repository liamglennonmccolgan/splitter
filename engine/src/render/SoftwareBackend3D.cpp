// The software backend for Renderer3D: triangles drawn with SDL_RenderGeometry.
//
// Transforms and lights every vertex on the CPU (per-vertex lighting, no
// shadows), clips against the near plane, sorts triangles back to front
// (painter's algorithm), and draws them. Slow and approximate, but it runs on
// any SDL renderer, including SDL's pure-software one, so a 3D game always
// shows its scene even without a GPU.
#include "render/Backend3D.hpp"
#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace splitter::detail {

namespace {

/// Above this many triangles per frame the rest are skipped.
constexpr std::size_t kMaxTriangles = 200000;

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

    void destroyMesh(std::uint32_t id) override { m_meshes.erase(id); }

    bool createTexture(std::uint32_t id, const ImageData& image) override {
        SDL_Texture* texture =
            SDL_CreateTexture(m_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC,
                              image.width, image.height);
        if (texture == nullptr) {
            return false;
        }
        SDL_UpdateTexture(texture, nullptr, image.rgba.data(), image.width * 4);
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

    [[nodiscard]] Vec2 outputSize() const override {
        // The viewport, which is the whole output unless Renderer2D narrowed it.
        SDL_Rect area{};
        if (SDL_GetRenderViewport(m_renderer, &area) && area.w > 0 && area.h > 0) {
            return {static_cast<float>(area.w), static_cast<float>(area.h)};
        }
        return {1280.0f, 720.0f};
    }

    void render(const Frame3D& frame) override {
        const Vec2 size = outputSize();
        const Color& clear = frame.view.clearColor;
        SDL_SetRenderDrawBlendMode(m_renderer, SDL_BLENDMODE_NONE);
        SDL_SetRenderDrawColorFloat(m_renderer, encode(clear.r), encode(clear.g), encode(clear.b),
                                    1.0f);
        SDL_RenderFillRect(m_renderer, nullptr);

        m_triangles.clear();
        const Mat4 viewProj = frame.view.projection * frame.view.view;
        for (const Batch3D& batch : frame.batches) {
            const auto mesh = m_meshes.find(batch.mesh);
            if (mesh == m_meshes.end()) {
                continue;
            }
            SDL_Texture* texture = nullptr;
            if (const auto t = m_textures.find(batch.texture); t != m_textures.end()) {
                texture = t->second;
            }
            for (const Instance3D& instance : batch.instances) {
                addInstance(frame, viewProj, *mesh->second, instance, batch, texture, size);
            }
        }
        std::sort(m_triangles.begin(), m_triangles.end(),
                  [](const Triangle& a, const Triangle& b) { return a.depth > b.depth; });
        submit();
    }

private:
    SDL_FColor shade(const Frame3D& frame, Vec3 position, Vec3 normal, Color base,
                     const Batch3D& batch) const {
        Vec3 lit{base.r, base.g, base.b};
        if (!batch.unlit) {
            const Vec3 n = normalize(normal);
            const Color& a = frame.view.ambient;
            const float sky = 0.65f + 0.35f * n.y;
            Vec3 sum{a.r * sky, a.g * sky, a.b * sky};
            const SunLight& sun = frame.sun;
            const float ndl = std::max(0.0f, dot(n, -sun.direction));
            sum += Vec3{sun.color.r, sun.color.g, sun.color.b} * (ndl * sun.intensity);
            for (const PointLight3D& p : frame.pointLights) {
                const Vec3 toLight = p.position - position;
                const float d = length(toLight);
                if (d >= p.range || d <= 1e-4f) {
                    continue;
                }
                float falloff = 1.0f - d / p.range;
                falloff *= falloff;
                const float pndl = std::max(0.0f, dot(n, toLight / d));
                sum += Vec3{p.color.r, p.color.g, p.color.b} * (pndl * falloff * p.intensity);
            }
            lit = mul(lit, sum);
        }
        if (frame.view.fogDensity > 0.0f) {
            const float visibility =
                std::exp(-frame.view.fogDensity * distance(frame.view.eye, position));
            const Color& f = frame.view.fogColor;
            lit = lerp(Vec3{f.r, f.g, f.b}, lit, visibility);
        }
        return {encode(lit.x), encode(lit.y), encode(lit.z), base.a};
    }

    void addInstance(const Frame3D& frame, const Mat4& viewProj, const MeshData& mesh,
                     const Instance3D& instance, const Batch3D& batch, SDL_Texture* texture,
                     Vec2 size) {
        const Mat4 normalMatrix = transpose(inverse(instance.world));
        const ClipRegion3D* region =
            batch.clipRegion != 0 && batch.clipRegion <= frame.clipRegions.size()
                ? &frame.clipRegions[batch.clipRegion - 1]
                : nullptr;
        m_vertices.clear();
        // Lit where the lights see it (the copy that casts, for one seen
        // through a portal).
        const Mat4 lightFrom = region != nullptr ? region->lightFrom : Mat4::identity();
        for (const Vertex3D& v : mesh.vertices) {
            const Vec3 world = transformPoint(instance.world, v.position);
            const Vec3 normal = transformDirection(normalMatrix, v.normal);
            const SDL_FColor color =
                shade(frame, transformPoint(lightFrom, world),
                      transformDirection(lightFrom, normal), instance.color, batch);
            m_vertices.push_back(
                {viewProj * Vec4{world.x, world.y, world.z, 1.0f}, world, color, v.uv});
        }
        for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
            if (m_triangles.size() >= kMaxTriangles) {
                return;
            }
            const ClipVertex tri[3] = {m_vertices[mesh.indices[i]], m_vertices[mesh.indices[i + 1]],
                                       m_vertices[mesh.indices[i + 2]]};
            clipAndAdd(tri, region, batch.transparent, texture, size);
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

    /// Clips a triangle against the clip region's planes, its holes, and the
    /// near plane (clip z >= 0), and queues the pieces.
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
        if (region == nullptr || region->holes.empty()) {
            addPiece(m_poly, twoSided, texture, size);
            return;
        }
        // Cut each hole out: the part outside a convex hole is the part
        // outside its first plane, plus the part inside that and outside the
        // second, and so on. What is left inside every plane is dropped.
        std::vector<std::vector<ClipVertex>> pieces{m_poly};
        for (const auto& hole : region->holes) {
            std::vector<std::vector<ClipVertex>> kept;
            for (std::vector<ClipVertex>& piece : pieces) {
                for (const Plane& p : hole) {
                    std::vector<ClipVertex> outside = piece;
                    clipPolygon(outside, m_scratch,
                                [&](const ClipVertex& v) { return -p.distanceTo(v.world); });
                    if (outside.size() >= 3) {
                        kept.push_back(std::move(outside));
                    }
                    clipPolygon(piece, m_scratch,
                                [&](const ClipVertex& v) { return p.distanceTo(v.world); });
                    if (piece.size() < 3) {
                        break;
                    }
                }
            }
            pieces = std::move(kept);
        }
        for (std::vector<ClipVertex>& piece : pieces) {
            addPiece(piece, twoSided, texture, size);
        }
    }

    /// Clips a convex polygon against the near plane (clip z >= 0) and queues it.
    void addPiece(std::vector<ClipVertex>& poly, bool twoSided, SDL_Texture* texture, Vec2 size) {
        clipPolygon(poly, m_scratch, [](const ClipVertex& v) { return v.clip.z; });
        for (std::size_t i = 1; i + 1 < poly.size(); ++i) {
            addTriangle(poly[0], poly[i], poly[i + 1], twoSided, texture, size);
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
        // Sort by the farthest corner: large floor triangles then draw before the
        // objects standing on them, which an average depth often gets wrong.
        t.depth = std::max({a.clip.w, b.clip.w, c.clip.w});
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
        auto flush = [&] {
            if (!run.empty()) {
                SDL_RenderGeometry(m_renderer, current, run.data(), static_cast<int>(run.size()),
                                   nullptr, 0);
                run.clear();
            }
        };
        for (const Triangle& t : m_triangles) {
            if (t.texture != current) {
                flush();
                current = t.texture;
            }
            run.insert(run.end(), t.v, t.v + 3);
        }
        flush();
        SDL_SetRenderTextureAddressMode(m_renderer, SDL_TEXTURE_ADDRESS_AUTO,
                                        SDL_TEXTURE_ADDRESS_AUTO);
    }

    SDL_Renderer* m_renderer;
    std::unordered_map<std::uint32_t, std::shared_ptr<const MeshData>> m_meshes;
    std::unordered_map<std::uint32_t, SDL_Texture*> m_textures;
    std::vector<ClipVertex> m_vertices;
    std::vector<ClipVertex> m_poly;
    std::vector<ClipVertex> m_scratch;
    std::vector<Triangle> m_triangles;
};

} // namespace

std::unique_ptr<Backend3D> createSoftwareBackend(SDL_Renderer* renderer) {
    return std::make_unique<SoftwareBackend>(renderer);
}

} // namespace splitter::detail
