#pragma once
// The 3D renderer: meshes, models, a sun, point and spot lights (all with
// optional shadows), skies with image-based lighting, fog, and
// post-processing (HDR tone mapping, bloom, ambient occlusion, anti-aliasing).
//
// It picks one of three backends at init():
//   - GPU: the SDL GPU API (Vulkan, Direct3D 12, or Metal). Instanced draws,
//     shadow mapping, per-pixel lighting, an HDR image post-processed to the screen.
//   - Software: SDL_Renderer triangles, sorted back to front, lit per vertex,
//     no shadows, sky, or post effects besides exposure and tone mapping. Used when no GPU device
//     is available (CI machines, old drivers), so every game still runs and shows its scene.
//   - None (headless): nothing is drawn, but culling, batching, and stats
//     still happen, so tests can check what would be drawn.

#include "splitter/core/Math3D.hpp"
#include "splitter/core/Profiler.hpp"
#include "splitter/render/Mesh.hpp"
#include "splitter/render/Model.hpp"
#include "splitter/render/ParticleBatch.hpp"
#include "splitter/render/Quality3D.hpp"
#include "splitter/render/Sky.hpp"

#include <compare>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

struct SDL_GPUDevice;

namespace splitter {

class Renderer2D;
class Renderer3D;

namespace detail {
class Backend3D;
class DrawList;
class GpuTimer;
} // namespace detail

/// A mesh uploaded to the renderer. Move-only; frees its GPU buffers when
/// destroyed, so it must not outlive the Renderer3D that made it.
class Mesh {
public:
    Mesh() = default;
    ~Mesh();
    Mesh(Mesh&& other) noexcept;
    Mesh& operator=(Mesh&& other) noexcept;
    Mesh(const Mesh&) = delete;
    Mesh& operator=(const Mesh&) = delete;

    [[nodiscard]] bool valid() const { return m_id != 0; }
    [[nodiscard]] std::uint32_t id() const { return m_id; }
    [[nodiscard]] const Aabb& bounds() const { return m_data->bounds; }
    /// The CPU copy (kept for picking, physics, navigation, and the software backend).
    [[nodiscard]] const MeshData& data() const { return *m_data; }

private:
    friend class Renderer3D;
    void release();

    Renderer3D* m_owner = nullptr;
    std::uint32_t m_id = 0;
    std::shared_ptr<MeshData> m_data = std::make_shared<MeshData>();
};

/// A texture for 3D materials. Move-only, like Mesh.
class Texture3D {
public:
    Texture3D() = default;
    ~Texture3D();
    Texture3D(Texture3D&& other) noexcept;
    Texture3D& operator=(Texture3D&& other) noexcept;
    Texture3D(const Texture3D&) = delete;
    Texture3D& operator=(const Texture3D&) = delete;

    [[nodiscard]] std::uint32_t id() const { return m_id; }
    [[nodiscard]] int width() const { return m_width; }
    [[nodiscard]] int height() const { return m_height; }
    /// How the GPU stores it: a compressed image becomes the best format the
    /// GPU can sample, or RGBA8 if it has none.
    [[nodiscard]] TextureFormat format() const { return m_format; }
    /// GPU memory it takes, mip levels included. 0 when headless.
    [[nodiscard]] std::size_t bytes() const { return m_bytes; }

private:
    friend class Renderer3D;
    void release();

    Renderer3D* m_owner = nullptr;
    std::uint32_t m_id = 0;
    int m_width = 0;
    int m_height = 0;
    TextureFormat m_format = TextureFormat::Rgba8;
    std::size_t m_bytes = 0;
};

/// A sky uploaded for image-based lighting (see render/Sky.hpp). Move-only, like Mesh.
class EnvironmentMap3D {
public:
    EnvironmentMap3D() = default;
    ~EnvironmentMap3D();
    EnvironmentMap3D(EnvironmentMap3D&& other) noexcept;
    EnvironmentMap3D& operator=(EnvironmentMap3D&& other) noexcept;
    EnvironmentMap3D(const EnvironmentMap3D&) = delete;
    EnvironmentMap3D& operator=(const EnvironmentMap3D&) = delete;

