#pragma once
// The editor's model: what is selected, the undo history, play mode, and the
// scene file. It has no UI, so tests, scripts, and coding assistants can
// drive the editor exactly as the panels do, headless.
//
// Every edit ends with commit(), which records the scene (as its canonical
// JSON) when it changed. Undo and redo reload those records, so any change
// the world can express, from any panel or tool, is undoable without
// per-command code.

#include "splitter/core/Math3D.hpp"
#include "splitter/ecs/Entity.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class Game;
class World;

class EditorState {
public:
    /// Edit: the simulation is paused and changes are saved with the scene.
    /// Play and Pause: the game runs (or is paused) on a copy of the scene;
    /// Stop puts the edited scene back.
    enum class Mode { Edit, Play, Pause };

    explicit EditorState(Game& game);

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
    /// True when the committed scene differs from the file on disk.
    [[nodiscard]] bool dirty() const { return m_committed != m_saved; }
    /// Writes the scene to its file in canonical JSON.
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
    /// Loads JSON the editor produced and selects the entity at `selection`.
    bool restore(const std::string& json, std::optional<std::size_t> selection);
    void setSelected(Entity entity);
    [[nodiscard]] std::string uniqueName(std::string_view baseName) const;
    /// A copy of `source` and its descendants, as a new root named `name`.
    Entity copyTree(Entity source, std::string name);
    bool writeFile(std::string_view assetPath, const std::string& json, std::string* error) const;

    struct Record {
        std::string json;
        std::optional<std::size_t> selection;
    };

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
