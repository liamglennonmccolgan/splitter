// EditorState's particle effects: files edited in memory, with their undo history.
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/editor/EditorState.hpp"
#include "splitter/runtime/Game.hpp"

#include <filesystem>
#include <format>

namespace splitter {

std::shared_ptr<const ParticleEffect> EditorState::effect(std::string_view assetPath) const {
    return m_game.particles().effect(assetPath);
}

EditorState::Effects EditorState::currentEffects() const {
    Effects now;
    for (const auto& [path, text] : m_committedEffects) {
        const auto current = effect(path);
        if (!current || writeParticleEffect(*current, text) == text) {
            now.emplace(path, text);
        } else {
            // Set against the file, so that changing a setting back leaves no trace.
            now.emplace(path, writeParticleEffect(*current, m_savedEffects.find(path)->second));
        }
    }
    return now;
}

bool EditorState::trackEffect(const std::string& path) {
    if (m_committedEffects.contains(path)) {
        return true;
    }
    if (!effect(path)) {
        return false;
    }
    // The file may have changed since it was loaded: edit what it says now.
    const auto text = m_game.assets().readText(path);
    auto parsed = text ? parseParticleEffect(*text) : std::nullopt;
    if (!parsed) {
        return false;
    }
    m_game.particles().setEffect(path, std::move(*parsed));
    // Every step so far was made with the file as it is.
    m_committedEffects.emplace(path, *text);
    m_savedEffects.emplace(path, *text);
    for (auto* records : {&m_undo, &m_redo}) {
        for (Record& record : *records) {
            record.effects.emplace(path, *text);
        }
    }
    m_effectWatches.push_back(m_game.assets().watch(path, [this, path] { onEffectFile(path); }));
    return true;
}

bool EditorState::editEffect(std::string_view assetPath,
                             const std::function<void(ParticleEffect&)>& change) {
    if (!trackEffect(std::string(assetPath))) {
        return false;
    }
    ParticleEffect next = *effect(assetPath);
    change(next);
    m_game.particles().setEffect(assetPath, std::move(next));
    return true;
}

void EditorState::useEffects(const Effects& effects) {
    for (const auto& [path, text] : effects) {
        const auto now = m_committedEffects.find(path);
        if (now != m_committedEffects.end() && now->second == text && effect(path) &&
            writeParticleEffect(*effect(path), text) == text) {
            continue;
        }
        if (auto parsed = parseParticleEffect(text)) {
            m_game.particles().setEffect(path, std::move(*parsed));
        }
    }
    m_committedEffects = effects;
}

void EditorState::onEffectFile(const std::string& path) {
    const auto text = m_game.assets().readText(path);
    auto parsed = text ? parseParticleEffect(*text) : std::nullopt;
    if (!parsed || *text == m_savedEffects[path]) {
        return; // half-written, or written by saveEffects()
    }
    commit(); // an edit under way becomes a step of its own
    m_savedEffects[path] = *text;
    m_game.particles().setEffect(path, std::move(*parsed));
    if (!playing() && m_committedEffects[path] != *text) {
        m_undo.push_back(
            {m_committed, m_committedSelection, m_committedTerrains, m_committedEffects});
        m_redo.clear();
        m_committedEffects[path] = *text;
    }
}

void EditorState::forgetEffects() {
    for (const AssetManager::WatchId id : m_effectWatches) {
        m_game.assets().unwatch(id);
    }
    m_effectWatches.clear();
    m_committedEffects.clear();
    m_savedEffects.clear();
}

bool EditorState::createEffect(std::string_view assetPath, const ParticleEffect& effect,
                               std::string* error) {
    const std::string path(assetPath);
    const auto fail = [&](std::string message) {
        if (error != nullptr) {
            *error = std::move(message);
        }
        return false;
    };
    if (path.empty()) {
        return fail("the effect needs a file");
    }
    if (!path.ends_with(".particles.json")) {
        return fail("the file's name must end with .particles.json");
    }
    if (std::filesystem::exists(m_game.assets().resolve(path))) {
        return fail(std::format("there is a file '{}' already", path));
    }
    return writeFile(path, writeParticleEffect(effect), error);
}

Entity EditorState::createEmitter(std::string_view effectPath, Vec3 position) {
    std::string name = std::filesystem::path(effectPath).filename().string();
    name = name.substr(0, name.find('.'));
    const Entity e = world().create(uniqueName(name));
    if (m_game.settings().use3D) {
        world().add<Transform3D>(e).position = position;
    } else {
        world().add<Transform2D>(e).position = {position.x, position.y};
    }
    world().add<ParticleEmitter>(e).effect = std::string(effectPath);
    setSelected(e);
    commit();
    return e;
}

bool EditorState::effectDirty(std::string_view assetPath) const {
    const auto saved = m_savedEffects.find(assetPath);
    const auto now = effect(assetPath);
    return saved != m_savedEffects.end() && now &&
           writeParticleEffect(*now, saved->second) != saved->second;
}

bool EditorState::saveEffects(std::string* error) {
    commit();
    for (const auto& [path, text] : currentEffects()) {
        std::string& saved = m_savedEffects[path];
        if (text == saved) {
            continue;
        }
        if (!writeFile(path, text, error)) {
            return false;
        }
        saved = text;
        log::info("Saved particle effect '{}'", path);
    }
    return true;
}

// --- Starting points ------------------------------------------------------------------------

const std::vector<ParticleEffectPreset>& particleEffectPresets() {
    static const std::vector<ParticleEffectPreset> presets = [] {
        const std::pair<const char*, const char*> files[] = {
            {"Plain", R"({"size": 0.2, "shape": {"type": "cone"}})"},
            {"Fire", R"({"rate": 45, "lifetime": [0.5, 1], "speed": [0.8, 1.8], "size": [0.35, 0.6],
              "rotation": [0, 360], "spin": [-60, 60],
              "shape": {"type": "cone", "angle": 8, "radius": 0.2},
              "color": ["#ffe08a00", "#ffb040", "#e04010a0", "#30100500"],
              "sizeOverLife": [0.7, 1, 0.3], "blend": "additive", "emissive": 3})"},
            {"Smoke", R"({"rate": 12, "lifetime": [2.5, 4], "speed": [0.5, 1], "size": [0.4, 0.7],
              "rotation": [0, 360], "spin": [-25, 25],
              "shape": {"type": "cone", "angle": 10, "radius": 0.15},
              "gravity": {"x": 0.2, "y": 0.1, "z": 0}, "drag": 0.3,
              "color": ["#80808000", "#707070a0", "#60606000"], "sizeOverLife": [0.6, 2.5],
              "lighting": 1})"},
            {"Sparks", R"({"loop": false, "duration": 0.1, "bursts": [{"time": 0, "count": 30}],
              "lifetime": [0.3, 0.8], "speed": [3, 8], "size": [0.03, 0.06],
              "shape": {"type": "cone", "angle": 55}, "gravity": {"y": -9.81}, "drag": 1,
              "color": ["#fff2c0", "#ffb040", "#ff400000"], "blend": "additive", "emissive": 5,
              "align": "velocity", "stretch": 0.03, "collision": {"mode": "world", "bounce": 0.4}})"},
            {"Explosion", R"({"loop": false, "duration": 0.2, "bursts": [{"time": 0, "count": 50}],
              "lifetime": [0.4, 0.8], "speed": [2, 7], "size": [0.6, 1.2],
              "rotation": [0, 360], "spin": [-90, 90], "shape": {"type": "sphere", "radius": 0.4},
              "gravity": {"y": 2}, "drag": 4,
              "color": ["#ffe08a", "#ff8a20", "#d0300fa0", "#30100500"],
              "sizeOverLife": [0.5, 1.4, 1.8], "blend": "additive", "emissive": 3})"},
            {"Fountain",
             R"({"rate": 150, "lifetime": [1, 1.5], "speed": [5, 6], "size": [0.06, 0.12],
              "shape": {"type": "cone", "angle": 10, "radius": 0.05}, "gravity": {"y": -9.81},
              "color": ["#d8ecffc0", "#a8d0f0a0", "#a8d0f000"], "lighting": 1,
              "align": "velocity", "collision": {"mode": "world", "bounce": 0.2}})"},
            {"Rain", R"({"rate": 900, "maxParticles": 1500, "lifetime": [1, 1.4],
              "speed": [-14, -11], "size": [0.015, 0.025],
              "shape": {"type": "box", "size": {"x": 14, "y": 0, "z": 14}},
              "color": ["#d0dcf080"], "align": "velocity", "stretch": 0.04,
              "collision": {"mode": "world", "die": true}})"},
            {"Snow", R"({"rate": 150, "maxParticles": 1500, "lifetime": [6, 8],
              "speed": [-1.2, -0.7], "size": [0.04, 0.09],
              "shape": {"type": "box", "size": {"x": 14, "y": 0, "z": 14}}, "randomDirection": 0.15,
              "color": ["#ffffff00", "#fffffff0", "#fffffff0", "#ffffff00"], "lighting": 1})"},
            {"Trail of dust", R"({"rate": 0, "rateOverDistance": 3, "lifetime": [0.6, 1.2],
              "speed": [0.2, 0.6], "size": [0.3, 0.6], "rotation": [0, 360],
              "shape": {"type": "hemisphere", "radius": 0.2}, "gravity": {"y": 0.2}, "drag": 2,
              "color": ["#9a8a6a00", "#9a8a6ac0", "#8a7a5a00"], "sizeOverLife": [0.5, 1.6],
              "lighting": 1})"},
        };
        std::vector<ParticleEffectPreset> list;
        for (const auto& [name, text] : files) {
            std::string error;
            if (auto effect = parseParticleEffect(text, &error)) {
                list.push_back({name, std::move(*effect)});
            } else {
                log::error("Particle effect preset '{}': {}", name, error);
            }
        }
        return list;
    }();
    return presets;
}

} // namespace splitter