    [[nodiscard]] std::uint32_t id() const { return m_id; }
    /// The CPU copy: blurred levels and diffuse light.
    [[nodiscard]] const EnvironmentData& data() const { return *m_data; }

private:
    friend class Renderer3D;
    void release();

    Renderer3D* m_owner = nullptr;
    std::uint32_t m_id = 0;
    std::shared_ptr<const EnvironmentData> m_data = std::make_shared<EnvironmentData>();
};

/// One instance in a batch.
struct Instance3D {
    Mat4 world;
    Color color;
};

/// Many copies of something, uploaded once and drawn with one call however many
/// there are (see Renderer3D::drawScattered). Move-only, like Mesh.
class Instances3D {
public:
    Instances3D() = default;
    ~Instances3D();
    Instances3D(Instances3D&& other) noexcept;
    Instances3D& operator=(Instances3D&& other) noexcept;
    Instances3D(const Instances3D&) = delete;
    Instances3D& operator=(const Instances3D&) = delete;

    [[nodiscard]] std::uint32_t id() const { return m_id; }
    [[nodiscard]] std::size_t count() const { return m_data->size(); }
    /// The CPU copy.
    [[nodiscard]] const std::vector<Instance3D>& data() const { return *m_data; }

private:
    friend class Renderer3D;
    void release();

    Renderer3D* m_owner = nullptr;
    std::uint32_t m_id = 0;
    std::shared_ptr<const std::vector<Instance3D>> m_data =
        std::make_shared<std::vector<Instance3D>>();
    /// Box around the copies' positions, and the largest scale among them.
    Aabb m_origins;
    float m_scale = 0.0f;
};

struct ModelPose;

/// A loaded model: its meshes, base colors, textures, and rig.
struct Model {
    struct Part {
        Mesh mesh;
        Color color;
        /// Index into `textures`, or -1.
        int texture = -1;
        PbrFactors pbr;
        /// Indices into `textures`, or -1 (see ModelPart).
        int normalTexture = -1;
        int metallicRoughnessTexture = -1;
        int occlusionTexture = -1;
        int emissiveTexture = -1;
        /// The rig node it hangs from, or -1 (see ModelPart).
        int node = -1;
        /// The rig skin it follows, or -1 for a rigid part.
        int skin = -1;
        std::vector<Aabb> jointBounds;
    };
    std::vector<Part> parts;
    std::vector<Texture3D> textures;
    /// Where the parts' textures are when not in `textures`: a model built from
    /// another one's materials (must outlive this one's draws).
    const Model* textureSource = nullptr;
    Aabb bounds;
    /// Nodes, skins, and clips; null for built-in shapes.
    std::shared_ptr<const ModelRig> rig;
    /// Joint matrices of each skin at rest, for skinned parts drawn without a pose.
    std::vector<std::vector<Mat4>> restPalettes;
};

/// How the lit scene becomes the final image. The GPU backend renders in
/// high dynamic range and applies all of it; the software backend applies
/// exposure and tone mapping only.
struct PostProcess3D {
    enum class Tonemap { None, Neutral, Aces, Reinhard };
    /// What happens to jagged edges in the finished image. FXAA blurs along them; it
    /// also finds those that `msaa` cannot, such as the rims of very bright things.
    enum class Antialiasing { None, Fxaa };

