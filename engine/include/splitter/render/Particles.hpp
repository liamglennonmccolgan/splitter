#pragma once
// Particles: effects described in JSON files (*.particles.json) and played by
// ParticleEmitter components, in 2D and 3D.
//
// An effect says how particles are born (a steady rate, bursts at set times,
// per meter the emitter moves; from a point, sphere, cone, box, circle, or
// line), how they move (speed, gravity, drag, spin), how they look over their
// life (color and size curves, a texture or flipbook, alpha or additive
// blending, facing the camera or stretched along their motion), and whether
// they bounce off a plane or the physics world. The ParticleSystem simulates
// them and draws them through Renderer3D (camera-facing billboards) or
// Renderer2D (quads on the XY plane). Small effects run on the CPU; large ones
// run on the GPU, up to two million particles an emitter (`simulation`).

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"
#include "splitter/render/Renderer3D.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class AssetManager;
class ComponentRegistry;
class Renderer2D;
class RenderAssets3D;
class Texture;
class World;
template <typename T> class AssetCache;

/// A value picked at random between `min` and `max` for each particle
/// (a single number in files sets both).
struct ParticleRange {
    float min = 0.0f;
    float max = 0.0f;
};

/// A curve over a particle's life (t from 0 at birth to 1 at death), as keys.
template <typename T> struct ParticleCurve {
    struct Key {
        float t = 0.0f;
        T value{};
    };
    std::vector<Key> keys; ///< sorted by t; empty means "no change"
};

/// A curve's value at `t`, straight between keys; `fallback` if it has none.
[[nodiscard]] float evaluate(const ParticleCurve<float>& curve, float t, float fallback = 1.0f);
/// White if the curve has no keys.
[[nodiscard]] Color evaluate(const ParticleCurve<Color>& curve, float t);

/// Everything about how one effect looks and behaves. Loaded from JSON with
/// parseParticleEffect(); see the format below.
struct ParticleEffect {
    enum class Shape { Point, Sphere, Hemisphere, Cone, Box, Circle, Line };
    enum class Blend { Alpha, Additive };
    enum class Align { Camera, Velocity };
    enum class Collision { None, Plane, World };
    enum class Simulation { Auto, Cpu, Gpu };

    /// Most particles one emitter keeps alive on the CPU and on the GPU.
    static constexpr std::size_t kMaxCpuParticles = 100'000;
    static constexpr std::size_t kMaxGpuParticles = 2'000'000;
    /// Auto simulates effects with a higher `maxParticles` on the GPU.
    static constexpr std::size_t kAutoGpuParticles = 5'000;

    struct Burst {
        float time = 0.0f;
        int count = 10;
        /// How many times it fires (0 = every `interval` forever), `interval` apart.
        int cycles = 1;
        float interval = 1.0f;
    };

    /// Particles stay where they were born (World) or move with the emitter (Local).
    bool localSpace = false;
    std::size_t maxParticles = 1000;
    /// Where particles are simulated. On the GPU, Collision::World hits what the
    /// camera sees (its depth buffer) instead of the physics world, and
    /// particles.count is an estimate. Auto picks the GPU for large effects that
    /// look the same there, and the CPU otherwise.
    Simulation simulation = Simulation::Auto;
    /// With Gpu, on a machine that cannot (the web, no GPU, 2D without
    /// `"gpu": true` in game.json): emit fewer, so about this many are alive.
    std::size_t fallbackParticles = 5000;
    /// Length of one cycle in seconds; with `loop`, emission repeats every cycle.
    float duration = 5.0f;
    bool loop = true;
    /// Particles per second while playing, and per meter the emitter moves.
    /// Files that list `bursts` but no `rate` get a rate of 0.
    float rate = 10.0f;
    float rateOverDistance = 0.0f;
    std::vector<Burst> bursts;

    ParticleRange lifetime{1.0f, 1.0f};
    /// Meters per second along the shape's direction; negative goes the other way
    /// (a box emitting down, for rain).
    ParticleRange speed{1.0f, 1.0f};
    ParticleRange size{0.2f, 0.2f};
    /// Degrees, and degrees per second.
    ParticleRange rotation{0.0f, 0.0f};
    ParticleRange spin{0.0f, 0.0f};

    /// Where particles start, in the emitter's space: cones open around +Y
    /// (`angle` degrees from it); circles lie in the XY plane, so they suit 2D.
    Shape shape = Shape::Point;
    float radius = 0.0f;
    float angle = 25.0f;
    Vec3 boxSize{1.0f, 1.0f, 1.0f};
    /// Start on the shape's surface rather than anywhere inside it.
    bool fromSurface = false;
    /// Spread added to every direction, 0 (none) to 1 (any direction).
    float randomDirection = 0.0f;
    /// Fraction of the emitter's own velocity particles inherit.
    float inheritVelocity = 0.0f;

    /// World-space acceleration (m/s^2) and air resistance (fraction of
    /// velocity lost per second).
    Vec3 gravity;
    float drag = 0.0f;

