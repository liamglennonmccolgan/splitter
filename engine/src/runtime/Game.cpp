#include "splitter/runtime/Game.hpp"

#include "platform/Phone.hpp"
#include "runtime/ProfilerOverlay.hpp"
#include "splitter/audio/Components.hpp"
#include "splitter/camera/CameraRigs.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/fluid/FluidSystem.hpp"
#include "splitter/nav/GridNav.hpp"
#include "splitter/nav/Navigation.hpp"
#include "splitter/ndim/Components.hpp"
#include "splitter/ndim/HyperSystem.hpp"
#include "splitter/net/Components.hpp"
#include "splitter/physics/Physics.hpp"
#include "splitter/physics/Physics2D.hpp"
#include "splitter/platform/FileSystem.hpp"
#include "splitter/render/Animation.hpp"
#include "splitter/render/AnimationGraph.hpp"
#include "splitter/render/Components.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/render/FluidScene.hpp"
#include "splitter/render/Model.hpp"
#include "splitter/render/Particles.hpp"
#include "splitter/render/RenderSystem.hpp"
#include "splitter/render/RenderSystem3D.hpp"
#include "splitter/render/SplineMesh.hpp"
#include "splitter/runtime/SaveStore.hpp"
#include "splitter/scene/Scene.hpp"
#include "splitter/scene/SplineCopies.hpp"
#include "splitter/spline/SplineSystem.hpp"
#include "splitter/terrain/TerrainSystem.hpp"
#include "splitter/ui/TouchControls.hpp"
#include "splitter/ui/Ui.hpp"
#include "json/Json.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <utility>