    /// Multiplies the scene's light before tone mapping (2 is one stop brighter).
    float exposure = 1.0f;
    /// Neutral (Khronos PBR Neutral) keeps colors up to about 0.8 unchanged and
    /// rolls brighter light off smoothly; Aces is filmic and more contrasty;
    /// None clips at white.
    Tonemap tonemap = Tonemap::Neutral;
    /// Glow around light brighter than `bloomThreshold`; 0 turns bloom off.
    float bloom = 0.04f;
    float bloomThreshold = 1.0f;
    /// Darkening of ambient light in creases and corners (screen-space
    /// ambient occlusion); 0 turns it off.
    float ambientOcclusion = 0.6f;
    /// How far, in meters, occluders count.
    float aoRadius = 0.5f;
    Antialiasing antialiasing = Antialiasing::Fxaa;
    /// Samples per pixel along the edges of triangles: 1, 2, 4, or 8 (or as many
    /// as the GPU can take). Smooths them, and keeps thin lines whole.
    int msaa = 4;
};

/// Camera and environment for one frame.
struct View3D {
    Mat4 view;
    Mat4 projection;
    Vec3 eye;
    Color clearColor{0.45f, 0.58f, 0.75f, 1.0f};
    /// Light from the sky that reaches everything, shadowed or not.
    Color ambient{0.35f, 0.38f, 0.45f, 1.0f};
    Color fogColor{0.45f, 0.58f, 0.75f, 1.0f};
    /// 0 disables fog; 0.02 fades distant objects noticeably by 100 m.
    float fogDensity = 0.0f;
    /// An EnvironmentMap3D id, or 0. With one, the sky is drawn behind the
    /// scene (if `showSky`) and provides the ambient light and reflections
    /// (times `environmentIntensity`) in place of `ambient` and `clearColor`.
    std::uint32_t environment = 0;
    float environmentIntensity = 1.0f;
    bool showSky = true;
    PostProcess3D post;
};

/// The directional light (one per frame).
struct SunLight {
    /// The direction the light travels (from the sun toward the ground).
    Vec3 direction = normalize(Vec3{-0.4f, -1.0f, -0.3f});
    Color color;
    float intensity = 1.0f;
    bool shadows = true;
    /// How far from the camera shadows are drawn, in meters. Smaller is sharper.
    float shadowDistance = 40.0f;
};

/// A light at a point: shining every way, or a spot light when `outerAngle` is set.
struct LocalLight3D {
    Vec3 position;
    Color color;
    float intensity = 1.0f;
    /// Light fades to nothing at this distance.
    float range = 8.0f;
    /// Spot lights: the direction the cone points, and its half-angles in
    /// degrees: full light inside `innerAngle`, fading to none at `outerAngle`.
    /// An `outerAngle` of 0 makes a point light.
    Vec3 direction{0.0f, -1.0f, 0.0f};
    float innerAngle = 0.0f;
    float outerAngle = 0.0f;
    bool shadows = false;
    /// Set by endFrame(): the first of this light's shadow views
    /// (Frame3D::localShadows), or -1. Point lights use six in a row.
    int shadowView = -1;

    [[nodiscard]] bool spot() const { return outerAngle > 0.0f; }
};

/// The surface of a liquid: what is behind it shows through, bent, tinted, and dimmer
/// with depth. Its mesh's texture coordinates are how it flows along the world's X and Z.
/// The software backend blends it evenly instead.
struct Liquid3D {
    /// How many meters one can see into it. 0 hides all behind the surface.
    float clarity = 2.0f;
    /// How much it bends light: 1 as water does, 0 not at all.
    float refraction = 1.0f;
    float ripples = 0.5f;
    /// White edges where it is shallow, and white water where it is fast (0 to 1).
    float shoreFoam = 0.0f;
    float foam = 0.0f;
    /// Seconds, to move the ripples along. Keep it below 10000, where they start over.
    float time = 0.0f;

