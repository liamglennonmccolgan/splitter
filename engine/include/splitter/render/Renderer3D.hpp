#pragma once
// The 3D renderer: meshes, models, a sun with shadows, point lights, fog.
//
// It picks one of three backends at init():
//   - GPU: the SDL GPU API (Vulkan, Direct3D 12, or Metal). Instanced draws,
//     shadow mapping, per-pixel lighting.
//   - Software: SDL_Renderer triangles, sorted back to front, lit per vertex,
//     no shadows. Used when no GPU device is available (CI machines, old
//     drivers), so every game still runs and shows its scene.
//   - None (headless): nothing is drawn, but culling, batching, and stats
//     still happen, so tests can check what would be drawn.

#include "splitter/core/Math3D.hpp"
#include "splitter/render/Mesh.hpp"
#include "splitter/render/Model.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace splitter {

class Renderer2D;
class Renderer3D;

namespace detail {
class Backend3D;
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
    std::shared_ptr<const MeshData> m_data = std::make_shared<MeshData>();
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

private:
    friend class Renderer3D;
    void release();

    Renderer3D* m_owner = nullptr;
    std::uint32_t m_id = 0;
    int m_width = 0;
    int m_height = 0;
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
    Aabb bounds;
    /// Nodes, skins, and clips; null for built-in shapes.
    std::shared_ptr<const ModelRig> rig;
    /// Joint matrices of each skin at rest, for skinned parts drawn without a pose.
    std::vector<std::vector<Mat4>> restPalettes;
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

struct PointLight3D {
    Vec3 position;
    Color color;
    float intensity = 1.0f;
    /// Light fades to nothing at this distance.
    float range = 8.0f;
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
    /// Multiplies texture coordinates, to repeat textures.
    Vec2 uvScale{1.0f, 1.0f};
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

    [[nodiscard]] bool operator<(const Surface3D& other) const;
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
    std::size_t pointLights = 0;
    std::size_t triangles = 0; ///< triangles in visible draws
};

/// One instance in a batch.
struct Instance3D {
    Mat4 world;
    Color color;
};

/// Draws that share a mesh and material, rendered with one instanced call.
/// A skinned draw is a batch of its own, with its joint matrices.
struct Batch3D {
    std::uint32_t mesh = 0;
    /// Index into Frame3D::palettes for a skinned mesh, or -1.
    int palette = -1;
    Surface3D surface;
    bool transparent = false;
    /// Index into Frame3D::clipRegions plus one; 0 for none.
    std::uint32_t clipRegion = 0;
    std::vector<Instance3D> instances;
};

/// Everything a backend needs to draw one frame. Built by endFrame().
struct Frame3D {
    View3D view;
    SunLight sun;
    Mat4 lightViewProjection;
    std::vector<PointLight3D> pointLights;
    std::vector<Batch3D> batches;       ///< visible, opaque first
    std::vector<Batch3D> shadowBatches; ///< shadow casters inside the sun's view
    /// Joint matrices (model space) of each skinned draw.
    std::vector<std::vector<Mat4>> palettes;
    std::vector<ClipRegion3D> clipRegions;
};

class Renderer3D {
public:
    enum class Backend { None, Gpu, Software };

    /// Most point lights affecting one frame; the nearest to the camera win.
    static constexpr std::size_t kMaxPointLights = 8;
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
    [[nodiscard]] Texture3D createTexture(const ImageData& image);
    [[nodiscard]] Model createModel(const ModelData& data);

    /// Starts collecting a frame.
    void beginFrame(const View3D& view);
    void setSun(const SunLight& sun);
    void addPointLight(const PointLight3D& light);
    /// Adds a clip region for this frame and returns its id for
    /// Material3D::clipRegion. Only the first kMaxClipPlanes planes are kept.
    std::uint32_t addClipRegion(std::vector<Plane> planes);
    void draw(const Mesh& mesh, const Mat4& world, const Material3D& material = {});
    /// Draws every part of a model; `material.color` tints the parts' own colors.
    /// With a `pose` (render/Animation.hpp), animated nodes move their parts
    /// and skinned parts follow their joints; without, the model is at rest.
    void draw(const Model& model, const Mat4& world, const Material3D& material = {},
              const ModelPose* pose = nullptr);
    /// Culls, batches, and stores the frame. Nothing is drawn yet.
    void endFrame();
    /// Draws the stored frame. The runtime calls this from the 2D renderer
    /// (under any 2D sprites and UI); off-screen users call it themselves.
    void render();

    /// The off-screen image of the last render(), as RGBA8 rows top to bottom.
    /// Only for initOffscreen() renderers.
    [[nodiscard]] std::optional<ImageData> readPixels();

    [[nodiscard]] const RenderStats3D& stats() const { return m_stats; }
    [[nodiscard]] const Frame3D& frame() const { return m_frame; }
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
    void releaseMesh(std::uint32_t id);
    void releaseTexture(std::uint32_t id);
    void addDraw(std::uint32_t mesh, const Aabb& bounds, std::size_t triangles, const Mat4& world,
                 const Material3D& material, Color tint, const Surface3D& surface,
                 int palette = -1);
    [[nodiscard]] Mat4 fitSunShadow() const;

    struct Draw {
        std::uint32_t mesh = 0;
        Surface3D surface;
        Aabb worldBounds;
        std::size_t triangles = 0;
        Instance3D instance;
        bool castShadows = true;
        int palette = -1;
        std::uint32_t clipRegion = 0;
    };

    std::unique_ptr<detail::Backend3D> m_backend;
    Backend m_backendKind = Backend::None;
    Renderer2D* m_output = nullptr;
    Vec2 m_offscreenSize{1280.0f, 720.0f};
    std::uint32_t m_nextId = 1;
    std::vector<Draw> m_draws;
    /// Joint matrices of this frame's skinned draws (Draw::palette indexes it).
    std::vector<std::vector<Mat4>> m_palettes;
    Frame3D m_frame;
    RenderStats3D m_stats;
};

} // namespace splitter
