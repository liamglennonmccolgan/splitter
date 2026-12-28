#pragma once
// Components that put an entity into the 3D scene. Each reads the entity's
// Transform3D. All are registered, so they work in scene files and Lua.

#include "splitter/core/Math3D.hpp"

#include <string>

namespace splitter {

class ComponentRegistry;
struct Transform3D;

/// Draws a mesh at the entity's Transform3D.
struct MeshRenderer {
    /// A built-in shape ("cube", "plane", "sphere", "cylinder", "capsule",
    /// "cone"; each about 1 m across) or a model file ("models/tree.glb"). A name after
    /// "#" draws only that node of the file and what hangs from it, with the node's own
    /// origin at the entity ("models/truck.glb#wheel-front-left"), so that parts can move.
    std::string mesh = "cube";
    /// Optional PNG that replaces the model's own texture.
    std::string texture;
    /// Multiplies the model's colors. Alpha below 1 makes it see-through.
    Color color;
    bool castShadows = true;
    /// Ignore lights: draw in flat color (markers, effects, UI in the world).
    bool unlit = false;
    /// Reflectance of non-metals, 0 to 1: 0.5 is typical (4% head-on), 0
    /// has no highlights, 1 is gemstone-bright.
    float specular = 0.5f;
    bool visible = true;
    /// Moves the mesh in the entity's own space, before scaling. For example,
    /// {0, 1, 0} stands the 2 m "capsule" on the entity's position, for
    /// characters whose position is at their feet.
    Vec3 offset;
    /// Physically based surface for built-in shapes (and model files when
    /// `useModelMaterials` is off): 0 metallic is plastic, wood, or stone; 1 is
    /// bare metal. Roughness 0 is a mirror, 1 fully matte.
    float metallic = 0.0f;
    float roughness = 0.5f;
    /// Light the surface gives off (black for none), times `emissiveStrength`.
    Color emissive{0.0f, 0.0f, 0.0f, 1.0f};
    float emissiveStrength = 1.0f;
    /// Optional PNGs that replace the model's own maps: a tangent-space normal
    /// map, a metallic-roughness map (G: roughness, B: metallic, scaling the
    /// values above), an ambient occlusion map (R), and an emissive map.
    std::string normalMap;
    std::string metallicRoughnessMap;
    std::string occlusionMap;
    std::string emissiveMap;
    /// Repeats every texture this many times across each face (tiles on a
    /// floor scaled to 24 m, for example).
    Vec2 uvScale{1.0f, 1.0f};
    /// Model files: use each part's own metallic, roughness, emissive, cutoff,
    /// and two-sidedness from the file. Off, the values here apply to every part.
    bool useModelMaterials = true;
    /// Cuts the surface away where its texture's alpha is below this (leaves,
    /// wire fences). 0 cuts nothing.
    float alphaCutoff = 0.0f;
    /// Seen from both sides.
    bool twoSided = false;
};

/// Makes the entity a 3D camera, looking along its forward (-Z) axis.
/// The first camera found is used.
struct Camera3D {
    /// Orthographic cameras have no perspective: the usual choice for
    /// isometric games and some strategy games.
    bool orthographic = false;
    /// Vertical field of view for perspective cameras. Degrees in data files.
    float fieldOfView = degreesToRadians(60.0f);
    /// World units visible vertically for orthographic cameras.
    float viewHeight = 20.0f;
    float nearPlane = 0.1f;
    float farPlane = 1000.0f;
    Color clearColor{0.45f, 0.58f, 0.75f, 1.0f};
};

/// Light from very far away (the sun or moon), shining along the entity's
/// forward (-Z) axis. Only the first one is used.
struct DirectionalLight {
    Color color{1.0f, 0.96f, 0.9f, 1.0f};
    float intensity = 1.0f;
    bool shadows = true;
    /// How far from the camera shadows reach, in meters. Smaller is sharper.
    float shadowDistance = 40.0f;
};

/// Light from a point (a torch, a lamp) at the entity's position.
struct PointLight {
    Color color{1.0f, 0.8f, 0.6f, 1.0f};
    float intensity = 1.0f;
    float range = 8.0f;
    /// Shadows in every direction (six shadow map tiles; see Renderer3D::kShadowAtlasTiles).
    bool shadows = false;
};

/// A cone of light (a flashlight, a street lamp) along the entity's forward (-Z).
struct SpotLight {
    Color color{1.0f, 0.95f, 0.85f, 1.0f};
    float intensity = 2.0f;
    float range = 12.0f;
    /// Half-angles in degrees: full light inside `innerAngle`, none past `outerAngle`.
    float innerAngle = 20.0f;
    float outerAngle = 30.0f;
    bool shadows = true;
};

/// Scene-wide lighting, sky, and fog. Only the first one is used.
struct Environment {
    /// Sky light that reaches everything, including shadowed areas. Used when
    /// `sky` is "color"; a gradient or image sky lights the scene itself.
    Color ambient{0.35f, 0.38f, 0.45f, 1.0f};
    Color fogColor{0.45f, 0.58f, 0.75f, 1.0f};
    /// 0 for no fog. About 0.02 hides things beyond 150 m.
    float fogDensity = 0.0f;
    /// "color": the camera's clear color behind the scene, `ambient` light.
    /// "gradient": a procedural sky from the colors below, with a sun disk
    /// where the DirectionalLight shines from. "image": `skyImage`, an
    /// equirectangular (360x180 degree) .hdr, .png, or .jpg.
    std::string sky = "color";
    std::string skyImage;
    Color skyZenith{0.2f, 0.38f, 0.75f, 1.0f};
    Color skyHorizon{0.6f, 0.7f, 0.82f, 1.0f};
    Color skyGround{0.25f, 0.23f, 0.2f, 1.0f};
    /// Brightness of the sky's light and reflections (gradient and image skies).
    float skyIntensity = 1.0f;
    /// Turns the sky about the vertical axis, in degrees.
    float skyRotation = 0.0f;
    /// False lights the scene with the sky but shows the clear color behind it.
    bool showSky = true;
    /// The gradient sky's sun disk: diameter in degrees and brightness.
    float sunSize = 2.5f;
    float sunIntensity = 40.0f;
    /// Wind, in meters per second. It bends Foliage (see Foliage::sway).
    Vec3 wind{3.0f, 0.0f, 1.0f};
};

/// How the lit scene becomes the final image. Only the first one is used;
/// without one, these defaults apply.
struct PostProcess {
    /// 2 is one stop brighter, 0.5 one stop darker.
    float exposure = 1.0f;
    /// "neutral" (colors kept, highlights rolled off), "aces" (filmic),
    /// "reinhard", or "none" (clip at white).
    std::string tonemap = "neutral";
    /// Glow around light brighter than `bloomThreshold`; 0 for none.
    float bloom = 0.04f;
    float bloomThreshold = 1.0f;
    /// Darkening of ambient light in creases and corners; 0 for none.
    float ambientOcclusion = 0.6f;
    /// How far occluders count, in meters.
    float aoRadius = 0.5f;
    /// What smooths jagged edges in the finished image: "fxaa" or "none".
    std::string antialiasing = "fxaa";
    /// Samples per pixel along edges: 1 (off), 2, 4, or 8. More keeps thin
    /// lines smoother and costs more memory and time.
    int msaa = 4;
};

/// A screen-facing text label that follows the entity's Transform3D (name
/// plates, health readouts, waypoint markers). It keeps the same pixel size
/// at any distance and hides behind the camera or past `maxDistance`.
struct Label3D {
    std::string text;
    /// Shows the translation with this key, if there is one, instead of `text` (see Localization).
    std::string key;
    std::string font;
    /// Font size in pixels.
    float size = 20.0f;
    Color color;
    std::string align = "center";
    float wrapWidth = 0.0f;
    /// Point above (or around) the entity the label sits on, in meters.
    Vec3 offset{0.0f, 2.0f, 0.0f};
    /// Point of the text's box placed there: {0.5, 1} = centred, just above it.
    Vec2 pivot{0.5f, 1.0f};
    /// Hidden beyond this distance from the camera, in meters. 0 = always shown.
    float maxDistance = 0.0f;
    int layer = 900;
};

/// Registers MeshRenderer, Camera3D, DirectionalLight, PointLight, Environment,
/// Label3D, and the animation components (Animator, BoneAttachment).
void registerRender3DComponents(ComponentRegistry& registry);

/// World-to-camera matrix for a camera at `transform` (scale is ignored).
Mat4 viewMatrix(const Transform3D& transform);
/// Projection for `camera` at the given width / height ratio.
Mat4 projectionMatrix(const Camera3D& camera, float aspect);

} // namespace splitter