    friend auto operator<=>(const Liquid3D&, const Liquid3D&) = default;
};

/// How one draw looks.
struct Material3D {
    /// Multiplies the mesh or model color. Alpha below 1 draws the object
    /// blended, after opaque objects.
    Color color;
    /// Textures replace a model's own when set.
    const Texture3D* texture = nullptr;
    const Texture3D* normalTexture = nullptr;
    const Texture3D* metallicRoughnessTexture = nullptr; ///< G: roughness, B: metallic
    const Texture3D* occlusionTexture = nullptr;         ///< R
    const Texture3D* emissiveTexture = nullptr;
    bool unlit = false;
    bool castShadows = true;
    /// Reflectance of non-metals, 0 to 1 (0.5 is typical: 4% at head-on view).
    float specular = 0.5f;
    /// Used for meshes, and for models when `useModelFactors` is false.
    float metallic = 0.0f;
    float roughness = 0.5f;
    Vec3 emissive;
    float normalScale = 1.0f;
    float occlusionStrength = 1.0f;
    float alphaCutoff = 0.0f; ///< see PbrFactors
    bool twoSided = false;
    /// Multiplies texture coordinates, to repeat textures.
    Vec2 uvScale{1.0f, 1.0f};
    /// 0 and up: ground made of layers. Textures are laid on it from above by
    /// the mesh's own x and z (in meters) instead of its texture coordinates,
    /// whose u is the layer's opacity. Layer 0 is opaque; higher ones blend over
    /// lower ones drawn with the same vertices. -1 for everything else.
    int groundLayer = -1;
    /// Ground: lays textures on steep slopes from the side, so that they do not
    /// stretch down cliffs.
    bool groundSides = true;
    /// Set for liquids, which use `color` (deep liquid's), `emissive`, `roughness`, and
    /// `specular` besides, and no textures. Drawn after everything opaque.
    std::optional<Liquid3D> liquid;
    /// Models: keep each part's own metallic, roughness, emissive, and map
    /// strengths from its file. False uses the values above for every part.
    bool useModelFactors = true;
    /// A clip region from Renderer3D::addClipRegion: only the part of the
    /// draw inside it is drawn. 0 draws everything. Clipped draws cast no
    /// shadows (they are views through portals, drawn more than once).
    std::uint32_t clipRegion = 0;
};

/// Everything about a batch's surface besides its instances' colors:
/// texture ids (0 for none) and physically based factors.
struct Surface3D {
    std::uint32_t texture = 0; ///< base color
    std::uint32_t normalTexture = 0;
    std::uint32_t metallicRoughnessTexture = 0;
    std::uint32_t occlusionTexture = 0;
    std::uint32_t emissiveTexture = 0;
    bool unlit = false;
    float specular = 0.5f;
    PbrFactors pbr;
    Vec2 uvScale{1.0f, 1.0f};
    int groundLayer = -1;
    bool groundSides = true;
    std::optional<Liquid3D> liquid;

    friend bool operator==(const Surface3D&, const Surface3D&) = default;
};

/// A convex region of space: the points on the positive side of every plane
/// (Plane::distanceTo >= 0). Used to draw what is seen through a portal.
struct ClipRegion3D {
    std::vector<Plane> planes;
};

/// What the last frame contained, for tests, debugging, and tuning.
struct RenderStats3D {
    std::size_t submitted = 0; ///< draws requested
    std::size_t visible = 0;   ///< draws that passed frustum culling
    std::size_t batches = 0;   ///< instanced draw calls in the main pass
    std::size_t shadowCasters = 0;
    std::size_t lights = 0;      ///< point and spot lights kept
    std::size_t shadowViews = 0; ///< point and spot light shadow views rendered
    std::size_t triangles = 0;   ///< triangles in visible draws
    std::size_t particles = 0;   ///< particle quads drawn (GPU ones estimated)
    std::size_t scattered = 0;   ///< scattered copies in visible draws
};

/// How scattered copies (Instances3D) are drawn.
struct Scatter3D {
    /// Moves all copies together: their matrices are relative to this.
    Mat4 root;
    /// How far a point 1 m above a copy's origin leans at the height of a gust,
    /// in world space. Higher points lean more, the foot stays put.
    Vec3 sway;
    /// Seconds, to move the gusts along.
    float time = 0.0f;
    /// Copies shrink to nothing between these distances from the camera. An end
    /// of 0 draws them at any distance.
    float fadeStart = 0.0f;
    float fadeEnd = 0.0f;
};

/// Draws that share a mesh and material, rendered with one instanced call.
/// Skinned draws share a batch in different poses. A morphed one is a batch of its own,
/// with its morph target weights.
struct Batch3D {
    std::uint32_t mesh = 0;
    /// For a skinned or morphed mesh, each instance's index into Frame3D::palettes (and
    /// morphs). Otherwise empty.
    std::vector<int> palettes;
    Surface3D surface;
    bool transparent = false;
    /// Index into Frame3D::clipRegions plus one; 0 for none.
    std::uint32_t clipRegion = 0;
    std::vector<Instance3D> instances;
    /// Index into Frame3D::scatters for scattered copies (`instances` is then
    /// empty), or -1.
    int scatter = -1;

