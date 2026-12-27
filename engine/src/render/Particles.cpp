#include "splitter/render/Particles.hpp"

#include "splitter/assets/AssetCache.hpp"
#include "splitter/assets/AssetManager.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/render/RenderSystem3D.hpp"
#include "splitter/render/Renderer2D.hpp"
#include "splitter/render/Texture.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>

namespace splitter {

void registerParticleComponents(ComponentRegistry& registry) {
    registry.add<ParticleEmitter>("ParticleEmitter")
        .field("effect", &ParticleEmitter::effect)
        .field("playing", &ParticleEmitter::playing)
        .field("rateScale", &ParticleEmitter::rateScale)
        .field("layer", &ParticleEmitter::layer)
        .field("destroyWhenDone", &ParticleEmitter::destroyWhenDone);
}

std::vector<std::uint8_t> particleDotPixels(int size) {
    std::vector<std::uint8_t> rgba(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) *
                                   4);
    const float half = static_cast<float>(size) * 0.5f;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            const float dx = (static_cast<float>(x) + 0.5f - half) / half;
            const float dy = (static_cast<float>(y) + 0.5f - half) / half;
            const float d = std::sqrt(dx * dx + dy * dy);
            // Smooth falloff: solid in the middle, fading to nothing at the edge.
            const float t = std::clamp(1.0f - d, 0.0f, 1.0f);
            const float alpha = t * t * (3.0f - 2.0f * t);
            const std::size_t i = (static_cast<std::size_t>(y) * static_cast<std::size_t>(size) +
                                   static_cast<std::size_t>(x)) *
                                  4;
            rgba[i] = rgba[i + 1] = rgba[i + 2] = 255;
            rgba[i + 3] = static_cast<std::uint8_t>(std::lround(alpha * 255.0f));
        }
    }
    return rgba;
}

float evaluate(const ParticleCurve<float>& curve, float t, float fallback) {
    const auto& k = curve.keys;
    if (k.empty()) {
        return fallback;
    }
    if (t <= k.front().t) {
        return k.front().value;
    }
    for (std::size_t i = 1; i < k.size(); ++i) {
        if (t <= k[i].t) {
            const float span = k[i].t - k[i - 1].t;
            const float f = span > 0.0f ? (t - k[i - 1].t) / span : 1.0f;
            return lerp(k[i - 1].value, k[i].value, f);
        }
    }
    return k.back().value;
}

Color evaluate(const ParticleCurve<Color>& curve, float t) {
    const auto& k = curve.keys;
    if (k.empty()) {
        return {1.0f, 1.0f, 1.0f, 1.0f};
    }
    if (t <= k.front().t) {
        return k.front().value;
    }
    for (std::size_t i = 1; i < k.size(); ++i) {
        if (t <= k[i].t) {
            const float span = k[i].t - k[i - 1].t;
            const float f = span > 0.0f ? (t - k[i - 1].t) / span : 1.0f;
            const Color& a = k[i - 1].value;
            const Color& b = k[i].value;
            return {lerp(a.r, b.r, f), lerp(a.g, b.g, f), lerp(a.b, b.b, f), lerp(a.a, b.a, f)};
        }
    }
    return k.back().value;
}

float steadyParticleCount(const ParticleEffect& e, float rateScale) {
    const float lifetime = std::max({e.lifetime.min, e.lifetime.max, 0.001f});
    const float emitting = e.loop ? lifetime : std::min(lifetime, e.duration);
    float count = std::max(e.rate * rateScale, 0.0f) * emitting;
    for (const ParticleEffect::Burst& b : e.bursts) {
        const float cycle = e.loop ? std::min(e.duration, lifetime) : lifetime;
        const float fires = std::min(std::ceil(cycle / b.interval),
                                     b.cycles == 0 ? std::numeric_limits<float>::infinity()
                                                   : static_cast<float>(b.cycles));
        const float cycles = e.loop ? std::ceil(lifetime / e.duration) : 1.0f;
        count += static_cast<float>(b.count) * std::max(fires, 1.0f) * cycles;
    }
    return count;
}

// --- Simulation --------------------------------------------------------------------------

namespace {

struct Particle {
    Vec3 position;
    Vec3 velocity;
    float age = 0.0f;
    float lifetime = 1.0f;
    float size = 0.1f;
    float rotation = 0.0f;
    float spin = 0.0f;
    int frame = 0;
};

/// Keeps count of particles that only the GPU sees, from when they were born and
/// how long they may live.
class GpuCensus {
public:
    void add(std::uint32_t count, const ParticleRange& lifetime) {
        constexpr std::size_t kMaxGroups = 512;
        if (m_groups.size() >= kMaxGroups) {
            // Join neighbors, as if both were born with the later one.
            for (std::size_t i = 0; i + 1 < m_groups.size(); i += 2) {
                const Group& a = m_groups[i];
                Group b = m_groups[i + 1];
                b.count += a.count;
                b.shortest = std::min(a.shortest, b.shortest);
                b.longest = std::max(a.longest, b.longest);
                m_groups[i / 2] = b;
            }
            m_groups.resize(m_groups.size() / 2);
        }
        const float shortest = std::max(std::min(lifetime.min, lifetime.max), 0.001f);
        const float longest = std::max({lifetime.min, lifetime.max, 0.001f});
        m_groups.push_back({m_clock, count, shortest, longest});
    }