namespace splitter {

namespace {
/// How often to check watched files, in seconds.
constexpr double kReloadInterval = 0.25;
} // namespace

// --- GameSettings ---------------------------------------------------------------------

std::optional<GameSettings> GameSettings::load(const std::string& assetRoot, std::string* error) {
    GameSettings settings;
    settings.assetRoot = assetRoot;
#ifdef SDL_PLATFORM_IOS
    // Inside the app. SDL opens files there by a relative path too, but lists folders elsewhere.
    if (!assetRoot.starts_with('/')) {
        settings.assetRoot = SDL_GetBasePath() + assetRoot;
    }
#endif
    const AssetManager assets(settings.assetRoot);
    const auto text = assets.readText("game.json");
    if (!text) {
        if (error != nullptr) {
            *error = "cannot read " + assets.resolve("game.json");
        }
        return std::nullopt;
    }
    const auto doc = json::parse(*text, error);
    if (!doc || !doc->is_object()) {
        return std::nullopt;
    }
    const auto& d = *doc;
    settings.title = d.value("title", settings.title);
    if (const auto w = d.find("window"); w != d.end() && w->is_object()) {
        settings.width = w->value("width", settings.width);
        settings.height = w->value("height", settings.height);
    }
    settings.startScene = d.value("startScene", settings.startScene);
    settings.inputMap = d.value("input", settings.inputMap);
    const std::string graphics = d.value("graphics", std::string("2d"));
    if (graphics != "2d" && graphics != "3d") {
        if (error != nullptr) {
            *error = "\"graphics\" must be \"2d\" or \"3d\"";
        }
        return std::nullopt;
    }
    settings.use3D = graphics == "3d";
    settings.useGpu = d.value("gpu", settings.useGpu);
    if (!settings.loadQuality(*text, error)) {
        return std::nullopt;
    }
    settings.hotReload = d.value("hotReload", settings.hotReload);
    if (detail::kPhone) {
        settings.hotReload = false; // nothing can change the files inside the app
    }
    if (const auto scale = d.find("uiScale"); scale != d.end()) {
        if (scale->is_number() && scale->get<float>() > 0.0f) {
            settings.uiScaling = UiScaling::Fixed;
            settings.uiScale = scale->get<float>();
        } else if (*scale == "fit") {
            settings.uiScaling = UiScaling::Fit;
        } else if (*scale != "auto") {
            if (error != nullptr) {
                *error = "\"uiScale\" must be \"auto\", \"fit\", or a number above 0";
            }
            return std::nullopt;
        }
    }
    if (const auto l = d.find("localization"); l != d.end() && l->is_object()) {
        settings.localeFolder = l->value("folder", settings.localeFolder);
        settings.sourceLanguage = l->value("source", settings.sourceLanguage);
    }
    settings.profilerKey = d.value("profilerKey", settings.profilerKey);
    if (!settings.profilerKey.empty() && !keyFromName(settings.profilerKey)) {
        if (error != nullptr) {
            *error = "\"profilerKey\" names no key: '" + settings.profilerKey + "'";
        }
        return std::nullopt;
    }
    if (auto buses = d.find("audioBuses"); buses != d.end()) {
        if (!buses->is_object()) {
            if (error)
                *error = "audioBuses must be an object";
            return std::nullopt;
        }
        for (const auto& [name, config] : buses->items()) {
            AudioBus bus;
            if (name == "master")
                bus.parent.clear();
            if (!config.is_object()) {
                if (error)
                    *error = "audio bus '" + name + "' must be an object";
                return std::nullopt;
            }
            for (const auto& [key, value] : config.items()) {
                if (key == "parent" && value.is_string())
                    bus.parent = value.get<std::string>();
                else if (key == "volume" && value.is_number())
                    bus.volume = value.get<float>();
                else if (key == "paused" && value.is_boolean())
                    bus.paused = value.get<bool>();
                else if (key == "muted" && value.is_boolean())
                    bus.muted = value.get<bool>();
                else {
                    if (error)
                        *error = "invalid audio bus field '" + name + "." + key + "'";
                    return std::nullopt;
                }
            }
            settings.audioBuses.emplace(name, std::move(bus));
        }
        if (!Mixer{}.setBuses(settings.audioBuses, error))
            return std::nullopt;
    }
    return settings;
}

AppConfig GameSettings::appConfig() const {
    AppConfig config;
    config.title = title;
    config.width = width;
    config.height = height;
    return config;
}

namespace {

/// What game.platform() returns.
std::string platformName() {
    std::string name = SDL_GetPlatform(); // "Windows", "macOS", "iOS"...
    std::transform(name.begin(), name.end(), name.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return name == "emscripten" ? "web" : name;
}

/// Reads {size, color, font, align, wrap} from a Lua options table.
void readTextOptions(ScriptCall& call, int index, TextStyle& style) {
    style.size = static_cast<float>(call.optNumber(index, "size").value_or(style.size));
    style.color = call.optColor(index, "color").value_or(style.color);
    style.font = call.optString(index, "font").value_or(style.font);
    if (const auto align = call.optString(index, "align")) {
        style.align = parseTextAlign(*align);
    }
    style.wrapWidth = static_cast<float>(call.optNumber(index, "wrap").value_or(0.0));
}

} // namespace

// --- Game -------------------------------------------------------------------------------

Game::Game(AppConfig config, GameSettings settings)
    : Application(std::move(config)), m_settings(std::move(settings)),
      m_assets(m_settings.assetRoot), m_hyper(std::make_unique<HyperSystem>()),
      m_particles(std::make_unique<ParticleSystem>(m_assets)),
      m_splines(std::make_unique<SplineSystem>()),
      m_splineShapes(std::make_unique<SplineShapes2D>()),
      m_terrains(std::make_unique<TerrainSystem>(m_assets, m_settings.hotReload)),
      m_fluids(std::make_unique<FluidSystem>()), m_fluidScene(std::make_unique<FluidScene>()) {
    m_textures = std::make_unique<AssetCache<Texture>>(
        m_assets, [this](const std::string& path) -> std::optional<Texture> {
            const auto bytes = m_assets.readImage(path);
            return bytes ? m_renderer.loadTexture(*bytes) : std::nullopt;
        });
    m_shaders = std::make_unique<AssetCache<Shader2D>>(
        m_assets, [this](const std::string& path) -> std::optional<Shader2D> {
            const auto text = m_assets.readText(path);
            return text ? m_renderer.createShader(*text, path) : std::nullopt;
        });
    m_sounds = std::make_unique<AssetCache<Sound>>(
        m_assets, [this](const std::string& path) -> std::optional<Sound> {
            const auto bytes = m_assets.readText(path);
            return bytes ? decodeSound(*bytes) : std::nullopt;
        });
    m_scripts = std::make_unique<ScriptEngine>(m_world, m_input, m_assets);
    m_touch = std::make_unique<TouchControls>(m_input);
    if (detail::kPhone) {
        m_input.setDevice(InputDevice::Touch);
    }
}

Game::~Game() = default;

void Game::registerAll(ComponentRegistry& registry) {
    registerAudioComponents(registry);
    registerRenderComponents(registry);
    registerRender3DComponents(registry);
    registerCameraComponents(registry);
    registerPhysicsComponents(registry);
    registerPhysics2DComponents(registry);
    registerNavComponents(registry);
    registerGridNavComponents(registry);
    registerScriptComponents(registry);
    registerUiComponents(registry);
    registerTouchComponents(registry);
    registerSceneComponents(registry);
    registerNdimComponents(registry);
    registerParticleComponents(registry);
    registerSplineComponents(registry);
    registerSplineRenderComponents(registry);
    registerTerrainComponents(registry);
    registerFluidComponents(registry);
    registerNetworkComponents(registry);
    registerComponents(registry);
}

bool Game::onStart() {
    std::string busError;
    if (!m_mixer.setBuses(m_settings.audioBuses, &busError)) {
        log::error("Invalid audio routing: {}", busError);
        return false;
    }
    registerAll(m_world.registry());
    bindEngineScripts();

    if (!m_renderer.init(window(), true, m_settings.use3D || m_settings.useGpu)) {
        return false;
    }
    if (m_renderer.hasDevice()) {
        setFramesPacedExternally(true);
    }
    m_renderer.setHeadlessSize(m_settings.width, m_settings.height);
    m_text = std::make_unique<TextRenderer>(m_assets, m_renderer);
    if (config().profile) {
        showProfiler(true);
    }
    m_ui = std::make_unique<UiSystem>(m_assets, m_renderer);
    updateScreen();
    m_touch->setUi({[this](Vec2 at) { return m_ui && m_ui->covers(at * uiScale()); },
                    [this](TouchControls::Phase phase, std::uint64_t finger, Vec2 at) {
                        if (m_ui) {
                            m_ui->touch(static_cast<UiSystem::Touch>(phase), finger,
                                        at * uiScale());
                        }
                    }});
    startLocalization();
    if (m_settings.use3D) {
        startGraphics();
        m_renderer3D.init(m_renderer);
        m_renderAssets3D = std::make_unique<RenderAssets3D>(m_renderer3D, m_assets);
        m_renderer.setUnderlay([this] { m_renderer3D.render(); });
        bind3DScripts();
        m_physics = std::make_unique<PhysicsWorld>();
        m_physics->setMeshSource([this](std::string_view name) { return loadMeshParts(name); });
        m_nav = std::make_unique<NavWorld>();
        m_nav->setMeshSource([this](std::string_view name) { return loadMeshParts(name); });
        bindPhysicsScripts();
        bindNavScripts();
    } else {
        m_physics2D = std::make_unique<PhysicsWorld2D>();
        m_gridNav = std::make_unique<GridNav>();
        bind2DScripts();
        bindGridNavScripts();
    }
    if (!config().headless) {
        m_audioDevice.open(m_mixer);
    }
    // Particles with "collision": {"mode": "world"} bounce off physics colliders.
    m_particles->setCollider([this](Vec3 from, Vec3 to, bool twoD) -> std::optional<ParticleHit> {
        const Vec3 delta = to - from;
        const float distance = length(delta);
        if (distance <= 1e-6f) {
            return std::nullopt;
        }
        if (twoD && m_physics2D) {
            const Vec2 direction{delta.x / distance, delta.y / distance};
            if (const auto hit = m_physics2D->raycast({from.x, from.y}, direction, distance)) {
                return ParticleHit{{hit->point.x, hit->point.y, from.z},
                                   {hit->normal.x, hit->normal.y, 0.0f}};
            }
        } else if (!twoD && m_physics) {
            if (const auto hit = m_physics->raycast(from, delta / distance, distance)) {
                return ParticleHit{hit->point, hit->normal};
            }
        }
        return std::nullopt;
    });
    m_particles->setGpuSupport([this](bool twoD) {
        return twoD ? m_renderer.simulatesParticles() : m_renderer3D.simulatesParticles();
    });
    // Last, so games can override engine functions and use physics() and nav().
    bindScripts(*m_scripts);

    if (!m_settings.inputMap.empty()) {
        loadInputMap();
        m_bindingsPending = true;
        loadSavedBindings();
        if (m_settings.hotReload) {
            m_inputWatch = m_assets.watch(m_settings.inputMap, [this] { loadInputMap(); });
        }
    }
    if (!m_settings.startScene.empty() && !loadScene(m_settings.startScene)) {
        releaseDevices();
        return false;
    }
    log::info("Game '{}' started from '{}'", m_settings.title, m_settings.assetRoot);
    if (!m_tools.empty()) {
        m_renderer.setOverlay([this] {
            for (const auto& tool : m_tools) {
                tool->onOverlay(*this);
            }
        });
    }
    for (const auto& tool : m_tools) {
        if (!tool->onStart(*this)) {
            releaseDevices();
            return false;
        }
    }
    return true;
}

std::vector<MeshData> Game::loadMeshParts(std::string_view name) {
    if (auto primitive = primitives::byName(name)) {
        return {std::move(*primitive)};
    }
    const auto [file, node] = splitModelPath(name);
    const std::string path(file);
    const auto bytes = m_assets.readText(path);
    if (!bytes) {
        return {};
    }
    std::string error;
    auto model =
        loadGltf(*bytes, path, [this](std::string_view p) { return m_assets.readText(p); }, &error);
    if (model && !node.empty()) {
        model = modelNode(*model, node, &error);
    }
    if (!model) {
        log::error("{}: {}", path, error);
        return {};
    }
    std::vector<MeshData> parts;
    parts.reserve(model->parts.size());
    for (ModelPart& part : model->parts) {
        parts.push_back(std::move(part.mesh));
    }
    return parts;
}

bool Game::loadScene(std::string_view assetPath) {
    const std::string path(assetPath);
    const auto text = m_assets.readText(path);
    if (!text) {
        return false;
    }
    std::string error;
    if (!loadSceneJson(*text, path, &error)) {
        log::error("{}: {}", path, error);
        return false;
    }
    return true;
}

bool Game::loadSceneJson(std::string_view json, std::string_view assetPath, std::string* error) {
    const ProfileScope scope("Load scene");
    // Load into a scratch world first, so a broken file never wipes the current level.
    {
        World scratch;
        registerAll(scratch.registry());
        scene::LoadOptions check;
        check.prefabs = prefabReader();
        check.copies = false; // made (and warned about) once, below
        if (!scene::load(scratch, json, error, check)) {
            return false;
        }
    }
    resetSpatialAudio();
    m_input.cancelCapture(); // the script that was waiting for it is gone
    m_world.clear();
    m_scripts->reset();
    m_uiRects.clear();
    m_uiTexts.clear();
    if (m_physics) {
        m_physics->clear();
    }
    if (m_physics2D) {
        m_physics2D->clear();
    }
    if (m_nav) {
        m_nav->clear();
    }
    if (m_gridNav) {
        m_gridNav->clear();
    }
    m_hyper->reset();
    m_particles->reset();
    m_splines->reset();
    m_fluids->reset();
    scene::LoadOptions options;
    options.prefabs = prefabReader();
    std::vector<std::string> prefabsUsed;
    options.prefabsUsed = &prefabsUsed;
    m_loadedEntities.clear();
    options.created = &m_loadedEntities;
    scene::load(m_world, json, nullptr, options);
    updateTransforms(m_world);
    m_terrains->update(m_world); // the ground is there when scripts start
    m_fluids->sync(m_world);     // and the liquids
    m_hyper->sync(m_world); // the hyperspace exists, and bodies are placed, before scripts start
    if (m_ui) {
        m_ui->sync(m_world); // documents exist before scripts start
    }
    // Editing a prefab reloads the scene, like editing the scene itself.
    for (const auto id : m_prefabWatches) {
        m_assets.unwatch(id);
    }
    m_prefabWatches.clear();
    m_spawned.clear();
    m_spawnedWatched.clear();
    if (m_settings.hotReload) {
        for (const std::string& prefab : prefabsUsed) {
            m_prefabWatches.push_back(m_assets.watch(prefab, [this] {
                if (!m_scenePath.empty()) {
                    m_pendingScene = m_scenePath;
                }
            }));
        }
    }

    const std::string path(assetPath);
    if (!path.empty() && path != m_scenePath) {
        m_assets.unwatch(m_sceneWatch);
        m_sceneWatch = 0;
        m_scenePath = path;
        if (m_settings.hotReload) {
            m_sceneWatch = m_assets.watch(path, [this] { m_pendingScene = m_scenePath; });
        }
    }
    log::info("Loaded scene '{}' ({} entities)", path.empty() ? m_scenePath : path, m_world.size());
    onSceneLoaded();
    for (const auto& tool : m_tools) {
        tool->onSceneLoaded(*this);
    }
    return true;
}

SaveStore& Game::saves() {
    if (!m_saves) {
        m_saves = std::make_unique<SaveStore>(m_settings.saveDirectory.empty()
                                                  ? SaveStore::defaultDirectory(m_settings.title)
                                                  : m_settings.saveDirectory);
    }
    return *m_saves;
}

bool Game::saveGame(std::string_view slot) {
    std::vector<Entity> written;
    const std::string worldJson = scene::save(m_world, prefabReader(), &written);
    json::Value doc = json::Value::object();
    doc["version"] = 1;
    doc["scene"] = m_scenePath;
    if (!m_localization.language().empty()) {
        doc["language"] = m_localization.language();
    }
    doc["timeScale"] = json::cleanFloat(m_timeScale);
    doc["world"] = *json::parse(worldJson);
    // Script state, keyed by the entity's position in "world".
    json::Value scripts = json::Value::object();
    for (std::size_t i = 0; i < written.size(); ++i) {
        if (const auto state = m_scripts->saveState(written[i])) {
            scripts[std::to_string(i)] = *json::parse(*state);
        }
    }
    doc["scripts"] = std::move(scripts);
    // Ground that was dug, raised, or painted since its file.
    json::Value terrains = json::Value::object();
    for (std::size_t i = 0; i < written.size(); ++i) {
        if (const std::string changes = terrainChanges(written[i]); !changes.empty()) {
            terrains[std::to_string(i)] = *json::parse(changes);
        }
    }
    if (!terrains.empty()) {
        doc["terrains"] = std::move(terrains);
    }
    json::Value fluids = json::Value::object();
    for (std::size_t i = 0; i < written.size(); ++i) {
        if (const std::string state = m_fluids->save(written[i]); !state.empty()) {
            fluids[std::to_string(i)] = *json::parse(state);
        }
    }
    if (!fluids.empty()) {
        doc["fluids"] = std::move(fluids);
    }
    if (!saves().write(slot, json::write(doc))) {
        return false;
    }
    log::info("Saved game to slot '{}'", slot);
    return true;
}

bool Game::loadGame(std::string_view slot) {
    auto text = saves().read(slot);
    if (!text) {
        log::warn("No saved game in slot '{}'", slot);
        return false;
    }
    m_pendingSave = std::move(*text);
    if (!m_inFixedStep) {
        applyPendingSave();
    }
    return true;
}

void Game::applyPendingSave() {
    if (!m_pendingSave) {
        return;
    }
    const std::string text = std::move(*m_pendingSave);
    m_pendingSave.reset();
    std::string error;
    const auto doc = json::parse(text, &error);
    if (!doc || !doc->is_object() || !doc->contains("world")) {
        log::error("Cannot load saved game: {}", doc ? "no world in it" : error);
        return;
    }
    const std::string scenePath = doc->value("scene", std::string());
    if (!loadSceneJson(json::write((*doc)["world"]), scenePath, &error)) {
        log::error("Cannot load saved game: {}", error);
        return;
    }
    setTimeScale(doc->value("timeScale", 1.0f));
    if (const auto it = doc->find("scripts"); it != doc->end() && it->is_object()) {
        for (const auto& [key, state] : it->items()) {
            const std::size_t index = std::strtoul(key.c_str(), nullptr, 10);
            if (index < m_loadedEntities.size()) {
                m_scripts->restoreState(m_loadedEntities[index], json::write(state));
            }
        }
    }
    if (const auto it = doc->find("terrains"); it != doc->end() && it->is_object()) {
        for (const auto& [key, changes] : it->items()) {
            const std::size_t index = std::strtoul(key.c_str(), nullptr, 10);
            if (index < m_loadedEntities.size()) {
                restoreTerrain(m_loadedEntities[index], changes.dump());
            }
        }
        m_terrains->update(m_world);
    }
    if (const auto it = doc->find("fluids"); it != doc->end() && it->is_object()) {
        for (const auto& [key, state] : it->items()) {
            const std::size_t index = std::strtoul(key.c_str(), nullptr, 10);
            if (index < m_loadedEntities.size() &&
                !m_fluids->restore(m_world, m_loadedEntities[index], state.dump())) {
                log::warn("The saved liquid of '{}' does not fit it any more; it starts over",
                          m_world.nameOf(m_loadedEntities[index]));
            }
        }
    }
    // Texts that scripts made are in the language of the time.
    m_tellLanguage = m_tellLanguage ||
                     doc->value("language", m_localization.language()) != m_localization.language();
    log::info("Loaded saved game");
}

void Game::bindSaveScripts() {
    m_scripts->bind("save", "write", [this](ScriptCall& call) {
        const std::string slot = call.string(1);
        const std::string value = call.json(2);
        if (!call.failed()) {
            call.push(saves().write(slot, value));
        }
    });
    m_scripts->bind("save", "read", [this](ScriptCall& call) {
        const std::string slot = call.string(1);
        if (call.failed()) {
            return;
        }
        if (const auto text = saves().read(slot)) {
            call.pushJson(*text);
        } else {
            call.pushNil();
        }
    });
    m_scripts->bind("save", "exists", [this](ScriptCall& call) {
        const std::string slot = call.string(1);
        if (!call.failed()) {
            call.push(saves().exists(slot));
        }
    });
    m_scripts->bind("save", "delete", [this](ScriptCall& call) {
        const std::string slot = call.string(1);
        if (!call.failed()) {
            call.push(saves().remove(slot));
        }
    });
    m_scripts->bind("save", "list", [this](ScriptCall& call) { call.push(saves().list()); });
    m_scripts->bind("save", "game", [this](ScriptCall& call) {
        const std::string slot = call.string(1);
        if (!call.failed()) {
            call.push(saveGame(slot));
        }
    });
    m_scripts->bind("save", "loadGame", [this](ScriptCall& call) {
        const std::string slot = call.string(1);
        if (!call.failed()) {
            call.push(loadGame(slot));
        }
    });
}

PrefabReader Game::prefabReader() {
    return [this](std::string_view path) { return m_assets.readText(path); };
}

Entity Game::spawnPrefab(std::string_view assetPath, std::string* error) {
    const PrefabReader read = [this](std::string_view path) {
        if (m_settings.hotReload && m_spawnedWatched.emplace(path).second) {
            m_prefabWatches.push_back(
                m_assets.watch(std::string(path), [this] { m_spawned.clear(); }));
        }
        return m_assets.readText(path);
    };
    return scene::instantiate(m_world, assetPath, read, error, &m_spawned);
}

void Game::addTool(std::unique_ptr<GameTool> tool) {
    if (tool) {
        m_tools.push_back(std::move(tool));
    }
}

void Game::bindEngineScripts() {
    bindAudioScripts();
    m_scripts->bind("scene", "load", [this](ScriptCall& call) {
        const std::string path = call.string(1);
        if (!call.failed()) {
            m_pendingScene = path;
        }
    });
    // A game's own data. Paths stay inside its assets folder, as with require().
    const auto assetPath = [](ScriptCall& call) {
        const std::string path = call.string(1);
        const std::filesystem::path parts(path);
        if (!call.failed() &&
            (parts.has_root_path() || std::find(parts.begin(), parts.end(), "..") != parts.end())) {
            call.fail("'" + path + "' is not a path inside the assets folder");
        }
        return path;
    };
    m_scripts->bind("assets", "text", [this, assetPath](ScriptCall& call) {
        const std::string path = assetPath(call);
        if (call.failed()) {
            return;
        }
        if (const auto text = m_assets.readText(path)) {
            call.push(std::string_view(*text));
        } else {
            call.pushNil();
        }
    });
    m_scripts->bind("assets", "json", [this, assetPath](ScriptCall& call) {
        const std::string path = assetPath(call);
        if (call.failed()) {
            return;
        }
        const auto text = m_assets.readText(path);
        std::string error;
        if (!text) {
            call.pushNil();
        } else if (!call.pushJson(*text, &error)) {
            call.fail(path + ": " + error);
        }
    });
    m_scripts->bind("assets", "list", [this, assetPath](ScriptCall& call) {
        const std::string path = assetPath(call);
        if (!call.failed()) {
            call.push(fs::listFiles(m_assets.resolve(path)));
        }
    });
    m_scripts->bind("scene", "current", [this](ScriptCall& call) { call.push(m_scenePath); });
    m_scripts->bind("world", "spawnPrefab", [this](ScriptCall& call) {
        const std::string path = call.string(1);
        if (call.failed()) {
            return;
        }
        std::string error;
        const Entity e = spawnPrefab(path, &error);
        if (!e.valid()) {
            call.fail("world.spawnPrefab: " + error);
            return;
        }
        // Optional position: {x, y} for 2D entities, {x, y, z} for 3D ones.
        if (!call.isNil(2)) {
            if (auto* t3 = m_world.get<Transform3D>(e)) {
                t3->position = call.vec3(2);
            } else if (auto* t2 = m_world.get<Transform2D>(e)) {
                t2->position = call.vec2(2);
            }
            updateTransforms(m_world, e); // its children come along at once
        }
        call.push(e);
    });
    m_scripts->bind("ui", "rect", [this](ScriptCall& call) {
        UiRect rect;
        rect.pixels = {static_cast<float>(call.number(1)), static_cast<float>(call.number(2)),
                       static_cast<float>(call.number(3)), static_cast<float>(call.number(4))};
        if (!call.isNil(5)) {
            rect.color = call.color(5);
        }
        rect.outline = !call.isNil(6) && call.boolean(6);
        if (!call.failed()) {
            m_uiRects.push_back(rect);
        }
    });
    m_scripts->bind("ui", "text", [this](ScriptCall& call) {
        UiText text;
        text.position = {static_cast<float>(call.number(1)), static_cast<float>(call.number(2))};
        text.text = call.string(3);
        readTextOptions(call, 4, text.style);
        text.pivot = call.optVec2(4, "pivot").value_or(Vec2{});
        text.layer = static_cast<int>(call.optNumber(4, "layer").value_or(1000.0));
        if (!call.failed()) {
            m_uiTexts.push_back(std::move(text));
        }
    });
    m_scripts->bind("ui", "measureText", [this](ScriptCall& call) {
        const std::string text = call.string(1);
        TextStyle style;
        readTextOptions(call, 2, style);
        if (call.failed()) {
            return;
        }
        style.size *= uiScale();
        style.wrapWidth *= uiScale();
        const Vec2 size = m_text ? m_text->measure(text, style) * (1.0f / uiScale()) : Vec2{};
        call.push(static_cast<double>(size.x));
        call.push(static_cast<double>(size.y));
    });
    bindUiDocumentScripts();
    bindSaveScripts();
    bindNdimScripts();
    bindParticleScripts();
    bindSplineScripts();
    bindTerrainScripts();
    bindFluidScripts();
    m_network.bind(*m_scripts);
    m_scripts->bind("ui", "size", [this](ScriptCall& call) {
        const Vec2 size = uiSize();
        call.push(static_cast<double>(size.x));
        call.push(static_cast<double>(size.y));
    });
    m_scripts->bind("ui", "safeArea", [this](ScriptCall& call) {
        const Rect area = m_renderer.safeArea();
        for (const float value : {area.x, area.y, area.w, area.h}) {
            call.push(static_cast<double>(value / uiScale()));
        }
    });
    m_scripts->bind("game", "quit", [this](ScriptCall&) { requestQuit(); });
    // "windows", "macos", "linux", "web", "android", or "ios"
    m_scripts->bind("game", "platform", [](ScriptCall& call) { call.push(platformName()); });
    m_scripts->bind("game", "setTimeScale", [this](ScriptCall& call) {
        const double scale = call.number(1);
        if (!call.failed()) {
            setTimeScale(static_cast<float>(scale));
        }
    });
    m_scripts->bind("game", "timeScale",
                    [this](ScriptCall& call) { call.push(static_cast<double>(m_timeScale)); });
    bindInputScripts();
    bindLocalizationScripts();
    bindGraphicsScripts();
    bindProfilerScripts();
}

const Model* Game::animatedModel(Entity e) {
    const auto* mr = m_world.get<MeshRenderer>(e);
    if (mr == nullptr || !m_renderAssets3D) {
        return nullptr;
    }
    const Model* model = m_renderAssets3D->model(mr->mesh);
    return model != nullptr && model->rig ? model : nullptr;
}

void Game::bindAnimationScripts() {
    // anim.play(entity, clip [, options]): cross-fades to a clip; false if the model has none
    // by that name. Options: blend (seconds), speed, loop; each kept until changed again.
    // With an AnimationStateMachine, anim.play(entity, state [, {layer = name}]) goes to that
    // state instead, of the graph itself or of one of its layers.
    m_scripts->bind("anim", "play", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        const std::string clip = call.string(2);
        if (call.failed()) {
            return;
        }
        if (m_world.has<AnimationStateMachine>(e)) {
            const std::string layer = call.optString(3, "layer").value_or("");
            if (!call.failed()) {
                call.push(m_renderAssets3D &&
                          playAnimationState(m_world, *m_renderAssets3D, e, clip, layer));
            }
            return;
        }
        const Model* model = animatedModel(e);
        if (model == nullptr || model->rig->clip(clip) == nullptr) {
            call.push(false);
            return;
        }
        Animator& a =
            m_world.has<Animator>(e) ? *m_world.get<Animator>(e) : m_world.add<Animator>(e);
        if (const auto blend = call.optNumber(3, "blend")) {
            a.blend = static_cast<float>(*blend);
        }
        if (const auto speed = call.optNumber(3, "speed")) {
            a.speed = static_cast<float>(*speed);
        }
        if (const auto loop = call.optBoolean(3, "loop")) {
            a.loop = *loop;
        }
        if (call.failed()) {
            return;
        }
        if (a.clip == clip && !a.loop) {
            a.time = a.speed >= 0.0f ? 0.0f : model->rig->clip(clip)->duration; // play it again
        }
        a.clip = clip;
        a.playing = true;
        call.push(true);
    });
    // anim.clips(entity): the names of the model's clips.
    m_scripts->bind("anim", "clips", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        std::vector<std::string> names;
        if (const Model* model = call.failed() ? nullptr : animatedModel(e)) {
            for (const AnimationClip& clip : model->rig->clips) {
                names.push_back(clip.name);
            }
        }
        call.push(names);
    });
    // anim.length(entity [, clip]): a clip's length in seconds (default: the one playing).
    m_scripts->bind("anim", "length", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        const Model* model = call.failed() ? nullptr : animatedModel(e);
        std::string name = call.isNil(2) ? std::string() : call.string(2);
        if (name.empty() && model != nullptr && m_world.has<AnimationStateMachine>(e)) {
            if (const auto length = animationStateLength(m_world, *m_renderAssets3D, e)) {
                call.push(static_cast<double>(*length));
                return;
            }
        }
        if (name.empty() && m_world.has<Animator>(e)) {
            name = m_world.get<Animator>(e)->clip;
        }
        const AnimationClip* clip = model != nullptr ? model->rig->clip(name) : nullptr;
        if (clip == nullptr) {
            call.pushNil();
            return;
        }
        call.push(static_cast<double>(clip->duration));
    });
    // anim.set(entity, parameter, value): sets a state machine parameter (a number, or
    // true/false); false if there is no such parameter.
    m_scripts->bind("anim", "set", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        const std::string name = call.string(2);
        if (call.failed()) {
            return;
        }
        float v = 0.0f;
        if (call.isBoolean(3)) {
            v = call.boolean(3) ? 1.0f : 0.0f;
        } else if (call.isNumber(3)) {
            v = static_cast<float>(call.number(3));
        } else {
            call.fail("anim.set: the value must be a number or true/false");
            return;
        }
        call.push(m_renderAssets3D &&
                  setAnimationParameter(m_world, *m_renderAssets3D, e, name, v));
    });
    // anim.trigger(entity, parameter): sets a trigger, which stays set until a transition uses it.
    m_scripts->bind("anim", "trigger", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        const std::string name = call.string(2);
        if (call.failed()) {
            return;
        }
        call.push(m_renderAssets3D &&
                  setAnimationParameter(m_world, *m_renderAssets3D, e, name, 1.0f));
    });
    // anim.get(entity, parameter): a parameter's value (true/false for bools and triggers), or nil.
    m_scripts->bind("anim", "get", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        const std::string name = call.string(2);
        if (call.failed() || !m_renderAssets3D) {
            return;
        }
        const auto value = animationParameter(m_world, *m_renderAssets3D, e, name);
        const AnimationGraph* graph = animationGraphOf(m_world, *m_renderAssets3D, e);
        if (!value || graph == nullptr) {
            call.pushNil();
            return;
        }
        if (graph->parameters[static_cast<std::size_t>(graph->parameter(name))].type ==
            AnimationGraph::Parameter::Type::Float) {
            call.push(static_cast<double>(*value));
        } else {
            call.push(*value != 0.0f);
        }
    });
    // anim.state(entity [, layer]): the current state (or Animator clip) and how far through it
    // is, 0 to 1. With a layer's name, that layer's state.
    m_scripts->bind("anim", "state", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        const std::string layer = call.isNil(2) ? std::string() : call.string(2);
        if (call.failed() || !m_renderAssets3D) {
            return;
        }
        if (const auto state = animationState(m_world, *m_renderAssets3D, e, layer)) {
            call.push(std::string_view(state->first));
            call.push(static_cast<double>(state->second));
            return;
        }
        const auto* a = m_world.get<Animator>(e);
        const Model* model = animatedModel(e);
        const AnimationClip* clip =
            a != nullptr && model != nullptr ? model->rig->clip(a->clip) : nullptr;
        if (clip == nullptr || !layer.empty()) {
            call.pushNil();
            return;
        }
        call.push(std::string_view(a->clip));
        call.push(static_cast<double>(clip->duration > 0.0f ? a->time / clip->duration : 0.0f));
    });
    // anim.morphs(entity): the names of the model's morph targets (blend shapes).
    m_scripts->bind("anim", "morphs", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        std::vector<std::string> names;
        if (const Model* model = call.failed() ? nullptr : animatedModel(e)) {
            for (const ModelMorph& morph : model->rig->morphs) {
                if (std::find(names.begin(), names.end(), morph.name) == names.end()) {
                    names.push_back(morph.name);
                }
            }
        }
        call.push(names);
    });
    // anim.morph(entity, name, weight): holds a morph target at a weight (0 to 1), whatever the
    // animation does with it; false if the model has none by that name. A weight of false gives
    // it back to the animation. anim.morph(entity, name): its weight in the current pose, or nil.
    m_scripts->bind("anim", "morph", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        const std::string name = call.string(2);
        const Model* model = call.failed() ? nullptr : animatedModel(e);
        if (call.failed()) {
            return;
        }
        std::size_t index = 0;
        while (model != nullptr && index < model->rig->morphs.size() &&
               model->rig->morphs[index].name != name) {
            ++index;
        }
        const bool found = model != nullptr && index < model->rig->morphs.size();
        if (call.isNil(3)) {
            if (!found) {
                call.pushNil();
                return;
            }
            ModelPose pose;
            if (!animatedPose(m_world, e, *model->rig, 1.0f, pose)) {
                restPose(*model->rig, pose);
            }
            call.push(static_cast<double>(pose.morphs[index]));
            return;
        }
        const bool release = call.isBoolean(3) && !call.boolean(3);
        if (!release && !call.isNumber(3)) {
            call.fail("anim.morph: the weight must be a number, or false to let go");
            return;
        }
        call.push(found);
        if (!found) {
            return;
        }
        if (!release && !m_world.has<MorphTargets>(e)) {
            m_world.add<MorphTargets>(e);
        }
        if (auto* morphs = m_world.get<MorphTargets>(e)) {
            setMorphTarget(*morphs, name,
                           release ? std::nullopt
                                   : std::optional(static_cast<float>(call.number(3))));
        }
    });
    // anim.bone(entity, name): a bone's world position and rotation in the current pose.
    m_scripts->bind("anim", "bone", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        const std::string name = call.string(2);
        const Model* model = call.failed() ? nullptr : animatedModel(e);
        const int node = model != nullptr ? model->rig->node(name) : -1;
        if (node < 0) {
            call.pushNil();
            return;
        }
        ModelPose pose;
        if (!animatedPose(m_world, e, *model->rig, 1.0f, pose)) {
            computeWorld(*model->rig, pose);
        }
        const auto* mr = m_world.get<MeshRenderer>(e);
        const Mat4 m = blendedMatrix(m_world, e, 1.0f) * Mat4::translation(mr->offset) *
                       pose.world[static_cast<std::size_t>(node)];
        Vec3 position;
        Quat rotation;
        Vec3 scale;
        decompose(m, position, rotation, scale);
        call.push(position);
        call.push(rotation);
    });
}

