#include "splitter/editor/EditorState.hpp"

#include "splitter/core/Log.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/fluid/Fluid.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/scene/Scene.hpp"
#include "splitter/spline/SplineSystem.hpp"
#include "splitter/terrain/TerrainSystem.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <utility>

namespace splitter {

namespace {

/// Undo steps kept; older ones are dropped. Each is one scene's JSON.
constexpr std::size_t kMaxUndo = 200;

/// Whether scene::save writes this entity: a child always (it is part of its
/// parent's tree); a root if it has a name, a registered component, or children.
bool isSaved(World& world, Entity e) {
    if (!world.nameOf(e).empty() || world.parentOf(e).valid() || !world.childrenOf(e).empty()) {
        return true;
    }
    for (const auto& info : world.registry().all()) {
        if (info->name != "Name" && info->get(world, e) != nullptr) {
            return true;
        }
    }
    return false;
}

/// Saved entities in file order: each root, then its children, depth first.
void addInFileOrder(World& world, Entity e, std::vector<Entity>& out) {
    out.push_back(e);
    for (const Entity child : world.childrenOf(e)) {
        addInFileOrder(world, child, out);
    }
}

std::vector<Entity> fileOrder(World& world) {
    std::vector<Entity> order;
    for (const Entity e : world.entities()) {
        if (!world.parentOf(e).valid() && isSaved(world, e)) {
            addInFileOrder(world, e, order);
        }
    }
    return order;
}

void copyField(const FieldInfo& field, void* from, void* to) {
    switch (field.type) {
    case FieldType::Bool:
        field.get<bool>(to) = field.get<bool>(from);
        break;
    case FieldType::Int:
        field.get<int>(to) = field.get<int>(from);
        break;
    case FieldType::Float:
    case FieldType::Angle:
        field.get<float>(to) = field.get<float>(from);
        break;
    case FieldType::String:
        field.get<std::string>(to) = field.get<std::string>(from);
        break;
    case FieldType::StringList:
        field.get<std::vector<std::string>>(to) = field.get<std::vector<std::string>>(from);
        break;
    case FieldType::Vec2:
        field.get<Vec2>(to) = field.get<Vec2>(from);
        break;
    case FieldType::Vec3:
        field.get<Vec3>(to) = field.get<Vec3>(from);
        break;
    case FieldType::Rotation:
        field.get<Quat>(to) = field.get<Quat>(from);
        break;
    case FieldType::Color:
        field.get<Color>(to) = field.get<Color>(from);
        break;
    case FieldType::Rect:
        field.get<Rect>(to) = field.get<Rect>(from);
        break;
    case FieldType::FloatList:
    case FieldType::AngleList:
        field.get<std::vector<float>>(to) = field.get<std::vector<float>>(from);
        break;
    case FieldType::Vec2List:
        field.get<std::vector<Vec2>>(to) = field.get<std::vector<Vec2>>(from);
        break;
    case FieldType::Vec3List:
        field.get<std::vector<Vec3>>(to) = field.get<std::vector<Vec3>>(from);
        break;
    case FieldType::Named:
        field.get<NamedValues>(to) = field.get<NamedValues>(from);
        break;
    }
}

bool sameVersion(const std::pair<const std::string, TerrainData>& a,
                 const std::pair<const std::string, TerrainData>& b) {
    return a.first == b.first && a.second.version() == b.second.version();
}

std::string sceneWithCamera(bool use3D) {
    if (use3D) {
        return R"({
  "entities": [
    {
      "name": "camera",
      "Transform3D": {"position": {"x": 0.0, "y": 6.0, "z": 10.0}, "rotation": {"x": -30.0, "y": 0.0, "z": 0.0}},
      "Camera3D": {}
    },
    {
      "name": "sun",
      "Transform3D": {"rotation": {"x": -50.0, "y": 30.0, "z": 0.0}},
      "DirectionalLight": {}
    }
  ]
}
)";
    }
    return R"({
  "entities": [
    {"name": "camera", "Transform2D": {}, "Camera2D": {}}
  ]
}
)";
}

} // namespace

std::optional<std::size_t> sceneIndexOf(const World& constWorld, Entity entity) {
    World& world = const_cast<World&>(constWorld);
    const auto order = fileOrder(world);
    for (std::size_t i = 0; i < order.size(); ++i) {
        if (order[i] == entity) {
            return i;
        }
    }
    return std::nullopt;
}