    void advance(float dt) {
        m_clock += static_cast<double>(dt);
        std::erase_if(m_groups, [this](const Group& g) { return age(g) >= g.longest + kSlack; });
    }

    /// The most that can be alive.
    [[nodiscard]] std::size_t most() const {
        std::size_t total = 0;
        for (const Group& g : m_groups) {
            total += g.count;
        }
        return total;
    }

    /// About how many are alive: lifetimes are spread evenly between two bounds.
    [[nodiscard]] std::size_t expected() const {
        double total = 0.0;
        for (const Group& g : m_groups) {
            const float left = g.longest - age(g);
            const float spread = g.longest - g.shortest;
            const float share = age(g) < g.shortest ? 1.0f
                                : spread > 0.0f     ? std::clamp(left / spread, 0.0f, 1.0f)
                                                    : 0.0f;
            total += static_cast<double>(g.count) * static_cast<double>(share);
        }
        return static_cast<std::size_t>(std::llround(total));
    }

private:
    /// The GPU adds up ages in floats, so it may disagree by this much.
    static constexpr float kSlack = 0.01f;
    struct Group {
        double born = 0.0;
        std::uint32_t count = 0;
        float shortest = 0.0f;
        float longest = 0.0f;
    };
    [[nodiscard]] float age(const Group& g) const { return static_cast<float>(m_clock - g.born); }

    double m_clock = 0.0;
    std::vector<Group> m_groups;
};

} // namespace

ParticleStorage::ParticleStorage(std::uint32_t capacity, std::uint32_t seed)
    : m_capacity(capacity), m_seed(seed) {
    static std::atomic<std::uint64_t> next{1};
    m_id = next++;
}

struct ParticleSystem::Run {
    std::string path;
    std::shared_ptr<const ParticleEffect> effect;
    std::vector<Particle> particles;
    float time = 0.0f; ///< since the emitter started playing
    float rateAccumulator = 0.0f;
    float distanceAccumulator = 0.0f;
    Mat4 transform;
    Vec3 lastPosition;
    bool hasLast = false;
    Vec3 emitterVelocity;
    bool twoD = false;
    bool playing = true;
    bool emitting = true; ///< false once the entity is gone
    bool destroyWhenDone = false;
    float rateScale = 1.0f;
    int layer = 0;
    std::uint32_t rng = 1;
    Entity entity;
    /// Fraction of the effect's particles emitted, below 1 when the CPU stands in
    /// for a GPU, and the part of a particle left over.
    float share = 1.0f;
    float shareAccumulator = 0.0f;

    /// On the GPU: `particles` stays empty, and `steps` collects what happens
    /// until the next frame is drawn.
    std::shared_ptr<const ParticleStorage> storage;
    GpuCensus census;
    std::vector<ParticleStep> steps;
    std::uint64_t stepCount = 0;
    std::uint32_t nextSerial = 0;

    [[nodiscard]] std::size_t count() const {
        return storage ? std::min<std::size_t>(census.expected(), storage->capacity())
                       : particles.size();
    }
    /// No particles are left (for the GPU: none can be).
    [[nodiscard]] bool empty() const {
        return storage ? census.most() == 0 && steps.empty() : particles.empty();
    }
    [[nodiscard]] std::uint32_t bound() const {
        return static_cast<std::uint32_t>(
            std::min<std::size_t>(census.most(), storage->capacity()));
    }

    void clear() {
        particles.clear();
        steps.clear();
        census = {};
        if (storage) {
            storage = std::make_shared<ParticleStorage>(storage->capacity(), storage->seed());
        }
    }

    /// Moves to the GPU (`capacity` above 0) or the CPU (0), keeping live
    /// particles only if nothing changes.
    void simulateOn(std::uint32_t capacity) {
        if (capacity == (storage ? storage->capacity() : 0u)) {
            return;
        }
        storage = capacity > 0 ? std::make_shared<ParticleStorage>(capacity, rng) : nullptr;
        clear();
    }

    void emitOnGpu(int count) {
        const std::size_t live = this->count();
        const std::size_t room = storage->capacity() - live;
        const auto n = static_cast<std::uint32_t>(std::min(static_cast<std::size_t>(count), room));
        if (n == 0) {
            return;
        }
        census.add(n, effect->lifetime);
        ParticleStep& step = addStep();
        step.spawn = n;
        step.firstSerial = nextSerial;
        step.bound = bound();
        step.transform = transform;
        step.velocity = emitterVelocity * effect->inheritVelocity;
        nextSerial += n;
    }

