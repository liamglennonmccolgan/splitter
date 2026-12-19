#include "splitter/editor/EditorState.hpp"

#include "splitter/core/Log.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/scene/Scene.hpp"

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
    }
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
}

void EditorState::setSelected(Entity entity) {
    m_selected = world().alive(entity) ? entity : kNullEntity;
    m_selectedIndex = sceneIndexOf(world(), m_selected);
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

namespace {

/// Gives `to` a copy of each registered component `from` has and `to` lacks.
void addMissingComponents(World& world, Entity from, Entity to) {
    for (const auto& info : world.registry().all()) {
        if (info->name == "Name" || info->name == "Prefab" ||
            info->name.starts_with("LocalTransform") || info->get(world, from) == nullptr ||
            info->get(world, to) != nullptr) {
            continue;
        }
        void* dst = info->getOrAdd(world, to);
        void* src = info->get(world, from); // re-fetch: adding may have moved it
        for (const FieldInfo& field : info->fields) {
            copyField(field, src, dst);
        }
    }
}

/// Moves `from`'s children under `to`, keeping where they sit relative to
/// their parent rather than where they are in the world.
void adoptChildren(World& world, Entity from, Entity to) {
    const std::vector<Entity> children = world.childrenOf(from);
    for (const Entity child : children) {
        if (const auto* local = world.get<LocalTransform3D>(child)) {
            if (auto* t = world.get<Transform3D>(child)) {
                *t = {local->position, local->rotation, local->scale};
            }
        }
        if (const auto* local = world.get<LocalTransform2D>(child)) {
            if (auto* t = world.get<Transform2D>(child)) {
                *t = {local->position, local->rotation, local->scale};
            }
        }
        world.setParent(child, to, false);
    }
    updateTransforms(world, to);
}

} // namespace

Entity EditorState::placePrefab(std::string_view prefabPath, Vec3 position, std::string* error) {
    const Entity e = m_game.spawnPrefab(prefabPath, error);
    if (!e.valid()) {
        return kNullEntity;
    }
    std::string base(world().nameOf(e));
    if (base.empty()) {
        base = std::filesystem::path(std::string(prefabPath)).stem().string();
    }
    world().add<Name>(e, Name{}); // so the instance does not count against its own name
    world().add<Name>(e, Name{uniqueName(base)});
    if (m_game.settings().use3D) {
        Transform3D* t = world().get<Transform3D>(e);
        (t != nullptr ? *t : world().add<Transform3D>(e)).position = position;
    } else {
        Transform2D* t = world().get<Transform2D>(e);
        (t != nullptr ? *t : world().add<Transform2D>(e)).position = {position.x, position.y};
    }
    updateTransforms(world(), e);
    setSelected(e);
    commit();
    return e;
}

bool EditorState::setPrefab(Entity entity, std::string_view prefabPath, std::string* error) {
    if (!world().alive(entity)) {
        return false;
    }
    Entity made = kNullEntity;
    if (!prefabPath.empty()) {
        made = m_game.spawnPrefab(prefabPath, error);
        if (!made.valid()) {
            return false;
        }
    }
    // The children the old prefab made, matched by name in order as loading does.
    if (const Prefab* old = world().get<Prefab>(entity); old != nullptr && !old->path.empty()) {
        if (const Entity oldMade = m_game.spawnPrefab(old->path); oldMade.valid()) {
            std::vector<Entity> mine = world().childrenOf(entity);
            for (const Entity b : world().childrenOf(oldMade)) {
                const std::string_view name = world().nameOf(b);
                for (auto it = mine.begin(); it != mine.end(); ++it) {
                    if (world().nameOf(*it) == name) {
                        world().destroy(*it);
                        mine.erase(it);
                        break;
                    }
                }
            }
            world().destroy(oldMade);
        }
    }
    if (made.valid()) {
        addMissingComponents(world(), made, entity);
        // The prefab's children come first, as loading the saved instance makes them.
        const std::vector<Entity> own = world().childrenOf(entity);
        adoptChildren(world(), made, entity);
        for (const Entity child : own) {
            world().setParent(child, kNullEntity);
            world().setParent(child, entity);
        }
        world().destroy(made);
        if (!world().has<Prefab>(entity)) {
            world().add<Prefab>(entity);
        }
        world().get<Prefab>(entity)->path = std::string(prefabPath);
    } else if (Prefab* prefab = world().get<Prefab>(entity)) {
        prefab->path.clear();
    }
    setSelected(entity);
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
    if (json == m_committed) {
        return;
    }
    m_undo.push_back({std::move(m_committed), m_committedSelection});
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
    m_redo.push_back({m_committed, sceneIndexOf(world(), m_selected)});
    restore(record.json, record.selection);
    return true;
}

bool EditorState::redo() {
    if (!canRedo()) {
        return false;
    }
    Record record = std::move(m_redo.back());
    m_redo.pop_back();
    m_undo.push_back({m_committed, sceneIndexOf(world(), m_selected)});
    restore(record.json, record.selection);
    return true;
}

bool EditorState::restore(const std::string& json, std::optional<std::size_t> selection) {
    m_loading = true;
    std::string error;
    const bool ok = m_game.loadSceneJson(json, {}, &error);
    m_loading = false;
    if (!ok) {
        log::error("Editor cannot restore the scene: {}", error);
        return false;
    }
    setSelected(selection ? entityAtSceneIndex(world(), *selection) : kNullEntity);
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
        m_undo.push_back({std::move(m_committed), selection});
        m_redo.clear();
        m_committed = json;
    }
    m_saved = std::move(json);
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
    if (!writeFile(assetPath, m_committed, error)) {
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
    const bool ok = m_game.loadSceneJson(*text, assetPath, error);
    m_loading = false;
    if (!ok) {
        return false;
    }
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