Entity entityAtSceneIndex(const World& constWorld, std::size_t index) {
    World& world = const_cast<World&>(constWorld);
    const auto order = fileOrder(world);
    return index < order.size() ? order[index] : kNullEntity;
}

EditorState::EditorState(Game& game) : m_game(game) {
    m_committed = sceneJson();
    m_saved = m_committed;
}

EditorState::~EditorState() {
    forgetEffects();
}

World& EditorState::world() {
    return m_game.world();
}

std::string EditorState::sceneJson() const {
    return scene::save(m_game.world(), m_game.prefabReader());
}

const std::string& EditorState::scenePath() const {
    return m_game.currentScene();
}

// --- Play mode ----------------------------------------------------------------------------

void EditorState::play() {
    if (m_mode == Mode::Pause) {
        m_mode = Mode::Play;
        return;
    }
    if (m_mode != Mode::Edit) {
        return;
    }
    commit();
    m_playSnapshot = sceneJson();
    m_playSelection = sceneIndexOf(world(), m_selected);
    m_mode = Mode::Play;
    log::info("Play");
}

void EditorState::pause() {
    if (m_mode == Mode::Play) {
        m_mode = Mode::Pause;
    }
}

void EditorState::stop() {
    if (m_mode == Mode::Edit) {
        return;
    }
    m_mode = Mode::Edit;
    m_stepOnce = false;
    m_game.mixer().stopAll();
    m_game.setMouseCaptured(false);
    m_loading = true;
    m_game.loadSceneJson(m_playSnapshot);
    m_loading = false;
    setSelected(m_playSelection ? entityAtSceneIndex(world(), *m_playSelection) : kNullEntity);
    m_committed = sceneJson();
    commit(); // effects changed while playing
    log::info("Stop: scene restored");
}

void EditorState::step() {
    if (m_mode == Mode::Play) {
        m_mode = Mode::Pause;
    }
    if (m_mode == Mode::Pause) {
        m_stepOnce = true;
    }
}

bool EditorState::takeSimulationStep() {
    if (m_mode == Mode::Play) {
        return true;
    }
    if (m_stepOnce) {
        m_stepOnce = false;
        return true;
    }
    return false;
}

// --- Selection and editing ------------------------------------------------------------------

void EditorState::select(Entity entity) {
    setSelected(entity);
    if (!playing()) {
        // Undoing the next change comes back to what was selected before it.
        m_committedSelection = m_selectedIndex;
    }
}

void EditorState::setSelected(Entity entity) {
    m_selected = world().alive(entity) ? entity : kNullEntity;
    const auto index = sceneIndexOf(world(), m_selected);
    if (index != m_selectedIndex) {
        // Kept when undo reloads the scene and selects the same entity again.
        selectSplinePoint(std::nullopt);
    }
    m_selectedIndex = index;
}

// --- Spline points --------------------------------------------------------------------------

std::optional<std::size_t> EditorState::splinePoint() const {
    const auto* s = m_game.world().get<Spline>(m_selected);
    return s != nullptr && m_splinePoint && *m_splinePoint < s->points.size() ? m_splinePoint
                                                                              : std::nullopt;
}

void EditorState::selectSplinePoint(std::optional<std::size_t> index, SplinePart part) {
    m_splinePoint = index;
    m_splinePart = part;
}

bool EditorState::addSplinePoint(Vec3 worldPosition) {
    auto* s = world().get<Spline>(m_selected);
    if (s == nullptr) {
        return false;
    }
    const Vec3 local =
        transformPoint(inverse(worldTransform3D(world(), m_selected).matrix()), worldPosition);
    const bool atStart = !s->closed && s->points.size() > 1 && splinePoint() == std::size_t{0};
    const std::size_t index = atStart ? 0 : s->points.size();
    spline::insertPoint(*s, index, local);
    selectSplinePoint(index);
    commit();
    return true;
}

bool EditorState::splitSpline(float parameter) {
    auto* s = world().get<Spline>(m_selected);
    if (s == nullptr || s->points.size() < 2) {
        return false;
    }
    selectSplinePoint(spline::splitAt(*s, parameter));
    commit();
    return true;
}