    void advanceOnGpu(float dt) {
        if (!empty()) {
            // The particles just born move too.
            ParticleStep& step =
                !steps.empty() && steps.back().dt == 0.0f ? steps.back() : addStep();
            step.dt = dt;
            step.bound = bound();
        }
        census.advance(dt);
    }

    /// Everything since the last call, for the renderer.
    ParticleSimulation takeSimulation() {
        ParticleSimulation out;
        out.storage = storage;
        out.effect = effect;
        out.transform = transform;
        out.twoD = twoD;
        out.expected = static_cast<std::uint32_t>(count());
        out.bound = bound();
        out.nextSerial = nextSerial;
        out.steps = std::move(steps);
        steps.clear();
        return out;
    }

    ParticleStep& addStep() {
        // Nothing has been drawn for a while (a minimized window): take fewer, larger steps.
        constexpr std::size_t kMaxSteps = 32;
        if (steps.size() >= kMaxSteps) {
            for (std::size_t i = 0; i + 1 < steps.size(); i += 2) {
                ParticleStep joined = steps[i].spawn > 0 ? steps[i] : steps[i + 1];
                joined.index = steps[i + 1].index;
                joined.dt = steps[i].dt + steps[i + 1].dt;
                joined.spawn = steps[i].spawn + steps[i + 1].spawn;
                joined.bound = std::max(steps[i].bound, steps[i + 1].bound);
                steps[i / 2] = joined;
            }
            steps.resize(steps.size() / 2);
        }
        steps.emplace_back();
        steps.back().index = ++stepCount;
        return steps.back();
    }

    float random() {
        // xorshift32: fast and good enough for visuals.
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return static_cast<float>(rng >> 8) / 16777216.0f;
    }
    float pick(const ParticleRange& r) { return lerp(r.min, r.max, random()); }

    Vec3 randomUnit() {
        const float z = random() * 2.0f - 1.0f;
        const float a = random() * 2.0f * kPi;
        const float s = std::sqrt(std::max(0.0f, 1.0f - z * z));
        return {s * std::cos(a), s * std::sin(a), z};
    }

    /// Whether the effect has stopped emitting for good (a finished one-shot).
    [[nodiscard]] bool finished() const {
        return !emitting || (effect && !effect->loop && time >= effect->duration);
    }

    void emit(int count) {
        if (!effect || count <= 0) {
            return;
        }
        if (share < 1.0f) {
            shareAccumulator += static_cast<float>(count) * share;
            count = static_cast<int>(shareAccumulator);
            shareAccumulator -= static_cast<float>(count);
        }
        if (storage) {
            emitOnGpu(count);
            return;
        }
        const ParticleEffect& e = *effect;
        const std::size_t limit = std::min(e.maxParticles, ParticleEffect::kMaxCpuParticles);
        for (int i = 0; i < count && particles.size() < limit; ++i) {
            Vec3 p;
            Vec3 d{0.0f, 1.0f, 0.0f};
            const float r = e.fromSurface ? e.radius : e.radius * std::cbrt(random());
            switch (e.shape) {
            case ParticleEffect::Shape::Point:
                d = randomUnit();
                break;
            case ParticleEffect::Shape::Sphere:
                d = randomUnit();
                p = d * r;
                break;
            case ParticleEffect::Shape::Hemisphere:
                d = randomUnit();
                d.y = std::abs(d.y);
                p = d * r;
                break;
            case ParticleEffect::Shape::Cone: {
                // Uniform over the cap of directions within `angle` of +Y.
                const float cosMax = std::cos(degreesToRadians(std::clamp(e.angle, 0.0f, 180.0f)));
                const float cosA = lerp(1.0f, cosMax, random());
                const float sinA = std::sqrt(std::max(0.0f, 1.0f - cosA * cosA));
                const float phi = random() * 2.0f * kPi;
                d = {sinA * std::cos(phi), cosA, sinA * std::sin(phi)};
                const float rr = e.fromSurface ? e.radius : e.radius * std::sqrt(random());
                p = Vec3{std::cos(phi), 0.0f, std::sin(phi)} * rr;
                break;
            }
            case ParticleEffect::Shape::Box: {
                p = {(random() - 0.5f) * e.boxSize.x, (random() - 0.5f) * e.boxSize.y,
                     (random() - 0.5f) * e.boxSize.z};
                if (e.fromSurface) {
                    // Push one axis out to a face.
                    const int axis = static_cast<int>(random() * 3.0f) % 3;
                    const float side = random() < 0.5f ? -0.5f : 0.5f;
                    (axis == 0   ? p.x
                     : axis == 1 ? p.y
                                 : p.z) = side * (axis == 0   ? e.boxSize.x
                                                  : axis == 1 ? e.boxSize.y
                                                              : e.boxSize.z);
                }
                d = {0.0f, 1.0f, 0.0f};
                break;
            }
            case ParticleEffect::Shape::Circle: {
                const float a = random() * 2.0f * kPi;
                const float rr = e.fromSurface ? e.radius : e.radius * std::sqrt(random());
                d = {std::cos(a), std::sin(a), 0.0f};
                p = d * rr;
                break;
            }
            case ParticleEffect::Shape::Line:
                p = {(random() - 0.5f) * e.radius * 2.0f, 0.0f, 0.0f};
                d = {0.0f, 1.0f, 0.0f};
                break;
            }
            if (e.randomDirection > 0.0f) {
                d = normalize(lerp(d, randomUnit(), e.randomDirection));
            }
            if (twoD) {
                p.z = 0.0f;
                d.z = 0.0f;
                d = lengthSquared(d) > 1e-8f ? normalize(d) : Vec3{0.0f, 1.0f, 0.0f};
            }
            Particle q;
            q.lifetime = std::max(pick(e.lifetime), 0.001f);
            q.size = std::max(pick(e.size), 0.0f);
            q.rotation = degreesToRadians(pick(e.rotation));
            q.spin = degreesToRadians(pick(e.spin));
            const int frames = e.columns * e.rows;
            q.frame = e.randomFrame
                          ? static_cast<int>(random() * static_cast<float>(frames)) % frames
                          : 0;
            const float speed = pick(e.speed);
            if (e.localSpace) {
                q.position = p;
                q.velocity = d * speed;
            } else {
                q.position = transformPoint(transform, p);
                q.velocity = normalizeOr(transformDirection(transform, d), d) * speed +
                             emitterVelocity * e.inheritVelocity;
            }
            if (twoD) {
                q.position.z = 0.0f;
                q.velocity.z = 0.0f;
            }
            particles.push_back(q);
        }
    }