    ParticleCurve<Color> color;      ///< multiplies `tint`; empty keeps it
    ParticleCurve<float> sizeScale;  ///< multiplies the start size; empty keeps it
    ParticleCurve<float> speedScale; ///< multiplies speed from the start; empty keeps it
    Color tint;
    /// Brightness multiplier for 3D (above 1 makes particles bloom).
    float emissive = 1.0f;
    /// 3D: how much the scene's lights and shadows matter, 0 to 1. Smoke, dust,
    /// and splashes want 1; what glows by itself, such as fire and sparks, 0.
    float lighting = 0.0f;
    /// 3D: particles fade out this many times their size before they run into
    /// something solid, instead of being cut off along a line. 0 cuts them off.
    float softness = 0.5f;
    /// 2D draw order, as on Sprite (a ParticleEmitter's nonzero `layer` wins).
    int layer = 0;

    /// Asset path of the image; empty uses a built-in soft round dot.
    std::string texture;
    /// A flipbook: the image split into `columns` x `rows` frames, played over
    /// each particle's life (`frameRate` 0) or at `frameRate` frames per second.
    int columns = 1;
    int rows = 1;
    float frameRate = 0.0f;
    bool randomFrame = false;
    Blend blend = Blend::Alpha;
    Align align = Align::Camera;
    /// With Velocity alignment: extra length per m/s of speed.
    float stretch = 0.1f;

    Collision collision = Collision::None;
    /// The plane's height (y) for Collision::Plane.
    float planeHeight = 0.0f;
    /// Speed kept along the normal after a bounce (0 sticks, 1 bounces fully),
    /// speed kept along the surface, and whether a hit ends the particle.
    float bounce = 0.3f;
    float friction = 0.2f;
    bool dieOnCollision = false;
};

/// Parses an effect file. On failure returns nullopt and sets `error`.
///
/// Every field is optional. Numbers that vary per particle take a number or
/// [min, max]. Colors are {"r","g","b","a"} or "#rrggbb"/"#rrggbbaa". Curves are
/// a list of values spread evenly over life, or of {"t", "value"} keys.
///
///     {"rate": 0, "bursts": [{"time": 0, "count": 40}], "loop": false, "duration": 1,
///      "lifetime": [0.4, 0.8], "speed": [3, 6], "size": [0.1, 0.25],
///      "shape": {"type": "sphere", "radius": 0.2},
///      "gravity": {"x": 0, "y": -9.81, "z": 0}, "drag": 1,
///      "color": ["#ffd27a", "#ff5a1aff", "#3a1a0a00"], "sizeOverLife": [1, 0],
///      "blend": "additive", "emissive": 4,
///      "collision": {"mode": "world", "bounce": 0.4}}
[[nodiscard]] std::optional<ParticleEffect> parseParticleEffect(std::string_view text,
                                                                std::string* error = nullptr);

/// Brings every setting into the range the simulation expects, as parsing does.
void clampParticleEffect(ParticleEffect& effect);

/// Writes an effect as the text of its file: canonical JSON of what differs from
/// the defaults. With the file's `previous` text, what did not change is kept as
/// it was written, in its order, along with anything the engine does not know;
/// comments are kept only if nothing changed at all.
[[nodiscard]] std::string writeParticleEffect(const ParticleEffect& effect,
                                              std::string_view previous = {});

/// How many particles of an effect are alive at once when it runs steadily (for
/// a one-shot, at most), leaving out `maxParticles` and what `rateOverDistance` adds.
[[nodiscard]] float steadyParticleCount(const ParticleEffect& effect, float rateScale = 1.0f);

/// An effect shown without an entity, for tools: a one-shot plays again and again.
struct ParticlePreview {
    std::string effect;
    Vec3 position;
    Quat rotation;
    bool twoD = false;
    bool playing = true;
    /// 1 is normal speed, 0 stops time.
    float speed = 1.0f;
    /// Above 0, it moves around a circle this wide at `moveSpeed` meters per
    /// second, for effects that depend on their emitter's motion.
    float moveRadius = 0.0f;
    float moveSpeed = 3.0f;
};

/// Plays an effect at the entity's Transform3D or Transform2D.
struct ParticleEmitter {
    /// Asset path of a *.particles.json file.
    std::string effect;
    /// Emitting now. Particles already alive finish their lives either way.
    bool playing = true;
    /// Multiplies the effect's rate (bursts are unaffected).
    float rateScale = 1.0f;
    /// 2D draw order, as on Sprite; 0 uses the effect's `layer`.
    int layer = 0;
    /// Remove the entity once a non-looping effect has finished and its
    /// particles are gone (one-shot explosions, impacts).
    bool destroyWhenDone = false;
};

void registerParticleComponents(ComponentRegistry& registry);

/// Where a particle ran into something (see ParticleSystem::setCollider).
struct ParticleHit {
    Vec3 point;
    Vec3 normal;
};

/// Simulates every ParticleEmitter in a world and draws them.
class ParticleSystem {
public:
    /// Raycast for Collision::World: the first surface between two points, if any.
    using Collider = std::function<std::optional<ParticleHit>(Vec3 from, Vec3 to, bool twoD)>;

    /// Whether the renderer that draws 2D or 3D particles can simulate them.
    using GpuSupport = std::function<bool(bool twoD)>;