    [[nodiscard]] bool liquid() const { return surface.liquid.has_value(); }
    [[nodiscard]] bool blended() const { return transparent || surface.groundLayer > 0; }
};

/// Scattered copies in a frame.
struct ScatterDraw3D {
    std::uint32_t instances = 0;
    std::shared_ptr<const std::vector<Instance3D>> copies;
    Scatter3D look;
    /// Multiplies the copies' colors.
    Color tint;
    Vec3 center;
};

/// One shadow map tile of a point or spot light: a spot light has one, a
/// point light six (one per cube face, in the order +X, -X, +Y, -Y, +Z, -Z).
struct ShadowView3D {
    Mat4 viewProjection;
    /// Tile index in the shadow atlas (kShadowAtlasTiles a side).
    int tile = 0;
    std::vector<Batch3D> batches;
};

/// Everything a backend needs to draw one frame. Built by endFrame().
struct Frame3D {
    View3D view;
    SunLight sun;
    Mat4 lightViewProjection;
    std::vector<LocalLight3D> lights;
    std::vector<ShadowView3D> localShadows;
    std::vector<ParticleBatch3D> particles;
    std::vector<Batch3D> batches;       ///< visible: opaque, then liquids, then transparent
    std::vector<Batch3D> shadowBatches; ///< shadow casters inside the sun's view
    /// Joint matrices (model space) of each skinned draw.
    std::vector<std::vector<Mat4>> palettes;
    /// Weights of the mesh's morph targets for each of `palettes`; empty when
    /// none apply. (A rigid mesh that is bent has a palette of one identity.)
    std::vector<std::vector<float>> morphs;
    std::vector<ClipRegion3D> clipRegions;
    std::vector<ScatterDraw3D> scatters;
};

class Renderer3D {
public:
    enum class Backend { None, Gpu, Software };

    /// Most point and spot lights affecting one frame; the nearest to the camera win.
    static constexpr std::size_t kMaxLights = 8;
    /// Point and spot light shadows share an atlas of this many tiles a side
    /// (16 tiles, Quality3D::lightShadowSize pixels a side): a spot light takes one, a point light
    /// six. Lights nearest the camera get theirs first; the rest light without shadows.
    static constexpr int kShadowAtlasTiles = 4;
    /// Most planes in one clip region; extra planes are dropped.
    static constexpr std::size_t kMaxClipPlanes = 12;

    Renderer3D();
    ~Renderer3D();
    Renderer3D(const Renderer3D&) = delete;
    Renderer3D& operator=(const Renderer3D&) = delete;

    /// Draws into the 2D renderer's window: on its GPU device if it has one,
    /// otherwise with the software backend. With a headless 2D renderer this
    /// runs headless too. The 2D renderer must outlive this one.
    bool init(Renderer2D& output);
    /// Creates its own GPU device and renders off screen, for tests and tools.
    /// Returns false (and stays headless) if no GPU is available.
    bool initOffscreen(int width, int height);
    void shutdown();

    [[nodiscard]] Backend backend() const { return m_backendKind; }
    /// "vulkan", "direct3d12", "metal", "software", or "none".
    [[nodiscard]] std::string backendName() const;

    [[nodiscard]] Mesh createMesh(MeshData data);
    /// Gives a mesh other vertices and triangles, or makes it. For shapes that change
    /// all the time: it keeps their memory, here and on the GPU. In return `data` gets
    /// what the mesh had before, to be filled again. Not for skinned or morphed meshes.
    void updateMesh(Mesh& mesh, MeshData& data);
    /// Uploads an image with its smaller mip levels: generated for RGBA8
    /// pixels, or taken from a KTX2 file, which stays compressed on the GPU.
    [[nodiscard]] Texture3D createTexture(const ImageData& image);
    [[nodiscard]] Model createModel(const ModelData& data);
    [[nodiscard]] Instances3D createInstances(std::vector<Instance3D> instances);
    [[nodiscard]] EnvironmentMap3D createEnvironment(std::shared_ptr<const EnvironmentData> data);