    static Vec3 normalizeOr(Vec3 v, Vec3 fallback) {
        return lengthSquared(v) > 1e-12f ? normalize(v) : fallback;
    }

    /// Bursts firing in [from, to), in time since playing started.
    int burstsBetween(float from, float to) const {
        int count = 0;
        const ParticleEffect& e = *effect;
        const float cycle = e.duration;
        for (const ParticleEffect::Burst& b : e.bursts) {
            // Each loop cycle restarts the bursts; a non-looping effect has one cycle.
            const float firstCycle = e.loop ? std::floor(from / cycle) : 0.0f;
            const float lastCycle = e.loop ? std::floor(to / cycle) : 0.0f;
            for (float c = firstCycle; c <= lastCycle; c += 1.0f) {
                const float start = c * cycle + b.time;
                const int fires = b.cycles == 0 ? 1000000 : b.cycles;
                // Firing k happens at start + k * interval.
                const float kFrom = std::max(0.0f, std::ceil((from - start) / b.interval));
                for (float k = kFrom; k < static_cast<float>(fires); k += 1.0f) {
                    const float t = start + k * b.interval;
                    if (t >= to || (e.loop && t >= (c + 1.0f) * cycle)) {
                        break;
                    }
                    if (t >= from) {
                        count += b.count;
                    }
                }
            }
        }
        return count;
    }

    void advance(float dt, const ParticleSystem::Collider& collider) {
        if (!effect || dt <= 0.0f) {
            return;
        }
        const ParticleEffect& e = *effect;
        // Emission.
        if (playing && emitting && !finished()) {
            const float from = time;
            const float to = e.loop ? time + dt : std::min(time + dt, e.duration);
            rateAccumulator += e.rate * rateScale * (to - from);
            int count = static_cast<int>(rateAccumulator);
            rateAccumulator -= static_cast<float>(count);
            count += burstsBetween(from, to);
            const int byDistance = static_cast<int>(distanceAccumulator);
            distanceAccumulator -= static_cast<float>(byDistance);
            emit(count + byDistance);
        }
        if (playing && emitting) {
            time += dt;
        }
        if (storage) {
            advanceOnGpu(dt);
            return;
        }
        // Motion.
        const float keep = std::max(0.0f, 1.0f - e.drag * dt);
        for (std::size_t i = 0; i < particles.size();) {
            Particle& q = particles[i];
            q.age += dt;
            if (q.age >= q.lifetime) {
                q = particles.back();
                particles.pop_back();
                continue;
            }
            const float t = q.age / q.lifetime;
            q.velocity = (q.velocity + e.gravity * dt) * keep;
            if (twoD) {
                q.velocity.z = 0.0f;
            }
            q.rotation += q.spin * dt;
            const Vec3 move = q.velocity * (evaluate(e.speedScale, t, 1.0f) * dt);
            const Vec3 next = q.position + move;
            std::optional<ParticleHit> hit;
            if (!e.localSpace && e.collision == ParticleEffect::Collision::Plane) {
                if (q.position.y >= e.planeHeight && next.y < e.planeHeight) {
                    const float f = (q.position.y - e.planeHeight) / (q.position.y - next.y);
                    hit = ParticleHit{q.position + move * f, {0.0f, 1.0f, 0.0f}};
                }
            } else if (!e.localSpace && e.collision == ParticleEffect::Collision::World &&
                       collider && lengthSquared(move) > 1e-12f) {
                hit = collider(q.position, next, twoD);
            }
            if (hit) {
                if (e.dieOnCollision) {
                    q = particles.back();
                    particles.pop_back();
                    continue;
                }
                const Vec3 n = hit->normal;
                const Vec3 vn = n * dot(q.velocity, n);
                const Vec3 vt = q.velocity - vn;
                q.velocity = vt * (1.0f - std::clamp(e.friction, 0.0f, 1.0f)) - vn * e.bounce;
                q.position = hit->point + n * 0.001f;
            } else {
                q.position = next;
            }
            ++i;
        }
    }