namespace {

/// Turns +Y (an effect's emission axis) toward `normal`.
Quat rotationFromUp(Vec3 normal) {
    const float len = length(normal);
    if (len <= 1e-6f) {
        return {};
    }
    const Vec3 n = normal / len;
    const float d = std::clamp(dot(kUp, n), -1.0f, 1.0f);
    if (d < -0.9999f) {
        return Quat::axisAngle({1.0f, 0.0f, 0.0f}, kPi);
    }
    if (d > 0.9999f) {
        return {};
    }
    return Quat::axisAngle(cross(kUp, n), std::acos(d));
}

} // namespace

void Game::bindParticleScripts() {
    m_scripts->bind("particles", "spawn", [this](ScriptCall& call) {
        // particles.spawn(effect, position [, normal]): plays an effect once at a
        // point; its emission axis (+Y) turns to face `normal` (a hit surface).
        const std::string effect = call.string(1);
        const Vec3 position = call.vec3(2);
        const Vec3 normal = call.isNil(3) ? kUp : call.vec3(3);
        if (call.failed()) {
            return;
        }
        const bool twoD = !m_settings.use3D;
        Quat rotation = rotationFromUp(normal);
        if (twoD) {
            // In 2D only the angle on the XY plane counts.
            rotation = Quat::axisAngle({0.0f, 0.0f, 1.0f}, std::atan2(-normal.x, normal.y));
        }
        call.push(m_particles->spawn(effect, position, rotation, twoD));
    });
    m_scripts->bind("particles", "burst", [this](ScriptCall& call) {
        const Entity entity = call.entity(1);
        const int count = static_cast<int>(call.number(2));
        if (!call.failed()) {
            m_particles->burst(m_world, entity, count);
        }
    });
    const auto setPlaying = [this](ScriptCall& call, bool playing) {
        const Entity entity = call.entity(1);
        if (call.failed()) {
            return;
        }
        if (auto* emitter = m_world.get<ParticleEmitter>(entity)) {
            emitter->playing = playing;
        }
    };
    m_scripts->bind("particles", "play",
                    [setPlaying](ScriptCall& call) { setPlaying(call, true); });
    m_scripts->bind("particles", "stop",
                    [setPlaying](ScriptCall& call) { setPlaying(call, false); });
    m_scripts->bind("particles", "clear", [this](ScriptCall& call) {
        const Entity entity = call.entity(1);
        if (!call.failed()) {
            m_particles->clear(entity);
        }
    });
    m_scripts->bind("particles", "count", [this](ScriptCall& call) {
        const Entity entity = call.isNil(1) ? kNullEntity : call.entity(1);
        if (!call.failed()) {
            call.push(static_cast<double>(m_particles->count(entity)));
        }
    });
}