    explicit ParticleSystem(AssetManager& assets);
    ~ParticleSystem();
    ParticleSystem(const ParticleSystem&) = delete;
    ParticleSystem& operator=(const ParticleSystem&) = delete;

    void setCollider(Collider collider) { m_collider = std::move(collider); }

    /// Lets effects run on the GPU. Without it, every effect runs on the CPU.
    void setGpuSupport(GpuSupport support) { m_gpuSupport = std::move(support); }

    /// How much of an effect that runs on the GPU there is: the share, from 0 to 1, of the
    /// particles it asks for (Quality3D::gpuParticles).
    void setGpuShare(float share) { m_gpuShare = share; }

    /// Whether an effect would run on the GPU here.
    [[nodiscard]] bool usesGpu(const ParticleEffect& effect, bool twoD) const;

    /// Advances every emitter by `dt` seconds (0 freezes them). Returns the
    /// entities whose `destroyWhenDone` effect finished, for the caller to destroy.
    std::vector<Entity> step(World& world, float dt);

    /// Fires `count` particles from an emitter now, playing or not.
    void burst(World& world, Entity emitter, int count);
    /// Plays an effect once at a point (no entity needed): impacts, explosions.
    /// `twoD` keeps it on the XY plane. Returns false if the effect cannot be loaded.
    bool spawn(std::string_view effect, Vec3 position, Quat rotation = {}, bool twoD = false);
    /// Removes an emitter's live particles.
    void clear(Entity emitter);
    /// Live particles of one emitter, or of everything (kNullEntity). For effects
    /// on the GPU this is an estimate: it does not know which ones hit something and died.
    [[nodiscard]] std::size_t count(Entity emitter = kNullEntity) const;

    /// The effect in a file (loaded if need be, or as setEffect() left it), or
    /// nullptr if it cannot be read.
    [[nodiscard]] std::shared_ptr<const ParticleEffect> effect(std::string_view path);
    /// Uses `effect` in place of what the file holds, from now on and whatever
    /// happens to the file, without writing it. Live particles follow at once.
    void setEffect(std::string_view path, ParticleEffect effect);
    /// Goes back to what the files hold.
    void releaseEffects() { m_held.clear(); }
    /// Starts an emitter's effect from the beginning. Live particles stay.
    void restart(Entity emitter);
    /// Whether an emitter has a one-shot effect that is over, particles and all.
    [[nodiscard]] bool finished(Entity emitter) const;

    /// Shows an effect of a tool's choosing, or none. Changing anything but
    /// `effect` carries on with the particles there are. Survives reset().
    void setPreview(std::optional<ParticlePreview> preview);
    [[nodiscard]] const std::optional<ParticlePreview>& preview() const { return m_preview; }
    /// Starts the preview from the beginning, without its particles.
    void restartPreview();
    [[nodiscard]] std::size_t previewCount() const;
    /// Where the preview is now, which `moveRadius` takes away from its position.
    [[nodiscard]] Mat4 previewTransform() const;

    /// Whether particles that are alive ask the collider where the world is.
    [[nodiscard]] bool needsCollider() const;

    /// Forgets every emitter and particle (on scene changes).
    void reset();
    /// Frees the built-in dot textures (before the renderers shut down).
    void releaseTextures();

    /// Submits 3D particles (between beginFrame and endFrame).
    void draw3D(Renderer3D& renderer, RenderAssets3D& assets);
    /// Draws 2D particles (between beginFrame and endFrame).
    void draw2D(Renderer2D& renderer, AssetCache<Texture>& textures);

    /// The particles of one emitter as they would be drawn, for tests and tools.
    /// Empty for effects on the GPU (see Renderer3D::readParticles).
    [[nodiscard]] std::vector<ParticleInstance> instances(Entity emitter) const;

private:
    struct Run;
    Run* runFor(World& world, Entity entity, const ParticleEmitter& emitter);
    void stepPreview(float dt);

    AssetManager& m_assets;
    std::unique_ptr<AssetCache<std::shared_ptr<const ParticleEffect>>> m_effects;
    std::map<std::uint64_t, std::unique_ptr<Run>> m_runs; ///< by entity bits
    std::vector<std::unique_ptr<Run>> m_free;             ///< spawned, or outliving their entity
    /// Effects that stand in for their files, by path.
    std::map<std::string, std::shared_ptr<const ParticleEffect>, std::less<>> m_held;
    std::optional<ParticlePreview> m_preview;
    std::unique_ptr<Run> m_previewRun;
    float m_previewClock = 0.0f; ///< how long it has been moving
    void useEffect(Run& run, std::shared_ptr<const ParticleEffect> effect);

    Collider m_collider;
    GpuSupport m_gpuSupport;
    float m_gpuShare = 1.0f;
    std::unique_ptr<Texture3D> m_dot3D;
    std::unique_ptr<Texture> m_dot2D;
    std::uint32_t m_seed = 0x9E3779B9u;
};

/// A soft round dot (white, alpha falling off to the edge), `size` pixels square, RGBA8.
[[nodiscard]] std::vector<std::uint8_t> particleDotPixels(int size);

} // namespace splitter
