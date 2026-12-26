#pragma once
// The editor's model: what is selected, the undo history, play mode, and the
// scene file. It has no UI, so tests, scripts, and coding assistants can
// drive the editor exactly as the panels do, headless.
//
// Every edit ends with commit(), which records the scene (as its canonical
// JSON) when it changed. Undo and redo reload those records, so any change
// the world can express, from any panel or tool, is undoable without
// per-command code.

#include "splitter/assets/AssetManager.hpp"
#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"
#include "splitter/render/Particles.hpp"
#include "splitter/terrain/TerrainData.hpp"

#include <cstddef>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class Game;
class World;

/// How the Scatter brush places prefabs.
struct ScatterSettings {
    std::string prefab;
    /// Copies stand at least this far apart.
    float spacing = 3.0f;
    /// Smallest and largest size, times the prefab's own.
    Vec2 scale{0.8f, 1.2f};
    bool randomTurn = true;
    /// 0 stands straight up, 1 square to the ground.
    float align = 0.0f;
    /// Meters along its up side: below 0 sinks it in.
    float offset = 0.0f;
    /// Nothing is placed on steeper ground (radians).
    float maxSlope = degreesToRadians(45.0f);
};

/// A particle effect to start a new one from.
struct ParticleEffectPreset {
    std::string name;
    ParticleEffect effect;
};
/// The starting points the editor offers, the plainest first.
const std::vector<ParticleEffectPreset>& particleEffectPresets();

class EditorState {
public:
    /// Edit: the simulation is paused and changes are saved with the scene.
    /// Play and Pause: the game runs (or is paused) on a copy of the scene;
    /// Stop puts the edited scene back.
    enum class Mode { Edit, Play, Pause };

    explicit EditorState(Game& game);
    ~EditorState();
    EditorState(const EditorState&) = delete;
    EditorState& operator=(const EditorState&) = delete;

    // --- Play mode --------------------------------------------------------------------
    [[nodiscard]] Mode mode() const { return m_mode; }
    [[nodiscard]] bool playing() const { return m_mode != Mode::Edit; }
    /// From Edit, starts the game on a copy of the scene. From Pause, resumes.
    void play();
    /// From Play, freezes the game (it can still be inspected and changed).
    void pause();
    /// Back to Edit, restoring the scene as it was when Play was pressed.
    void stop();
    /// In Pause, runs exactly one simulation step.
    void step();
    /// Whether the next fixed step should run. Used by the Editor's GameTool hook.
    bool takeSimulationStep();

    // --- Selection --------------------------------------------------------------------
    [[nodiscard]] Entity selected() const { return m_selected; }
    void select(Entity entity);

    // --- Spline points ----------------------------------------------------------------
    /// What is selected of a spline point: the point, or one of its Bezier handles.
    enum class SplinePart { Point, HandleIn, HandleOut };
    /// The selected point of the selected entity's Spline, if any.
    [[nodiscard]] std::optional<std::size_t> splinePoint() const;
    [[nodiscard]] SplinePart splinePart() const { return m_splinePart; }
    /// nullopt goes back to the entity as a whole.
    void selectSplinePoint(std::optional<std::size_t> index, SplinePart part = SplinePart::Point);
    /// Adds a point at a world position: before the first point if that one is
    /// selected (and the path is open), else after the last. Selects it and commits.
    bool addSplinePoint(Vec3 worldPosition);
    /// Adds a point on the path at a curve parameter (see SplineSample) and
    /// selects it and commits.
    bool splitSpline(float parameter);
    /// Removes the selected point, selects the one before it, and commits.
    bool removeSplinePoint();
    /// Moves the selected point or handle to a world position. Moving one
    /// handle turns the other to stay opposite, unless `breakHandles`. Call
    /// commit() when the drag ends.
    bool moveSplinePoint(Vec3 worldPosition, bool breakHandles = false);
    /// The world position of the selected point or handle.
    [[nodiscard]] std::optional<Vec3> splinePointPosition() const;