void Game::bind3DScripts() {
    bindAnimationScripts();
    m_scripts->bind("camera", "ray", [this](ScriptCall& call) {
        const Vec2 pixel{static_cast<float>(call.number(1)), static_cast<float>(call.number(2))};
        if (!call.failed()) {
            const Ray ray = m_renderer3D.screenRay(pixel * uiScale());
            call.push(ray.origin);
            call.push(ray.direction);
        }
    });
    m_scripts->bind("camera", "pickGround", [this](ScriptCall& call) {
        const Vec2 pixel{static_cast<float>(call.number(1)), static_cast<float>(call.number(2))};
        const float height = call.isNil(3) ? 0.0f : static_cast<float>(call.number(3));
        if (call.failed()) {
            return;
        }
        const Ray ray = m_renderer3D.screenRay(pixel * uiScale());
        if (const auto t = intersect(ray, Plane{kUp, -height})) {
            call.push(ray.at(*t));
        } else {
            call.pushNil();
        }
    });
    m_scripts->bind("camera", "toScreen", [this](ScriptCall& call) {
        const Vec3 point = call.vec3(1);
        if (call.failed()) {
            return;
        }
        if (const auto p =
                worldToScreen(m_renderer3D.viewProjection(), point, m_renderer3D.outputSize())) {
            call.push(static_cast<double>(p->x / uiScale()));
            call.push(static_cast<double>(p->y / uiScale()));
        } else {
            call.pushNil();
        }
    });
}