    [[nodiscard]] ParticleInstance instance(const Particle& q) const {
        const ParticleEffect& e = *effect;
        const float t = q.age / q.lifetime;
        ParticleInstance out;
        out.position = e.localSpace ? transformPoint(transform, q.position) : q.position;
        out.size = q.size * evaluate(e.sizeScale, t, 1.0f);
        const Color c = evaluate(e.color, t);
        out.color = {c.r * e.tint.r, c.g * e.tint.g, c.b * e.tint.b, c.a * e.tint.a};
        out.rotation = q.rotation;
        if (e.align == ParticleEffect::Align::Velocity) {
            Vec3 v = e.localSpace ? transformDirection(transform, q.velocity) : q.velocity;
            const float speed = length(v);
            if (speed > 1e-4f) {
                out.stretch = v / speed * (out.size + speed * e.stretch);
            }
        }
        const int frames = e.columns * e.rows;
        if (frames > 1) {
            int frame = q.frame;
            if (e.frameRate > 0.0f) {
                frame += static_cast<int>(q.age * e.frameRate);
            } else {
                frame += static_cast<int>(t * static_cast<float>(frames));
            }
            frame %= frames;
            const float w = 1.0f / static_cast<float>(e.columns);
            const float h = 1.0f / static_cast<float>(e.rows);
            out.frame = {static_cast<float>(frame % e.columns) * w,
                         static_cast<float>(frame / e.columns) * h, w, h};
        }
        return out;
    }
};

ParticleSystem::ParticleSystem(AssetManager& assets)
    : m_assets(assets),
      m_effects(std::make_unique<AssetCache<std::shared_ptr<const ParticleEffect>>>(
          assets,
          [this](const std::string& path) -> std::optional<std::shared_ptr<const ParticleEffect>> {
              const auto text = m_assets.readText(path);
              if (!text) {
                  log::error("Cannot read particle effect '{}'", path);
                  return std::nullopt;
              }
              std::string error;
              auto effect = parseParticleEffect(*text, &error);
              if (!effect) {
                  log::error("{}: {}", path, error);
                  return std::nullopt;
              }
              return std::make_shared<const ParticleEffect>(std::move(*effect));
          })) {}

ParticleSystem::~ParticleSystem() = default;

std::shared_ptr<const ParticleEffect> ParticleSystem::effect(std::string_view path) {
    if (path.empty()) {
        return nullptr;
    }
    if (const auto held = m_held.find(path); held != m_held.end()) {
        return held->second;
    }
    const auto* loaded = m_effects->get(path);
    return loaded != nullptr ? *loaded : nullptr;
}

namespace {

bool emitterTransform(World& world, Entity e, Mat4& out, bool& twoD) {
    if (const auto* t3 = world.get<Transform3D>(e)) {
        out = t3->matrix();
        twoD = false;
        return true;
    }
    if (const auto* t2 = world.get<Transform2D>(e)) {
        out = Mat4::trs({t2->position.x, t2->position.y, 0.0f},
                        Quat::axisAngle({0.0f, 0.0f, 1.0f}, t2->rotation),
                        {t2->scale.x, t2->scale.y, 1.0f});
        twoD = true;
        return true;
    }
    return false;
}

} // namespace

ParticleSystem::Run* ParticleSystem::runFor(World& world, Entity entity,
                                            const ParticleEmitter& emitter) {
    Mat4 transform;
    bool twoD = false;
    if (!emitterTransform(world, entity, transform, twoD)) {
        return nullptr;
    }
    auto& slot = m_runs[entity.toBits()];
    if (!slot) {
        slot = std::make_unique<Run>();
        slot->entity = entity;
        m_seed = m_seed * 1664525u + 1013904223u;
        slot->rng = (m_seed ^ static_cast<std::uint32_t>(entity.index * 2654435761u)) | 1u;
    }
    Run& run = *slot;
    // A new path, or the file reloaded: keep the particles, use the new rules.
    auto current = effect(emitter.effect);
    if (emitter.effect != run.path) {
        run.path = emitter.effect;
        run.time = 0.0f;
        run.clear();
    }
    run.twoD = twoD;
    run.rateScale = emitter.rateScale;
    useEffect(run, current);
    if (emitter.playing && !run.playing) {
        run.time = 0.0f; // play() restarts a finished one-shot
    }
    run.playing = emitter.playing;
    run.layer = emitter.layer != 0 || !current ? emitter.layer : current->layer;
    run.destroyWhenDone = emitter.destroyWhenDone;
    run.transform = transform;
    return &run;
}