    // --- Terrain ----------------------------------------------------------------------
    /// Changes the file of a terrain (`entity` is it, or one of its layers or
    /// foliage) in memory. Call commit() when the stroke ends; save() writes
    /// it. False in play mode, or if there is no terrain.
    bool editTerrain(Entity entity, const std::function<void(TerrainData&)>& change);
    /// Writes a flat terrain file and adds an entity that shows it. kNullEntity
    /// if there is a file already or it cannot be written.
    Entity createTerrain(std::string_view assetPath, int cellsX, int cellsZ, float cellSize,
                         Vec3 position = {}, std::string* error = nullptr);
    /// Reads an image from the game's assets into a terrain's heights (black
    /// and white are `low` and `high` meters) or, with a mask's name, that mask
    /// (0 to 1), stretched to fit. Commits.
    bool importTerrainImage(Entity entity, std::string_view imagePath, std::string_view mask,
                            float low, float high, std::string* error = nullptr);

    /// The surface straight above or below a point: its position and normal.
    using Surface = std::function<std::optional<std::pair<Vec3, Vec3>>(Vec3 point)>;
    /// Places prefabs at random within a circle, where there is room and
    /// `surface` finds something to stand on. They are ordinary entities, kept
    /// under one named after the prefab. Returns how many; call commit() when
    /// the stroke ends.
    int scatter(const ScatterSettings& settings, Vec3 center, float radius, const Surface& surface);
    /// Removes the copies scatter() placed within a circle seen from above.
    int eraseScattered(std::string_view prefab, Vec3 center, float radius);
    /// The entity scatter() keeps a prefab's copies under, or kNullEntity.
    [[nodiscard]] Entity scatterGroup(std::string_view prefab) const;

    // --- Particle effects -------------------------------------------------------------
    /// The effect in a *.particles.json file as edited so far, or nullptr if it
    /// cannot be read.
    [[nodiscard]] std::shared_ptr<const ParticleEffect> effect(std::string_view assetPath) const;
    /// Changes an effect in memory, everywhere it plays. Call commit() when the
    /// edit ends; save() or saveEffects() writes it. Unlike the scene, an effect
    /// can be changed in play mode and stays changed: Stop makes that one undo step.
    bool editEffect(std::string_view assetPath, const std::function<void(ParticleEffect&)>& change);
    /// Writes a new effect file. False if there is one already or it cannot be written.
    bool createEffect(std::string_view assetPath, const ParticleEffect& effect,
                      std::string* error = nullptr);
    /// Adds an entity that plays an effect (see createEntity).
    Entity createEmitter(std::string_view effectPath, Vec3 position = {});
    /// Whether an effect differs from its file.
    [[nodiscard]] bool effectDirty(std::string_view assetPath) const;
    /// Writes the effects that changed, and nothing else. Works in play mode too.
    bool saveEffects(std::string* error = nullptr);

    // --- Editing ----------------------------------------------------------------------
    /// A new entity named after `baseName` (made unique), with a Transform2D or
    /// Transform3D to match the game, at `position`. With a `parent`, it is
    /// that entity's last child and `position` is relative to it. Selects it
    /// and commits.
    Entity createEntity(std::string_view baseName = "entity", Vec3 position = {},
                        Entity parent = kNullEntity);
    /// Copies the entity, its registered components, and its children (copied
    /// the same way) under the same parent, with a unique name.
    Entity duplicate(Entity entity);
    /// Destroys the entity and its children.
    void destroy(Entity entity);
    /// Moves `child` under `parent` (kNullEntity: to the top level), keeping
    /// it where it is in the world. False if that would put an entity inside
    /// itself or nothing changes.
    bool setParent(Entity child, Entity parent);
    /// Adds a registered component (by name) with default values. A Spline
    /// starts with two points, so there is something to see and drag.
    bool addComponent(Entity entity, std::string_view component);
    bool removeComponent(Entity entity, std::string_view component);
    void rename(Entity entity, std::string_view name);
    /// Records the world as an undo step if it changed since the last commit.
    /// Call after any direct change (an inspector field, a gizmo drag). Does
    /// nothing in play mode, where changes are thrown away on Stop.
    void commit();
    bool undo();
    bool redo();
    [[nodiscard]] bool canUndo() const { return !m_undo.empty() && !playing(); }
    [[nodiscard]] bool canRedo() const { return !m_redo.empty() && !playing(); }