void Game::dispatchContacts(const std::vector<ContactEvent>& contacts) {
    for (const ContactEvent& c : contacts) {
        // A handler may destroy either entity.
        if (m_world.alive(c.a) && m_world.alive(c.b)) {
            m_scripts->send(c.a, "onContact", c.b);
        }
        if (m_world.alive(c.a) && m_world.alive(c.b)) {
            m_scripts->send(c.b, "onContact", c.a);
        }
    }
}

void Game::bind2DScripts() {
    m_scripts->bind("camera", "toWorld", [this](ScriptCall& call) {
        const Vec2 pixel{static_cast<float>(call.number(1)), static_cast<float>(call.number(2))};
        if (!call.failed()) {
            call.push(m_renderer.screenToWorld(pixel * uiScale()));
        }
    });
    m_scripts->bind("camera", "toScreen", [this](ScriptCall& call) {
        const Vec2 point = call.vec2(1);
        if (!call.failed()) {
            const Vec2 pixel = m_renderer.worldToScreen(point);
            call.push(static_cast<double>(pixel.x / uiScale()));
            call.push(static_cast<double>(pixel.y / uiScale()));
        }
    });
    m_scripts->bind("physics", "raycast", [this](ScriptCall& call) {
        const Vec2 origin = call.vec2(1);
        const Vec2 direction = call.vec2(2);
        const float maxDistance = call.isNil(3) ? 1000.0f : static_cast<float>(call.number(3));
        const Entity ignore = call.isNil(4) ? kNullEntity : call.entity(4);
        if (call.failed()) {
            return;
        }
        if (const auto hit = m_physics2D->raycast(origin, direction, maxDistance, ignore)) {
            call.push(hit->entity);
            call.push(hit->point);
            call.push(hit->normal);
            call.push(static_cast<double>(hit->distance));
        } else {
            call.pushNil();
        }
    });
    m_scripts->bind("physics", "overlap", [this](ScriptCall& call) {
        const Vec2 center = call.vec2(1);
        const auto radius = static_cast<float>(call.number(2));
        if (!call.failed()) {
            call.push(m_physics2D->overlapCircle(center, radius));
        }
    });
    m_scripts->bind("physics", "impulse", [this](ScriptCall& call) {
        const Entity entity = call.entity(1);
        const Vec2 impulse = call.vec2(2);
        std::optional<Vec2> point;
        if (!call.isNil(3)) {
            point = call.vec2(3);
        }
        if (!call.failed()) {
            m_physics2D->addImpulse(entity, impulse, point);
        }
    });
    m_scripts->bind("physics", "gravity",
                    [this](ScriptCall& call) { call.push(m_physics2D->gravity()); });
    m_scripts->bind("physics", "setGravity", [this](ScriptCall& call) {
        const Vec2 gravity = call.vec2(1);
        if (!call.failed()) {
            m_physics2D->setGravity(gravity);
        }
    });
}