bool ParticleSystem::usesGpu(const ParticleEffect& e, bool twoD) const {
    using Simulation = ParticleEffect::Simulation;
    const bool world = e.collision == ParticleEffect::Collision::World;
    const bool wanted =
        e.simulation == Simulation::Gpu || (e.simulation == Simulation::Auto && !world &&
                                            e.maxParticles > ParticleEffect::kAutoGpuParticles);
    // 2D has no depth buffer to collide with.
    return wanted && !(world && twoD) && m_gpuSupport && m_gpuSupport(twoD);
}

void ParticleSystem::useEffect(Run& run, std::shared_ptr<const ParticleEffect> effect) {
    run.effect = std::move(effect);
    std::uint32_t capacity = 0;
    run.share = 1.0f;
    if (run.effect) {
        const ParticleEffect& e = *run.effect;
        if (usesGpu(e, run.twoD)) {
            run.share = std::clamp(m_gpuShare, 0.0f, 1.0f);
            capacity = std::max(static_cast<std::uint32_t>(
                                    std::ceil(static_cast<float>(e.maxParticles) * run.share)),
                                1u);
        } else if (e.simulation == ParticleEffect::Simulation::Gpu) {
            const float steady =
                std::min(steadyParticleCount(e, run.rateScale), static_cast<float>(e.maxParticles));
            const auto most = static_cast<float>(e.fallbackParticles);
            run.share = steady > most ? most / steady : 1.0f;
        }
    }
    run.simulateOn(capacity);
}

std::vector<Entity> ParticleSystem::step(World& world, float dt) {
    std::vector<Entity> done;
    std::vector<std::uint64_t> seen;
    world.each<ParticleEmitter>([&](Entity e, ParticleEmitter& emitter) {
        Run* run = runFor(world, e, emitter);
        if (run == nullptr) {
            return;
        }
        seen.push_back(e.toBits());
        const Vec3 position{run->transform.at(0, 3), run->transform.at(1, 3),
                            run->transform.at(2, 3)};
        if (run->hasLast && dt > 0.0f) {
            const Vec3 moved = position - run->lastPosition;
            run->emitterVelocity = moved / dt;
            if (run->effect && run->playing) {
                run->distanceAccumulator += length(moved) * run->effect->rateOverDistance;
            }
        }
        run->lastPosition = position;
        run->hasLast = true;
        run->advance(dt, m_collider);
        if (run->destroyWhenDone && run->finished() && run->empty()) {
            done.push_back(e);
        }
    });
    // Emitters whose entity (or component) is gone stop emitting; their
    // particles finish their lives.
    for (auto it = m_runs.begin(); it != m_runs.end();) {
        if (std::find(seen.begin(), seen.end(), it->first) == seen.end()) {
            it->second->emitting = false;
            if (!it->second->empty()) {
                m_free.push_back(std::move(it->second));
            }
            it = m_runs.erase(it);
        } else {
            ++it;
        }
    }
    for (auto& run : m_free) {
        run->advance(dt, m_collider);
    }
    std::erase_if(m_free,
                  [](const std::unique_ptr<Run>& run) { return run->finished() && run->empty(); });
    stepPreview(dt);
    return done;
}

// --- For tools ---------------------------------------------------------------------------

void ParticleSystem::setEffect(std::string_view path, ParticleEffect effect) {
    clampParticleEffect(effect);
    m_held.insert_or_assign(std::string(path),
                            std::make_shared<const ParticleEffect>(std::move(effect)));
}

void ParticleSystem::restart(Entity emitter) {
    if (const auto it = m_runs.find(emitter.toBits()); it != m_runs.end()) {
        it->second->time = 0.0f;
    }
}

bool ParticleSystem::finished(Entity emitter) const {
    const auto it = m_runs.find(emitter.toBits());
    return it != m_runs.end() && it->second->finished() && it->second->empty();
}

void ParticleSystem::setPreview(std::optional<ParticlePreview> preview) {
    if (!preview || !m_preview || preview->effect != m_preview->effect ||
        preview->twoD != m_preview->twoD) {
        m_previewRun.reset();
        m_previewClock = 0.0f;
    }
    m_preview = std::move(preview);
}

void ParticleSystem::restartPreview() {
    m_previewRun.reset();
    m_previewClock = 0.0f;
}