    // --- Scene files ------------------------------------------------------------------
    /// The open scene's asset path (empty if none).
    [[nodiscard]] const std::string& scenePath() const;
    /// True when the committed scene, a terrain, or an effect differs from its file on disk.
    [[nodiscard]] bool dirty() const;
    /// Writes the scene to its file in canonical JSON, and the terrains and effects that changed.
    bool save(std::string* error = nullptr);
    /// Writes the scene to a new asset path and makes it the open scene.
    bool saveAs(std::string_view assetPath, std::string* error = nullptr);
    /// Opens a scene file, clearing the undo history.
    bool open(std::string_view assetPath, std::string* error = nullptr);
    /// Creates a scene file with a camera (and a sun, in 3D games) and opens it.
    bool newScene(std::string_view assetPath, std::string* error = nullptr);

    /// The scene as it would be saved now.
    [[nodiscard]] std::string sceneJson() const;
    /// Called by the Editor when the game (re)loads a scene, so a change made
    /// on disk (by a person or a tool) becomes an undoable step.
    void onSceneLoaded();

    [[nodiscard]] Game& game() { return m_game; }
    [[nodiscard]] World& world();

private:
    void setSelected(Entity entity);
    [[nodiscard]] std::string uniqueName(std::string_view baseName) const;
    /// A copy of `source` and its descendants, as a new root named `name`.
    Entity copyTree(Entity source, std::string name);
    bool writeFile(std::string_view assetPath, const std::string& json, std::string* error) const;

    /// Terrain files changed in the editor so far, by path. Copies share what is
    /// the same, so keeping one per undo step is cheap.
    using Terrains = std::map<std::string, TerrainData, std::less<>>;
    /// The text of the particle effects changed in the editor so far, by path.
    using Effects = std::map<std::string, std::string, std::less<>>;
    struct Record {
        std::string json;
        std::optional<std::size_t> selection;
        Terrains terrains;
        Effects effects;
    };
    /// Loads JSON the editor produced and selects the entity at its selection.
    bool restore(const Record& record);
    /// The tracked terrains as they are now.
    [[nodiscard]] Terrains currentTerrains() const;
    /// Starts keeping undo steps for a terrain file, from its contents now.
    void trackTerrain(const std::string& path);
    bool saveTerrains(std::string* error);
    /// The tracked effects as they are now.
    [[nodiscard]] Effects currentEffects() const;
    /// Starts keeping undo steps for an effect file. False if it cannot be read.
    bool trackEffect(const std::string& path);
    /// Plays the effects as an undo step has them.
    void useEffects(const Effects& effects);
    /// Another program changed the file of a tracked effect.
    void onEffectFile(const std::string& path);
    void forgetEffects();

    Game& m_game;
    Mode m_mode = Mode::Edit;
    bool m_stepOnce = false;
    bool m_loading = false;
    std::optional<std::size_t> m_splinePoint;
    SplinePart m_splinePart = SplinePart::Point;
    Entity m_selected = kNullEntity;
    /// m_selected's sceneIndexOf, which survives reloads that change handles.
    std::optional<std::size_t> m_selectedIndex;
    /// The selection while m_committed is current, stored with it in undo records.
    std::optional<std::size_t> m_committedSelection;
    std::string m_committed;
    std::string m_saved;
    Terrains m_committedTerrains;
    Terrains m_savedTerrains;
    Effects m_committedEffects;
    Effects m_savedEffects;
    std::vector<AssetManager::WatchId> m_effectWatches;
    std::minstd_rand m_random;
    std::string m_playSnapshot;
    std::optional<std::size_t> m_playSelection;
    std::vector<Record> m_undo;
    std::vector<Record> m_redo;
};

/// The position of an entity in saved scene files (entities that would not be
/// saved are skipped), or nullopt. Stable across save and reload.
std::optional<std::size_t> sceneIndexOf(const World& world, Entity entity);
/// The entity at a position from sceneIndexOf, or kNullEntity.
Entity entityAtSceneIndex(const World& world, std::size_t index);

} // namespace splitter