void Game::bindPhysicsScripts() {
    m_scripts->bind("physics", "raycast", [this](ScriptCall& call) {
        const Vec3 origin = call.vec3(1);
        const Vec3 direction = call.vec3(2);
        const float maxDistance = call.isNil(3) ? 1000.0f : static_cast<float>(call.number(3));
        const Entity ignore = call.isNil(4) ? kNullEntity : call.entity(4);
        if (call.failed()) {
            return;
        }
        if (const auto hit = m_physics->raycast(origin, direction, maxDistance, ignore)) {
            call.push(hit->entity);
            call.push(hit->point);
            call.push(hit->normal);
            call.push(static_cast<double>(hit->distance));
        } else {
            call.pushNil();
        }
    });
    m_scripts->bind("physics", "overlap", [this](ScriptCall& call) {
        const Vec3 center = call.vec3(1);
        const auto radius = static_cast<float>(call.number(2));
        if (!call.failed()) {
            call.push(m_physics->overlapSphere(center, radius));
        }
    });
    m_scripts->bind("physics", "impulse", [this](ScriptCall& call) {
        const Entity entity = call.entity(1);
        const Vec3 impulse = call.vec3(2);
        std::optional<Vec3> point;
        if (!call.isNil(3)) {
            point = call.vec3(3);
        }
        if (!call.failed()) {
            m_physics->addImpulse(entity, impulse, point);
        }
    });
    m_scripts->bind("physics", "gravity",
                    [this](ScriptCall& call) { call.push(m_physics->gravity()); });
    m_scripts->bind("physics", "setGravity", [this](ScriptCall& call) {
        const Vec3 gravity = call.vec3(1);
        if (!call.failed()) {
            m_physics->setGravity(gravity);
        }
    });
}

void Game::bindNavScripts() {
    m_scripts->bind("nav", "setDestination", [this](ScriptCall& call) {
        const Entity entity = call.entity(1);
        const Vec3 point = call.vec3(2);
        if (call.failed()) {
            return;
        }
        auto* agent = m_world.get<NavAgent>(entity);
        if (agent != nullptr) {
            agent->destination = point;
            agent->moving = true;
        }
        call.push(agent != nullptr);
    });
    m_scripts->bind("nav", "stop", [this](ScriptCall& call) {
        const Entity entity = call.entity(1);
        if (auto* agent = call.failed() ? nullptr : m_world.get<NavAgent>(entity)) {
            agent->moving = false;
        }
    });
    m_scripts->bind("nav", "findPath", [this](ScriptCall& call) {
        const Vec3 from = call.vec3(1);
        const Vec3 to = call.vec3(2);
        if (call.failed()) {
            return;
        }
        m_nav->update(m_world);
        if (auto path = m_nav->findPath(from, to)) {
            call.push(*path);
        } else {
            call.pushNil();
        }
    });
    m_scripts->bind("nav", "nearest", [this](ScriptCall& call) {
        const Vec3 point = call.vec3(1);
        const float range = call.isNil(2) ? 2.0f : static_cast<float>(call.number(2));
        if (call.failed()) {
            return;
        }
        m_nav->update(m_world);
        if (const auto p = m_nav->nearestPoint(point, range)) {
            call.push(*p);
        } else {
            call.pushNil();
        }
    });
    m_scripts->bind("nav", "randomPoint", [this](ScriptCall& call) {
        const Vec3 center = call.isNil(1) ? Vec3{} : call.vec3(1);
        const float radius = call.isNil(2) ? 0.0f : static_cast<float>(call.number(2));
        if (call.failed()) {
            return;
        }
        m_nav->update(m_world);
        if (const auto p = m_nav->randomPoint(center, radius)) {
            call.push(*p);
        } else {
            call.pushNil();
        }
    });
}

void Game::bindGridNavScripts() {
    m_scripts->bind("nav", "setDestination", [this](ScriptCall& call) {
        const Entity entity = call.entity(1);
        const Vec2 point = call.vec2(2);
        if (call.failed()) {
            return;
        }
        auto* agent = m_world.get<NavAgent2D>(entity);
        if (agent != nullptr) {
            agent->destination = point;
            agent->moving = true;
        }
        call.push(agent != nullptr);
    });
    m_scripts->bind("nav", "stop", [this](ScriptCall& call) {
        const Entity entity = call.entity(1);
        if (auto* agent = call.failed() ? nullptr : m_world.get<NavAgent2D>(entity)) {
            agent->moving = false;
        }
    });
    m_scripts->bind("nav", "findPath", [this](ScriptCall& call) {
        const Vec2 from = call.vec2(1);
        const Vec2 to = call.vec2(2);
        const bool diagonal = call.isNil(3) || call.boolean(3);
        if (call.failed()) {
            return;
        }
        if (auto path = GridNav::findPath(m_world, from, to, diagonal)) {
            call.push(*path);
        } else {
            call.pushNil();
        }
    });
}