std::size_t ParticleSystem::previewCount() const {
    return m_previewRun ? m_previewRun->count() : 0;
}

Mat4 ParticleSystem::previewTransform() const {
    if (!m_preview) {
        return Mat4::identity();
    }
    Vec3 position = m_preview->position;
    if (m_preview->moveRadius > 0.0f) {
        const float angle = m_previewClock * m_preview->moveSpeed / m_preview->moveRadius;
        const float x = std::cos(angle) * m_preview->moveRadius;
        const float y = std::sin(angle) * m_preview->moveRadius;
        position += m_preview->twoD ? Vec3{x, y, 0.0f} : Vec3{x, 0.0f, y};
    }
    return Mat4::trs(position, m_preview->rotation, {1.0f, 1.0f, 1.0f});
}

void ParticleSystem::stepPreview(float dt) {
    if (!m_preview) {
        return;
    }
    auto current = effect(m_preview->effect);
    if (!current) {
        m_previewRun.reset();
        return;
    }
    if (!m_previewRun) {
        m_previewRun = std::make_unique<Run>();
        m_previewRun->rng = 0x2545F491u; // the same every time, so that edits can be compared
    }
    Run& run = *m_previewRun;
    dt *= std::max(m_preview->speed, 0.0f);
    m_previewClock += dt;
    run.twoD = m_preview->twoD;
    run.playing = m_preview->playing;
    run.layer = current->layer;
    run.transform = previewTransform();
    useEffect(run, std::move(current));
    const Vec3 position{run.transform.at(0, 3), run.transform.at(1, 3), run.transform.at(2, 3)};
    // Dragging it is not motion: only going around the circle is.
    run.emitterVelocity = {};
    if (m_preview->moveRadius > 0.0f && run.hasLast && dt > 0.0f) {
        const Vec3 moved = position - run.lastPosition;
        run.emitterVelocity = moved / dt;
        if (run.playing) {
            run.distanceAccumulator += length(moved) * run.effect->rateOverDistance;
        }
    }
    run.lastPosition = position;
    run.hasLast = m_preview->moveRadius > 0.0f;
    run.advance(dt, m_collider);
    if (run.finished() && run.empty()) {
        run.time = 0.0f; // a one-shot goes again
    }
}

bool ParticleSystem::needsCollider() const {
    const auto asks = [](const std::unique_ptr<Run>& run) {
        return run && run->effect && !run->storage && !run->effect->localSpace &&
               run->effect->collision == ParticleEffect::Collision::World;
    };
    return asks(m_previewRun) || std::ranges::any_of(m_free, asks) ||
           std::ranges::any_of(m_runs, [&](const auto& item) { return asks(item.second); });
}

void ParticleSystem::burst(World& world, Entity emitter, int count) {
    const auto* component = world.get<ParticleEmitter>(emitter);
    if (component == nullptr) {
        return;
    }
    if (Run* run = runFor(world, emitter, *component)) {
        run->emit(count);
    }
}

bool ParticleSystem::spawn(std::string_view path, Vec3 position, Quat rotation, bool twoD) {
    auto loaded = effect(path);
    if (!loaded) {
        return false;
    }
    auto run = std::make_unique<Run>();
    run->path = std::string(path);
    run->transform = Mat4::trs(position, rotation, {1.0f, 1.0f, 1.0f});
    run->twoD = twoD;
    run->layer = loaded->layer;
    m_seed = m_seed * 1664525u + 1013904223u;
    run->rng = m_seed | 1u;
    // A looping effect spawned this way plays one cycle.
    if (loaded->loop) {
        auto once = std::make_shared<ParticleEffect>(*loaded);
        once->loop = false;
        loaded = std::move(once);
    }
    useEffect(*run, std::move(loaded));
    run->advance(1e-6f, m_collider); // fires bursts at time 0 now
    m_free.push_back(std::move(run));
    return true;
}

void ParticleSystem::clear(Entity emitter) {
    if (const auto it = m_runs.find(emitter.toBits()); it != m_runs.end()) {
        it->second->clear();
    }
}

std::size_t ParticleSystem::count(Entity emitter) const {
    if (emitter.valid()) {
        const auto it = m_runs.find(emitter.toBits());
        return it != m_runs.end() ? it->second->count() : 0;
    }
    std::size_t total = 0;
    for (const auto& [bits, run] : m_runs) {
        total += run->count();
    }
    for (const auto& run : m_free) {
        total += run->count();
    }
    return total;
}

void ParticleSystem::reset() {
    m_runs.clear();
    m_free.clear();
}

void ParticleSystem::releaseTextures() {
    m_dot3D.reset();
    m_dot2D.reset();
}

std::vector<ParticleInstance> ParticleSystem::instances(Entity emitter) const {
    std::vector<ParticleInstance> out;
    if (const auto it = m_runs.find(emitter.toBits()); it != m_runs.end() && it->second->effect) {
        for (const Particle& q : it->second->particles) {
            out.push_back(it->second->instance(q));
        }
    }
    return out;
}