bool EditorState::removeSplinePoint() {
    const auto index = splinePoint();
    if (!index) {
        return false;
    }
    auto& s = *world().get<Spline>(m_selected);
    spline::removePoint(s, *index);
    selectSplinePoint(s.points.empty() ? std::nullopt
                                       : std::optional(*index > 0 ? *index - 1 : *index));
    commit();
    return true;
}

bool EditorState::moveSplinePoint(Vec3 worldPosition, bool breakHandles) {
    const auto index = splinePoint();
    if (!index) {
        return false;
    }
    auto& s = *world().get<Spline>(m_selected);
    const Vec3 local =
        transformPoint(inverse(worldTransform3D(world(), m_selected).matrix()), worldPosition);
    if (m_splinePart == SplinePart::Point) {
        s.points[*index] = local;
        return true;
    }
    if (spline::pointMode(s, *index) != spline::PointMode::Bezier) {
        return false;
    }
    spline::Handles handles = spline::handles(s, *index);
    const bool in = m_splinePart == SplinePart::HandleIn;
    Vec3& moved = in ? handles.in : handles.out;
    Vec3& other = in ? handles.out : handles.in;
    moved = local - s.points[*index];
    if (!breakHandles && lengthSquared(moved) > 0.0f) {
        other = normalize(moved) * -length(other);
    }
    spline::setHandles(s, *index, handles);
    return true;
}

std::optional<Vec3> EditorState::splinePointPosition() const {
    const auto index = splinePoint();
    if (!index) {
        return std::nullopt;
    }
    const auto& s = *m_game.world().get<Spline>(m_selected);
    Vec3 local = s.points[*index];
    if (m_splinePart != SplinePart::Point) {
        const spline::Handles handles = spline::handles(s, *index);
        local += m_splinePart == SplinePart::HandleIn ? handles.in : handles.out;
    }
    return transformPoint(worldTransform3D(m_game.world(), m_selected).matrix(), local);
}

std::string EditorState::uniqueName(std::string_view baseName) const {
    std::string base(baseName.empty() ? "entity" : baseName);
    // "crate 2" duplicates as "crate 3", not "crate 2 2".
    if (const auto space = base.rfind(' ');
        space != std::string::npos && space + 1 < base.size() &&
        base.find_first_not_of("0123456789", space + 1) == std::string::npos) {
        base.resize(space);
    }
    if (m_game.world().findByName(base) == kNullEntity) {
        return base;
    }
    for (int n = 2;; ++n) {
        std::string candidate = base + " " + std::to_string(n);
        if (m_game.world().findByName(candidate) == kNullEntity) {
            return candidate;
        }
    }
}

Entity EditorState::createEntity(std::string_view baseName, Vec3 position, Entity parent) {
    const Entity e = world().create(uniqueName(baseName));
    if (m_game.settings().use3D) {
        world().add<Transform3D>(e).position = position;
    } else {
        world().add<Transform2D>(e).position = {position.x, position.y};
    }
    if (world().alive(parent)) {
        world().setParent(e, parent, false); // `position` is relative to the parent
        updateTransforms(world(), parent);
    }
    setSelected(e);
    commit();
    return e;
}

Entity EditorState::copyTree(Entity source, std::string name) {
    const Entity copy = name.empty() ? world().create() : world().create(std::move(name));
    for (const auto& info : world().registry().all()) {
        if (info->name == "Name" || info->name.starts_with("LocalTransform") ||
            info->get(world(), source) == nullptr) {
            continue;
        }
        void* to = info->getOrAdd(world(), copy);
        // Re-fetch the source: adding to its pool may have moved it.
        void* from = info->get(world(), source);
        for (const FieldInfo& field : info->fields) {
            copyField(field, from, to);
        }
    }
    // Copy: the copies' setParent calls must not disturb the list being read.
    const std::vector<Entity> children = world().childrenOf(source);
    for (const Entity child : children) {
        const Entity childCopy = copyTree(child, std::string(world().nameOf(child)));
        world().setParent(childCopy, copy);
    }
    return copy;
}

Entity EditorState::duplicate(Entity source) {
    if (!world().alive(source)) {
        return kNullEntity;
    }
    updateTransforms(world());
    const Entity copy = copyTree(source, uniqueName(world().nameOf(source)));
    if (const Entity parent = world().parentOf(source); parent.valid()) {
        world().setParent(copy, parent);
    }
    setSelected(copy);
    commit();
    return copy;
}