void Game::setMouseCaptured(bool captured) {
    // With --touch the mouse is a finger, which has to be able to go everywhere.
    if (window() != nullptr && !config().touch) {
        SDL_SetWindowRelativeMouseMode(window(), captured);
    }
}

void Game::onFixedUpdate(double step) {
    const Profiler::Use use(m_profiler);
    const ProfileScope simulation("Simulation");
    const auto dt = static_cast<float>(step);
    m_simulating = true;
    for (const auto& tool : m_tools) {
        m_simulating = tool->shouldSimulate(*this) && m_simulating;
    }
    if (!m_simulating) {
        // Paused: input edges still expire, so a key pressed now is not
        // replayed as fresh when the simulation resumes.
        m_input.endStep();
        return;
    }
    m_inFixedStep = true;
    dispatchUiEvents();
    m_uiRects.clear();
    m_uiTexts.clear();
    {
        const ProfileScope scope("Transforms");
        snapshotTransforms(m_world);
        snapshotTransforms3D(m_world);
    }
    // Game time: scripts and systems see the scaled step; at 0 (a pause menu)
    // they still run, so they can unpause, but physics and navigation stop.
    const float gameDt = dt * m_timeScale;
    {
        const ProfileScope scope("Network");
        m_network.beginStep(m_world);
    }
    {
        const ProfileScope scope("Game code");
        onSimulate(gameDt);
    }
    {
        const ProfileScope scope("Scripts");
        m_scripts->update(gameDt);
        dispatchLanguage(); // after it, so that scripts of a game just loaded have started
    }
    if (m_renderAssets3D) {
        const ProfileScope scope("Animation");
        // Clips advance and bone attachments move, before children are placed.
        for (const AnimationEvent& event : updateAnimators(m_world, *m_renderAssets3D, gameDt)) {
            if (!m_world.alive(event.entity)) {
                continue;
            }
            if (event.kind == AnimationEvent::Kind::End) {
                std::vector<std::pair<std::string, std::string>> fields{{"clip", event.clip}};
                if (!event.state.empty()) {
                    fields.emplace_back("state", event.state);
                }
                if (!event.layer.empty()) {
                    fields.emplace_back("layer", event.layer);
                }
                m_scripts->send(event.entity, "onAnimationEnd", fields);
            } else {
                std::vector<std::pair<std::string, std::string>> fields{
                    {"state", event.state}, {"previous", event.previous}};
                if (!event.layer.empty()) {
                    fields.emplace_back("layer", event.layer);
                }
                m_scripts->send(event.entity, "onAnimationState", fields);
            }
        }
    }
    // Children follow what scripts moved before physics and navigation see them...
    {
        const ProfileScope scope("Transforms");
        updateTransforms(m_world);
    }
    {
        const ProfileScope scope("Splines");
        syncSplineCopies(m_world, prefabReader());
        stepSplines(gameDt); // riders move after their paths, and before physics
    }
    {
        const ProfileScope scope("Terrain");
        m_terrains->update(m_world); // digging, and splines that shape the ground
    }
    if (gameDt > 0.0f) {
        {
            const ProfileScope scope("Navigation");
            if (m_nav) {
                m_nav->step(m_world, gameDt);
            }
            if (m_gridNav) {
                m_gridNav->step(m_world, gameDt);
            }
        }
        {
            const ProfileScope scope("Physics");
            if (m_physics) {
                m_physics->step(m_world, gameDt);
                dispatchContacts(m_physics->contacts());
            }
            if (m_physics2D) {
                m_physics2D->step(m_world, gameDt);
                dispatchContacts(m_physics2D->contacts());
            }
        }
        const ProfileScope scope("Liquids");
        stepFluids(gameDt); // around where bodies are now; they feel it in the next step
    }
    // ...and what physics and navigation moved before cameras and rendering do.
    {
        const ProfileScope scope("Transforms");
        updateTransforms(m_world);
    }
    {
        const ProfileScope scope("Particles");
        for (const Entity done : m_particles->step(m_world, gameDt)) {
            if (m_world.alive(done)) {
                m_world.destroy(done);
            }
        }
    }
    // Bodies that walked through a cell's face continue in the next cell.
    const HyperStepResult hyperStep = m_hyper->step(m_world, gameDt);
    applyHyperStep(hyperStep);
    CameraRigContext rigs;
    rigs.viewport = (m_settings.use3D ? m_renderer3D.outputSize() : m_renderer.outputSize()) *
                    (1.0f / uiScale());
    rigs.pointerInside = window() != nullptr && m_input.pointerInside();
    updateCameraRigs(m_world, m_input, rigs, gameDt);
    {
        const ProfileScope scope("Audio");
        updateSpatialAudio(gameDt);
    }
    {
        const ProfileScope scope("Network");
        m_network.endStep(m_world, dt);
    }
    if (hyperStep.rebased || !hyperStep.jumps.empty()) {
        // The world was re-centered: draw it where it is now rather than
        // blending from where it was in the old frame.
        snapshotTransforms3D(m_world);
    }
    m_input.endStep();
    m_inFixedStep = false;

    if (m_pendingScene) {
        const std::string path = std::move(*m_pendingScene);
        m_pendingScene.reset();
        loadScene(path);
    }
    applyPendingSave();
}

void Game::onUpdate(double delta) {
    const Profiler::Use use(m_profiler);
    if (m_settings.hotReload) {
        const ProfileScope scope("Check for changed files");
        m_reloadTimer += delta;
        if (m_reloadTimer >= kReloadInterval) {
            m_reloadTimer = 0.0;
            m_assets.pollChanges();
            m_localization.reloadChanged();
        }
    }
    loadSavedLanguage();
    applyLanguage();
    if (m_pendingScene && !m_inFixedStep) {
        const std::string path = std::move(*m_pendingScene);
        m_pendingScene.reset();
        loadScene(path);
    }
    if (!m_inFixedStep) {
        applyPendingSave();
    }
    loadSavedBindings();
    {
        const ProfileScope scope("Audio streams");
        m_mixer.pumpStreams();
    }
    if (!m_audioDevice.isOpen()) {
        // No device (headless or no sound card): advance sounds on the game
        // clock so they still finish, exactly as they would with a device.
        m_silentFrames += delta * Mixer::kSampleRate;
        const auto frames = static_cast<std::size_t>(m_silentFrames);
        m_silentFrames -= static_cast<double>(frames);
        m_silentBuffer.resize(frames * Mixer::kChannels);
        m_mixer.mix(m_silentBuffer.data(), frames);
    }
    if (!config().screenshotPath.empty()) {
        const std::uint64_t shotFrame = config().maxFrames ? *config().maxFrames - 1 : 60;
        if (frameCount() == shotFrame) {
            m_renderer.requestScreenshot(config().screenshotPath);
        }
    }
    if (!m_tools.empty()) {
        const ProfileScope scope("Tools");
        for (const auto& tool : m_tools) {
            tool->onFrame(*this, delta);
        }
    }
    if (!m_simulating) {
        const ProfileScope scope("Paused world");
        // Nothing moves while paused, so draw exactly what is in the world
        // (an entity dragged in the editor must not blend from its old place),
        // with children following a parent dragged in the editor.
        m_hyper->sync(m_world);
        updateTransforms(m_world);
        syncSplineCopies(m_world, prefabReader());
        m_splines->preview(m_world);
        m_terrains->update(m_world);
        m_fluids->sync(m_world);
        snapshotTransforms(m_world);
        snapshotTransforms3D(m_world);
        // Effects keep playing while paused in the editor, as a live preview;
        // nothing is destroyed until the game runs.
        if (m_particles->needsCollider()) {
            if (m_physics) {
                m_physics->sync(m_world);
            }
            if (m_physics2D) {
                m_physics2D->sync(m_world);
            }
        }
        m_particles->step(m_world, static_cast<float>(delta));
    }
    m_wallTime += delta;
    m_touch->update(m_world, m_wallTime);
    updateScreen();
    followFrameRate(delta);
    renderFrame();
    endProfiledFrame();
}

