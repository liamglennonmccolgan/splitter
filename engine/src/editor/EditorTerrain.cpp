// EditorState's terrain files, with their undo history, and scattering prefabs.
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/editor/EditorState.hpp"
#include "splitter/physics/Physics.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/scene/Scene.hpp"
#include "splitter/terrain/TerrainFile.hpp"
#include "splitter/terrain/TerrainSystem.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <format>

namespace splitter {

namespace {

bool fail(std::string* error, std::string message) {
    if (error != nullptr) {
        *error = std::move(message);
    }
    return false;
}

float flatDistance(Vec3 a, Vec3 b) {
    return std::hypot(a.x - b.x, a.z - b.z);
}

} // namespace

// --- Files and undo --------------------------------------------------------------------------

EditorState::Terrains EditorState::currentTerrains() const {
    Terrains now;
    for (const auto& [path, data] : m_committedTerrains) {
        const TerrainData* current = m_game.terrains().file(path);
        now.emplace(path, current != nullptr ? *current : data);
    }
    return now;
}

void EditorState::trackTerrain(const std::string& path) {
    const TerrainData* data = m_game.terrains().file(path);
    if (data == nullptr || m_committedTerrains.contains(path)) {
        return;
    }
    // Every step so far was made with the file as it is.
    m_committedTerrains.emplace(path, *data);
    m_savedTerrains.emplace(path, *data);
    for (auto* records : {&m_undo, &m_redo}) {
        for (Record& record : *records) {
            record.terrains.emplace(path, *data);
        }
    }
}

bool EditorState::saveTerrains(std::string* error) {
    for (auto& [path, data] : m_committedTerrains) {
        TerrainData& saved = m_savedTerrains[path];
        if (saved.version() == data.version()) {
            continue;
        }
        if (!m_game.terrains().saveFile(path, error)) {
            return false;
        }
        data = saved = *m_game.terrains().file(path); // rounded to what the file holds
    }
    m_game.terrains().update(world());
    return true;
}

bool EditorState::editTerrain(Entity entity, const std::function<void(TerrainData&)>& change) {
    const auto* terrain = world().get<Terrain>(terrainOf(world(), entity));
    if (playing() || terrain == nullptr) {
        return false;
    }
    const std::string path = terrain->file;
    const TerrainData* data = m_game.terrains().file(path);
    if (data == nullptr) {
        return false;
    }
    trackTerrain(path);
    TerrainData next = *data;
    change(next);
    m_game.terrains().setFile(path, std::move(next));
    m_game.terrains().update(world());
    return true;
}

Entity EditorState::createTerrain(std::string_view assetPath, int cellsX, int cellsZ,
                                  float cellSize, Vec3 position, std::string* error) {
    if (playing()) {
        fail(error, "stop play mode first");
        return kNullEntity;
    }
    if (assetPath.empty() || m_game.assets().readText(assetPath)) {
        fail(error, assetPath.empty() ? "the terrain needs a file"
                                      : std::format("there is a file '{}' already", assetPath));
        return kNullEntity;
    }
    m_game.terrains().setFile(assetPath, TerrainData(cellsX, cellsZ, cellSize));
    if (!m_game.terrains().saveFile(assetPath, error)) {
        return kNullEntity;
    }
    const Entity e = world().create(uniqueName("terrain"));
    world().add<Transform3D>(e).position = position;
    world().add<Terrain>(e).file = std::string(assetPath);
    auto& look = world().add<MeshRenderer>(e);
    look.color = {0.42f, 0.5f, 0.34f, 1.0f};
    look.roughness = 0.95f;
    world().add<Collider>(e).shape = "mesh";
    m_game.terrains().update(world());
    setSelected(e);
    commit();
    return e;
}

bool EditorState::importTerrainImage(Entity entity, std::string_view imagePath,
                                     std::string_view mask, float low, float high,
                                     std::string* error) {
    const auto* ground = world().get<TerrainGround>(terrainOf(world(), entity));
    if (ground == nullptr) {
        return fail(error, "there is no terrain to import into");
    }
    // The image, read as the heights of a terrain of the same size.
    const std::string text =
        std::format(R"({{"cells": {{"x": {}, "z": {}}}, "heights": {{"image": "image"}}}})",
                    ground->base.cellsX(), ground->base.cellsZ());
    const auto pixels = loadTerrain(
        "file",
        [&](std::string_view path) {
            return path == "file" ? std::optional(text) : m_game.assets().readText(imagePath);
        },
        nullptr);
    if (!pixels) {
        return fail(error, std::format("cannot read '{}' (a PNG or JPEG)", imagePath));
    }
    const bool edited = editTerrain(entity, [&](TerrainData& data) {
        const int index = mask.empty() ? -1 : data.addMask(mask);
        for (int z = 0; z <= data.cellsZ(); ++z) {
            for (int x = 0; x <= data.cellsX(); ++x) {
                if (mask.empty()) {
                    data.setHeight(x, z, lerp(low, high, pixels->height(x, z)));
                } else {
                    data.setMask(index, x, z, pixels->height(x, z));
                }
            }
        }
    });
    commit();
    return edited || fail(error, "stop play mode first");
}

// --- Scattering prefabs ------------------------------------------------------------------------

Entity EditorState::scatterGroup(std::string_view prefab) const {
    const std::string stem = std::filesystem::path(prefab).stem().string();
    return stem.empty() ? kNullEntity : m_game.world().findByName("scattered " + stem);
}

int EditorState::scatter(const ScatterSettings& settings, Vec3 center, float radius,
                         const Surface& surface) {
    if (playing() || settings.prefab.empty() || radius <= 0.0f) {
        return 0;
    }
    const float spacing = std::max(settings.spacing, 0.05f);
    std::vector<Vec3> taken;
    world().each<Prefab, Transform3D>([&](Entity, Prefab& p, Transform3D& t) {
        if (p.path == settings.prefab && flatDistance(t.position, center) < radius + spacing) {
            taken.push_back(t.position);
        }
    });
    const auto random = [this] { return std::uniform_real_distribution<float>()(m_random); };
    // More tries than fit, so a held brush fills the circle without taking long.
    const float fits = kPi * radius * radius / (spacing * spacing);
    const int tries = static_cast<int>(clamp(std::ceil(fits), 1.0f, 200.0f));
    int placed = 0;
    for (int i = 0; i < tries; ++i) {
        const float angle = random() * 2.0f * kPi;
        const float away = radius * std::sqrt(random());
        const Vec3 at = center + Vec3{std::cos(angle) * away, 0.0f, std::sin(angle) * away};
        const float turn = settings.randomTurn ? random() * 2.0f * kPi : 0.0f;
        const float size = lerp(settings.scale.x, settings.scale.y, random());
        if (std::ranges::any_of(taken,
                                [&](Vec3 other) { return flatDistance(other, at) < spacing; })) {
            continue;
        }
        const auto ground = surface(at);
        if (!ground || ground->second.y < std::cos(settings.maxSlope)) {
            continue;
        }
        std::string error;
        const Entity e = m_game.spawnPrefab(settings.prefab, &error);
        if (!e.valid()) {
            log::error("Cannot scatter '{}': {}", settings.prefab, error);
            return placed;
        }
        Entity group = scatterGroup(settings.prefab);
        if (!group.valid()) {
            group = world().create("scattered " +
                                   std::filesystem::path(settings.prefab).stem().string());
            world().add<Transform3D>(group);
        }
        const Vec3 up = normalize(lerp(kUp, ground->second, clamp(settings.align, 0.0f, 1.0f)));
        const Vec3 axis = cross(kUp, up);
        const Quat lean = lengthSquared(axis) > 1e-10f
                              ? Quat::axisAngle(normalize(axis), std::acos(clamp(up.y, -1.0f, 1.0f)))
                              : Quat{};
        Transform3D* t = world().get<Transform3D>(e);
        if (t == nullptr) {
            t = &world().add<Transform3D>(e);
        }
        t->position = ground->first + up * settings.offset;
        t->rotation = lean * Quat::axisAngle(kUp, turn) * t->rotation;
        t->scale = t->scale * size;
        updateTransforms(world(), e);
        world().setParent(e, group);
        taken.push_back(t->position);
        ++placed;
    }
    return placed;
}

int EditorState::eraseScattered(std::string_view prefab, Vec3 center, float radius) {
    const Entity group = scatterGroup(prefab);
    if (playing() || !group.valid()) {
        return 0;
    }
    std::vector<Entity> gone;
    for (const Entity e : world().childrenOf(group)) {
        const auto* p = world().get<Prefab>(e);
        const auto* t = world().get<Transform3D>(e);
        if (p != nullptr && t != nullptr && p->path == prefab &&
            flatDistance(t->position, center) < radius) {
            gone.push_back(e);
        }
    }
    for (const Entity e : gone) {
        world().destroy(e);
    }
    setSelected(m_selected); // file positions after them moved up
    return static_cast<int>(gone.size());
}

} // namespace splitter