    /// Starts collecting a frame.
    void beginFrame(const View3D& view);
    void setSun(const SunLight& sun);
    /// Replaces the view's fog for this frame (a camera under water).
    void setFog(Color color, float density);
    void addLight(const LocalLight3D& light);
    /// Adds particles to this frame (see render/Particles.hpp).
    void drawParticles(ParticleBatch3D batch);
    /// Whether this GPU can simulate particles (ParticleBatch3D::simulation).
    /// The first call compiles the shaders for it.
    [[nodiscard]] bool simulatesParticles();
    /// The particles of one simulation as last drawn, copied back from the GPU.
    /// Waits for it to finish, so only for tests and tools.
    [[nodiscard]] std::vector<ParticleInstance> readParticles(const ParticleStorage& storage);
    /// Adds a clip region for this frame and returns its id for
    /// Material3D::clipRegion. Only the first kMaxClipPlanes planes are kept.
    std::uint32_t addClipRegion(std::vector<Plane> planes);
    void draw(const Mesh& mesh, const Mat4& world, const Material3D& material = {});
    /// Draws every part of a model; `material.color` tints the parts' own colors.
    /// With a `pose` (render/Animation.hpp), animated nodes move their parts,
    /// skinned parts follow their joints, and morph targets bend their meshes;
    /// without, the model is at rest.
    void draw(const Model& model, const Mat4& world, const Material3D& material = {},
              const ModelPose* pose = nullptr);
    /// Draws a copy of a model at rest for every instance. All of them are
    /// culled together, so split wide areas into tiles.
    void drawScattered(const Model& model, const Instances3D& instances, const Scatter3D& look,
                       const Material3D& material = {});
    /// Culls, batches, and stores the frame. Nothing is drawn yet.
    void endFrame();
    /// Draws the stored frame. The runtime calls this from the 2D renderer
    /// (under any 2D sprites and UI); off-screen users call it themselves.
    void render();

    /// The off-screen image of the last render(), as RGBA8 rows top to bottom.
    /// Only for initOffscreen() renderers.
    [[nodiscard]] std::optional<ImageData> readPixels();

    /// Times each GPU pass of later frames. Only for initOffscreen() renderers:
    /// in a window, Renderer2D::setGpuTiming covers 3D and 2D.
    void setGpuTiming(bool on);
    /// The passes of every frame that finished since the last call. With `wait`,
    /// waits until the frames rendered so far have.
    [[nodiscard]] std::vector<std::vector<GpuPassTime>> takeGpuTimes(bool wait = false);

    [[nodiscard]] const RenderStats3D& stats() const { return m_stats; }
    [[nodiscard]] const Frame3D& frame() const { return m_frame; }
    /// How much work to put into pictures. Set it before init() for all of it to apply.
    void setQuality(const Quality3D& quality);
    [[nodiscard]] const Quality3D& quality() const { return m_quality; }
    /// Draws with at most this many pixels along the shorter side, within quality().lines (the
    /// runtime follows the frame rate with it). 0 for quality().lines.
    void setLines(int lines);
    /// The size 3D is drawn at, before it is stretched to outputSize().
    [[nodiscard]] Vec2 sceneSize() const;

    /// Output size in pixels.
    [[nodiscard]] Vec2 outputSize() const;
    /// The camera of the current frame, for picking.
    [[nodiscard]] const View3D& view() const { return m_frame.view; }
    [[nodiscard]] Mat4 viewProjection() const;
    /// Ray from the camera through a pixel of the output.
    [[nodiscard]] Ray screenRay(Vec2 pixel) const;

private:
    friend class Mesh;
    friend class Texture3D;
    friend class EnvironmentMap3D;
    friend class Instances3D;
    void releaseMesh(std::uint32_t id);
    void releaseTexture(std::uint32_t id);
    void releaseEnvironment(std::uint32_t id);
    void releaseInstances(std::uint32_t id);
    /// The surface of a model's part drawn with `material`.
    [[nodiscard]] static Surface3D partSurface(const Model& model, const Model::Part& part,
                                               const Material3D& material);
    void addDraw(std::uint32_t mesh, const Aabb& bounds, std::size_t triangles, const Mat4& world,
                 const Material3D& material, Color tint, const Surface3D& surface, int palette = -1,
                 int scatter = -1);
    [[nodiscard]] Mat4 fitSunShadow() const;

    std::unique_ptr<detail::Backend3D> m_backend;
    /// Off screen only, and only while timing.
    std::unique_ptr<detail::GpuTimer> m_timer;
    SDL_GPUDevice* m_offscreenDevice = nullptr; ///< owned by m_backend
    Backend m_backendKind = Backend::None;
    Renderer2D* m_output = nullptr;
    Vec2 m_offscreenSize{1280.0f, 720.0f};
    std::uint32_t m_nextId = 1;
    std::unique_ptr<detail::DrawList> m_draws;
    Quality3D m_quality;
    Frame3D m_frame;
    RenderStats3D m_stats;
};

} // namespace splitter