bool EditorState::setParent(Entity child, Entity parent) {
    if (!world().alive(child) || world().parentOf(child) == parent) {
        return false;
    }
    updateTransforms(world()); // reparent from where things are now
    if (!world().setParent(child, parent)) {
        return false;
    }
    setSelected(m_selected); // file positions change with the tree
    commit();
    return true;
}

void EditorState::destroy(Entity entity) {
    if (!world().alive(entity)) {
        return;
    }
    world().destroy(entity);
    if (m_selected == entity) {
        setSelected(kNullEntity);
    }
    setSelected(m_selected); // positions after the removed entity shift down
    commit();
}

bool EditorState::addComponent(Entity entity, std::string_view component) {
    const ComponentInfo* info = world().registry().find(component);
    if (info == nullptr || !world().alive(entity) || info->name == "Name" ||
        info->name.starts_with("LocalTransform")) {
        return false;
    }
    info->getOrAdd(world(), entity);
    if (auto* s = world().get<Spline>(entity);
        s != nullptr && info->name == "Spline" && s->points.empty()) {
        s->points = {Vec3{}, Vec3{4.0f, 0.0f, 0.0f}};
    }
    if ((info->name == "Fluid" || info->name == "Water") && !world().has<LiquidSurface>(entity)) {
        world().add<LiquidSurface>(entity); // or there would be nothing to see
    }
    if (auto* fluid = world().get<Fluid>(entity);
        fluid != nullptr && info->name == "Fluid" && fluid->size == Vec3{}) {
        fluid->size = {1.0f, 1.0f, 1.0f};
    }
    commit();
    return true;
}

bool EditorState::removeComponent(Entity entity, std::string_view component) {
    const ComponentInfo* info = world().registry().find(component);
    if (info == nullptr || !world().alive(entity) || info->get(world(), entity) == nullptr ||
        info->name.starts_with("LocalTransform")) {
        return false;
    }
    info->remove(world(), entity);
    commit();
    return true;
}

void EditorState::rename(Entity entity, std::string_view name) {
    if (!world().alive(entity)) {
        return;
    }
    if (name.empty()) {
        world().remove<Name>(entity);
    } else if (Name* existing = world().get<Name>(entity)) {
        existing->value = std::string(name);
    } else {
        world().add<Name>(entity, Name{std::string(name)});
    }
    commit();
}

void EditorState::commit() {
    if (playing()) {
        return;
    }
    std::string json = sceneJson();
    Terrains terrains = currentTerrains();
    Effects effects = currentEffects();
    m_selectedIndex = sceneIndexOf(world(), m_selected); // saving may put copies in order
    if (json == m_committed && std::ranges::equal(terrains, m_committedTerrains, sameVersion) &&
        effects == m_committedEffects) {
        return;
    }
    m_undo.push_back({std::move(m_committed), m_committedSelection, std::move(m_committedTerrains),
                      std::move(m_committedEffects)});
    m_committedTerrains = std::move(terrains);
    m_committedEffects = std::move(effects);
    if (m_undo.size() > kMaxUndo) {
        m_undo.erase(m_undo.begin());
    }
    m_redo.clear();
    m_committed = std::move(json);
    m_committedSelection = m_selectedIndex;
}

bool EditorState::undo() {
    if (!canUndo()) {
        return false;
    }
    Record record = std::move(m_undo.back());
    m_undo.pop_back();
    m_redo.push_back(
        {m_committed, sceneIndexOf(world(), m_selected), m_committedTerrains, m_committedEffects});
    restore(record);
    return true;
}

bool EditorState::redo() {
    if (!canRedo()) {
        return false;
    }
    Record record = std::move(m_redo.back());
    m_redo.pop_back();
    m_undo.push_back(
        {m_committed, sceneIndexOf(world(), m_selected), m_committedTerrains, m_committedEffects});
    restore(record);
    return true;
}