void Game::renderFrame() {
    if (m_ui) {
        const ProfileScope scope("UI documents");
        m_ui->sync(m_world);
        m_ui->update();
    }
    const auto alpha = static_cast<float>(fixedAlpha());
    if (m_renderAssets3D) {
        const ProfileScope scope("3D world");
        m_renderAssets3D->setTime(m_wallTime);
        renderWorld3D(m_world, m_renderer3D, *m_renderAssets3D, alpha,
                      m_viewOverride3D ? &*m_viewOverride3D : nullptr, m_hyper.get(),
                      [this, alpha](Renderer3D& renderer) {
                          {
                              const ProfileScope liquids("Liquid surfaces");
                              m_fluidScene->draw3D(m_world, *m_fluids, renderer,
                                                   m_simulating ? alpha : 1.0f, m_wallTime);
                          }
                          const ProfileScope particles("Particles");
                          m_particles->draw3D(renderer, *m_renderAssets3D);
                      });
    }
    m_renderer.setShaderTime(static_cast<float>(m_wallTime));
    renderWorld(
        m_world, m_renderer, *m_textures, alpha,
        [this, alpha](Renderer2D& renderer) {
            m_splineShapes->draw(m_world, renderer, *m_textures, alpha);
            {
                const ProfileScope liquids("Liquid surfaces");
                m_fluidScene->draw2D(m_world, *m_fluids, renderer, m_simulating ? alpha : 1.0f);
            }
            {
                const ProfileScope particles("Particles");
                m_particles->draw2D(renderer, *m_textures);
            }
            {
                const ProfileScope game("Game drawing");
                onDraw(renderer);
            }
            for (const UiRect& rect : m_uiRects) {
                const float ui = uiScale();
                const Rect pixels{rect.pixels.x * ui, rect.pixels.y * ui, rect.pixels.w * ui,
                                  rect.pixels.h * ui};
                renderer.drawScreenRect(pixels, rect.color, 1000, rect.outline);
            }
            if (!m_text) {
                return;
            }
            std::optional<TextView3D> view3D;
            if (m_renderAssets3D) {
                view3D = TextView3D{m_renderer3D.viewProjection(), m_renderer3D.view().eye,
                                    m_renderer3D.outputSize()};
            }
            renderText(m_world, *m_text, alpha, view3D ? &*view3D : nullptr, &m_localization);
            for (const UiText& text : m_uiTexts) {
                TextStyle style = text.style;
                style.size *= uiScale();
                style.wrapWidth *= uiScale();
                m_text->drawScreen(text.text, text.position * uiScale(), text.pivot, style,
                                   text.layer);
            }
            drawTouchControls();
            if (m_ui) {
                m_ui->render();
            }
            if (m_profilerOverlay) {
                const ProfileScope overlay("Profiler");
                // Below the line the editor writes at the top of its scene view.
                m_profilerOverlay->draw(m_profiler, *m_text, m_tools.empty() ? 8.0f : 30.0f,
                                        m_renderer.gpuDevice() != nullptr,
                                        m_renderAssets3D ? &m_renderer3D : nullptr);
            }
        },
        m_viewOverride ? &*m_viewOverride : nullptr, m_shaders.get());
    if (m_text) {
        m_text->endFrame();
    }
}

void Game::releaseDevices() {
    m_network.stop();
    m_audioDevice.close();
    m_mixer.stopAll();
    // Textures and models hold GPU objects; drop them while the renderers still exist.
    m_ui.reset(); // before textures and the renderer: it owns UI textures
    m_particles->reset();
    m_particles->releaseTextures();
    m_fluidScene->releaseMeshes();
    m_textures.reset();
    m_shaders.reset();
    m_text.reset();
    m_renderAssets3D.reset();
    m_fluids->reset(); // before the physics worlds whose bodies it refers to
    m_physics.reset();
    m_physics2D.reset();
    m_nav.reset();
    m_gridNav.reset();
    m_renderer.setUnderlay(nullptr);
    m_renderer.setOverlay(nullptr);
    m_renderer3D.shutdown();
    m_renderer.shutdown();
}

void Game::onShutdown() {
    if (config().profile) {
        log::info("{}", m_profiler.report(1e9).text());
    }
    for (const auto& tool : m_tools) {
        tool->onShutdown(*this);
    }
    m_renderer.setOverlay(nullptr);
    m_tools.clear();
    releaseDevices();
}

void Game::onWaiting() {
    m_mixer.pumpStreams();
}

void Game::onPlatformEvent(const SDL_Event& event) {
    if (handleProfilerKey(event)) {
        return;
    }
    countFingers(event);
    SDL_Event copy = event;
    for (const auto& tool : m_tools) {
        if (tool->onEvent(*this, copy)) {
            return;
        }
    }
    if (handleTouch(copy)) {
        return;
    }
    if (copy.type == SDL_EVENT_RENDER_DEVICE_RESET) {
        restoreTextures();
    }
    if (m_input.wantsForCapture(copy)) {
        m_input.handleEvent(inInterfacePixels(copy)); // rebinding: the press is not for the UI
        return;
    }
    if (m_ui && m_ui->processEvent(copy)) {
        // The UI used it. Releases still reach the game so no key or button sticks.
        if (copy.type != SDL_EVENT_KEY_UP && copy.type != SDL_EVENT_MOUSE_BUTTON_UP) {
            return;
        }
    }
    m_input.handleEvent(inInterfacePixels(copy));
}

void Game::bindUiDocumentScripts() {
    // ui.setText(entity, id, text) and friends address an element by the id it
    // has in the entity's UiDocument. Each returns false if it does not exist.
    const auto elementCall = [this](std::string_view name, int strings, auto apply) {
        m_scripts->bind("ui", name, [this, strings, apply](ScriptCall& call) {
            const Entity e = call.entity(1);
            std::vector<std::string> args;
            for (int i = 0; i < strings; ++i) {
                args.push_back(call.isNil(2 + i) ? std::string() : call.string(2 + i));
            }
            if (call.failed()) {
                return;
            }
            call.push(m_ui != nullptr && apply(*m_ui, e, args, call));
        });
    };
    using Args = const std::vector<std::string>&;
    elementCall("setText", 2, [](UiSystem& ui, Entity e, Args a, ScriptCall&) {
        return ui.setText(e, a[0], a[1]);
    });
    elementCall("setRml", 2, [](UiSystem& ui, Entity e, Args a, ScriptCall&) {
        return ui.setRml(e, a[0], a[1]);
    });
    elementCall("setClass", 2, [](UiSystem& ui, Entity e, Args a, ScriptCall& call) {
        return ui.setClass(e, a[0], a[1], call.isNil(4) || call.boolean(4));
    });
    elementCall("setStyle", 3, [](UiSystem& ui, Entity e, Args a, ScriptCall&) {
        return ui.setStyle(e, a[0], a[1], a[2]);
    });
    elementCall("setAttribute", 3, [](UiSystem& ui, Entity e, Args a, ScriptCall&) {
        return ui.setAttribute(e, a[0], a[1], a[2]);
    });
    elementCall("setValue", 2, [](UiSystem& ui, Entity e, Args a, ScriptCall&) {
        return ui.setValue(e, a[0], a[1]);
    });
    m_scripts->bind("ui", "value", [this](ScriptCall& call) {
        const Entity e = call.entity(1);
        const std::string id = call.string(2);
        if (call.failed()) {
            return;
        }
        if (const auto v = m_ui ? m_ui->value(e, id) : std::nullopt) {
            call.push(*v);
        } else {
            call.pushNil();
        }
    });
    m_scripts->bind("ui", "pointerOver", [this](ScriptCall& call) {
        call.push(m_ui != nullptr && m_ui->pointerOverUi());
    });
}

void Game::dispatchUiEvents() {
    if (!m_ui) {
        return;
    }
    for (const UiEvent& event : m_ui->takeEvents()) {
        if (m_world.alive(event.entity)) {
            m_scripts->send(event.entity, "onUi",
                            {{"type", event.type}, {"id", event.id}, {"value", event.value}});
        }
    }
}

} // namespace splitter
