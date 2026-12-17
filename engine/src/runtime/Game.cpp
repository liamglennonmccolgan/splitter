#include "splitter/runtime/Game.hpp"

#include "splitter/core/Log.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/render/Components.hpp"
#include "splitter/render/RenderSystem.hpp"
#include "splitter/scene/Scene.hpp"
#include "json/Json.hpp"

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
    const AssetManager assets(assetRoot);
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
    settings.hotReload = d.value("hotReload", settings.hotReload);
    return settings;
}

AppConfig GameSettings::appConfig() const {
    AppConfig config;
    config.title = title;
    config.width = width;
    config.height = height;
    return config;
}

// --- Game -------------------------------------------------------------------------------

Game::Game(AppConfig config, GameSettings settings)
    : Application(std::move(config)), m_settings(std::move(settings)),
      m_assets(m_settings.assetRoot) {
    m_textures = std::make_unique<AssetCache<Texture>>(
        m_assets, [this](const std::string& path) -> std::optional<Texture> {
            const auto bytes = m_assets.readText(path);
            return bytes ? m_renderer.loadTexture(*bytes) : std::nullopt;
        });
    m_sounds = std::make_unique<AssetCache<Sound>>(
        m_assets, [this](const std::string& path) -> std::optional<Sound> {
            const auto bytes = m_assets.readText(path);
            return bytes ? decodeSound(*bytes) : std::nullopt;
        });
    m_scripts = std::make_unique<ScriptEngine>(m_world, m_input, m_assets);
}

Game::~Game() = default;

void Game::registerAll(ComponentRegistry& registry) {
    registerRenderComponents(registry);
    registerScriptComponents(registry);
    registerComponents(registry);
}

bool Game::onStart() {
    registerAll(m_world.registry());
    bindEngineScripts();
    bindScripts(*m_scripts);

    if (!m_renderer.init(window())) {
        return false;
    }
    if (m_renderer.hasDevice()) {
        setFramesPacedExternally(true);
    }
    m_renderer.setHeadlessSize(m_settings.width, m_settings.height);
    if (!config().headless) {
        m_audioDevice.open(m_mixer);
    }

    if (!m_settings.inputMap.empty()) {
        loadInputMap();
        if (m_settings.hotReload) {
            m_inputWatch = m_assets.watch(m_settings.inputMap, [this] { loadInputMap(); });
        }
    }
    if (!m_settings.startScene.empty() && !loadScene(m_settings.startScene)) {
        releaseDevices();
        return false;
    }
    log::info("Game '{}' started from '{}'", m_settings.title, m_settings.assetRoot);
    return true;
}

bool Game::loadInputMap() {
    const auto text = m_assets.readText(m_settings.inputMap);
    if (!text) {
        return false;
    }
    std::string error;
    auto map = ActionMap::fromJson(*text, &error);
    if (!map) {
        log::error("{}: {}", m_settings.inputMap, error);
        return false;
    }
    m_input.setActionMap(std::move(*map));
    log::info("Loaded input map '{}' ({} actions)", m_settings.inputMap,
              m_input.actionMap().actions.size());
    return true;
}

bool Game::loadScene(std::string_view assetPath) {
    const std::string path(assetPath);
    const auto text = m_assets.readText(path);
    if (!text) {
        return false;
    }
    // Load into a scratch world first, so a broken file never wipes the current level.
    {
        World scratch;
        registerAll(scratch.registry());
        std::string error;
        if (!scene::load(scratch, *text, &error)) {
            log::error("{}: {}", path, error);
            return false;
        }
    }
    m_world.clear();
    m_scripts->reset();
    scene::load(m_world, *text);

    if (path != m_scenePath) {
        m_assets.unwatch(m_sceneWatch);
        m_sceneWatch = 0;
        m_scenePath = path;
        if (m_settings.hotReload) {
            m_sceneWatch = m_assets.watch(path, [this] { m_pendingScene = m_scenePath; });
        }
    }
    log::info("Loaded scene '{}' ({} entities)", path, m_world.size());
    onSceneLoaded();
    return true;
}

Mixer::VoiceId Game::playSound(std::string_view assetPath, float volume, bool loop) {
    const Sound* sound = m_sounds->get(assetPath);
    return sound == nullptr ? 0 : m_mixer.play(*sound, volume, loop);
}

void Game::bindEngineScripts() {
    m_scripts->bind("audio", "play", [this](ScriptCall& call) {
        const std::string path = call.string(1);
        const float volume = call.isNil(2) ? 1.0f : static_cast<float>(call.number(2));
        const bool loop = call.boolean(3);
        if (!call.failed()) {
            call.push(static_cast<double>(playSound(path, volume, loop)));
        }
    });
    m_scripts->bind("audio", "playing", [this](ScriptCall& call) {
        const auto voice = static_cast<Mixer::VoiceId>(call.number(1));
        call.push(!call.failed() && m_mixer.playing(voice));
    });
    m_scripts->bind("audio", "stop", [this](ScriptCall& call) {
        const auto voice = static_cast<Mixer::VoiceId>(call.number(1));
        if (!call.failed()) {
            m_mixer.stop(voice);
        }
    });
    m_scripts->bind("audio", "stopAll", [this](ScriptCall&) { m_mixer.stopAll(); });
    m_scripts->bind("scene", "load", [this](ScriptCall& call) {
        const std::string path = call.string(1);
        if (!call.failed()) {
            m_pendingScene = path;
        }
    });
    m_scripts->bind("scene", "current", [this](ScriptCall& call) { call.push(m_scenePath); });
    m_scripts->bind("game", "quit", [this](ScriptCall&) { requestQuit(); });
}

void Game::onFixedUpdate(double step) {
    const auto dt = static_cast<float>(step);
    m_inFixedStep = true;
    snapshotTransforms(m_world);
    onSimulate(dt);
    m_scripts->update(dt);
    m_input.endStep();
    m_inFixedStep = false;

    if (m_pendingScene) {
        const std::string path = std::move(*m_pendingScene);
        m_pendingScene.reset();
        loadScene(path);
    }
}

void Game::onUpdate(double delta) {
    if (m_settings.hotReload) {
        m_reloadTimer += delta;
        if (m_reloadTimer >= kReloadInterval) {
            m_reloadTimer = 0.0;
            m_assets.pollChanges();
        }
    }
    if (m_pendingScene && !m_inFixedStep) {
        const std::string path = std::move(*m_pendingScene);
        m_pendingScene.reset();
        loadScene(path);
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
    renderWorld(m_world, m_renderer, *m_textures, static_cast<float>(fixedAlpha()));
}

void Game::releaseDevices() {
    m_audioDevice.close();
    m_mixer.stopAll();
    // Textures hold GPU objects; drop them while the renderer still exists.
    m_textures.reset();
    m_renderer.shutdown();
}

void Game::onShutdown() {
    releaseDevices();
}

void Game::onPlatformEvent(const SDL_Event& event) {
    m_input.handleEvent(event);
}

} // namespace splitter