bool EditorState::restore(const Record& record) {
    useEffects(record.effects);
    if (record.json == m_committed && sceneJson() == m_committed &&
        std::ranges::equal(record.terrains, m_committedTerrains, sameVersion)) {
        // Only effects differ. Loading the scene again would wipe their particles.
        setSelected(record.selection ? entityAtSceneIndex(world(), *record.selection)
                                     : kNullEntity);
        m_committedSelection = m_selectedIndex;
        return true;
    }
    for (const auto& [path, data] : record.terrains) {
        m_game.terrains().setFile(path, data);
    }
    m_committedTerrains = record.terrains;
    m_loading = true;
    std::string error;
    const bool ok = m_game.loadSceneJson(record.json, {}, &error);
    m_loading = false;
    if (!ok) {
        log::error("Editor cannot restore the scene: {}", error);
        return false;
    }
    setSelected(record.selection ? entityAtSceneIndex(world(), *record.selection) : kNullEntity);
    m_committed = sceneJson();
    m_committedSelection = m_selectedIndex;
    return true;
}

void EditorState::onSceneLoaded() {
    if (m_loading || playing()) {
        return;
    }
    // Loaded by the game (hot reload after a save or an outside edit): keep the
    // selection by position, and make any outside change an undoable step.
    const auto selection = m_selectedIndex;
    setSelected(selection ? entityAtSceneIndex(world(), *selection) : kNullEntity);
    std::string json = sceneJson();
    if (json != m_committed) {
        m_undo.push_back(
            {std::move(m_committed), selection, m_committedTerrains, m_committedEffects});
        m_redo.clear();
        m_committed = json;
    }
    m_saved = std::move(json);
}

bool EditorState::dirty() const {
    return m_committed != m_saved || m_committedEffects != m_savedEffects ||
           !std::ranges::equal(m_committedTerrains, m_savedTerrains, sameVersion);
}

// --- Files --------------------------------------------------------------------------------

bool EditorState::writeFile(std::string_view assetPath, const std::string& json,
                            std::string* error) const {
    const std::filesystem::path file(m_game.assets().resolve(assetPath));
    std::error_code ec;
    if (file.has_parent_path()) {
        std::filesystem::create_directories(file.parent_path(), ec);
    }
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out << json;
    if (!out) {
        if (error != nullptr) {
            *error = "cannot write " + file.generic_string();
        }
        return false;
    }
    return true;
}

bool EditorState::save(std::string* error) {
    if (scenePath().empty()) {
        if (error != nullptr) {
            *error = "the scene has no file yet: use Save As";
        }
        return false;
    }
    return saveAs(scenePath(), error);
}

bool EditorState::saveAs(std::string_view assetPath, std::string* error) {
    if (playing()) {
        if (error != nullptr) {
            *error = "stop play mode before saving";
        }
        return false;
    }
    commit();
    if (!saveTerrains(error) || !saveEffects(error) || !writeFile(assetPath, m_committed, error)) {
        return false;
    }
    m_saved = m_committed;
    if (assetPath != scenePath()) {
        // Switch the open scene (and its hot-reload watch) to the new file.
        m_loading = true;
        m_game.loadSceneJson(m_committed, assetPath);
        m_loading = false;
        setSelected(m_committedSelection ? entityAtSceneIndex(world(), *m_committedSelection)
                                         : kNullEntity);
    }
    log::info("Saved scene '{}'", assetPath);
    return true;
}

bool EditorState::open(std::string_view assetPath, std::string* error) {
    if (playing()) {
        stop();
    }
    const auto text = m_game.assets().readText(assetPath);
    if (!text) {
        if (error != nullptr) {
            *error = "cannot read " + m_game.assets().resolve(assetPath);
        }
        return false;
    }
    m_loading = true;
    m_game.terrains().reload(); // unsaved changes go
    m_game.particles().releaseEffects();
    const bool ok = m_game.loadSceneJson(*text, assetPath, error);
    m_loading = false;
    if (!ok) {
        for (const auto& [path, data] : m_committedTerrains) {
            m_game.terrains().setFile(path, data); // the open scene stays as it was
        }
        useEffects(m_committedEffects);
        return false;
    }
    m_committedTerrains.clear();
    m_savedTerrains.clear();
    forgetEffects();
    m_undo.clear();
    m_redo.clear();
    setSelected(kNullEntity);
    m_committedSelection.reset();
    m_committed = sceneJson();
    m_saved = m_committed;
    return true;
}

bool EditorState::newScene(std::string_view assetPath, std::string* error) {
    if (!writeFile(assetPath, sceneWithCamera(m_game.settings().use3D), error)) {
        return false;
    }
    return open(assetPath, error);
}

} // namespace splitter