// --- Drawing -----------------------------------------------------------------------------

void ParticleSystem::draw3D(Renderer3D& renderer, RenderAssets3D& assets) {
    const Vec3 eye = renderer.view().eye;
    auto drawRun = [&](Run& run) {
        if (!run.effect || run.empty() || run.twoD) {
            return;
        }
        const ParticleEffect& e = *run.effect;
        ParticleBatch3D batch;
        if (!e.texture.empty()) {
            if (const Texture3D* texture = assets.texture(e.texture)) {
                batch.texture = texture->id();
            }
        }
        if (batch.texture == 0) {
            if (!m_dot3D) {
                m_dot3D = std::make_unique<Texture3D>(
                    renderer.createTexture(ImageData{64, 64, particleDotPixels(64)}));
            }
            batch.texture = m_dot3D->id();
        }
        batch.additive = e.blend == ParticleEffect::Blend::Additive;
        batch.emissive = e.emissive;
        batch.softness = e.softness;
        batch.lighting = e.lighting;
        if (run.storage) {
            batch.simulation = run.takeSimulation();
            renderer.drawParticles(std::move(batch));
            return;
        }
        batch.particles.reserve(run.particles.size());
        for (const Particle& q : run.particles) {
            batch.particles.push_back(run.instance(q));
        }
        if (!batch.additive) {
            std::sort(batch.particles.begin(), batch.particles.end(),
                      [&](const ParticleInstance& a, const ParticleInstance& b) {
                          return lengthSquared(a.position - eye) > lengthSquared(b.position - eye);
                      });
        }
        renderer.drawParticles(std::move(batch));
    };
    for (const auto& [bits, run] : m_runs) {
        drawRun(*run);
    }
    for (const auto& run : m_free) {
        drawRun(*run);
    }
    if (m_previewRun) {
        drawRun(*m_previewRun);
    }
}

void ParticleSystem::draw2D(Renderer2D& renderer, AssetCache<Texture>& textures) {
    std::vector<Vertex2D> vertices;
    std::vector<int> indices;
    auto drawRun = [&](Run& run) {
        if (!run.effect || run.empty() || !run.twoD) {
            return;
        }
        const ParticleEffect& e = *run.effect;
        const Texture* texture = e.texture.empty() ? nullptr : textures.get(e.texture);
        if (texture == nullptr) {
            if (!m_dot2D) {
                const auto pixels = particleDotPixels(64);
                if (auto made = renderer.createTexture(pixels.data(), 64, 64)) {
                    m_dot2D = std::make_unique<Texture>(std::move(*made));
                }
            }
            texture = m_dot2D.get();
        }
        if (run.storage) {
            ParticleBatch3D batch;
            batch.additive = e.blend == ParticleEffect::Blend::Additive;
            batch.simulation = run.takeSimulation();
            renderer.drawParticles(texture, std::move(batch), run.layer);
            return;
        }
        vertices.clear();
        indices.clear();
        for (const Particle& q : run.particles) {
            const ParticleInstance p = run.instance(q);
            // The quad's two half-axes in world units, on the XY plane.
            Vec2 along{std::cos(p.rotation), std::sin(p.rotation)};
            float halfLength = p.size * 0.5f;
            if (lengthSquared(p.stretch) > 0.0f) {
                const float len = length(p.stretch);
                along = {p.stretch.x / len, p.stretch.y / len};
                halfLength = len * 0.5f;
            }
            const Vec2 across{-along.y, along.x};
            const Vec2 c{p.position.x, p.position.y};
            const Vec2 a = along * halfLength;
            const Vec2 b = across * (p.size * 0.5f);
            const Vec2 corners[4] = {c - a + b, c + a + b, c + a - b, c - a - b};
            const Vec2 uvs[4] = {{p.frame.x, p.frame.y},
                                 {p.frame.x + p.frame.z, p.frame.y},
                                 {p.frame.x + p.frame.z, p.frame.y + p.frame.w},
                                 {p.frame.x, p.frame.y + p.frame.w}};
            const int base = static_cast<int>(vertices.size());
            for (int k = 0; k < 4; ++k) {
                vertices.push_back({renderer.worldToScreen(corners[k]), p.color, uvs[k]});
            }
            for (const int k : {0, 1, 2, 0, 2, 3}) {
                indices.push_back(base + k);
            }
        }
        renderer.drawScreenGeometry(texture, vertices, indices, {}, std::nullopt, run.layer,
                                    e.blend == ParticleEffect::Blend::Additive);
    };
    for (const auto& [bits, run] : m_runs) {
        drawRun(*run);
    }
    for (const auto& run : m_free) {
        drawRun(*run);
    }
    if (m_previewRun) {
        drawRun(*m_previewRun);
    }
}

} // namespace splitter
