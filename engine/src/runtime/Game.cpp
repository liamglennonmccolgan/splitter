#include "splitter/runtime/Game.hpp"

#include "splitter/camera/CameraRigs.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Reflection.hpp"
#include "splitter/physics/Physics.hpp"
#include "splitter/render/Components.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/render/Model.hpp"
#include "splitter/render/RenderSystem.hpp"
#include "splitter/render/RenderSystem3D.hpp"
#include "splitter/scene/Scene.hpp"
#include "json/Json.hpp"

#include <SDL3/SDL.h>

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
    const std::string graphics = d.value("graphics", std::string("2d"));
    if (graphics != "2d" && graphics != "3d") {
        if (error != nullptr) {
            *error = "\"graphics\" must be \"2d\" or \"3d\"";
        }
        return std::nullopt;
    }
    settings.use3D = graphics == "3d";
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
    registerRender3DComponents(registry);
    registerCameraComponents(registry);
    registerPhysicsComponents(registry);
    registerScriptComponents(registry);
    registerComponents(registry);
}

bool Game::onStart() {
    registerAll(m_world.registry());
    bindEngineScripts();
    bindScripts(*m_scripts);

    if (!m_renderer.init(window(), true, m_settings.use3D)) {
        return false;
    }
    if (m_renderer.hasDevice()) {
        setFramesPacedExternally(true);
    }
    m_renderer.setHeadlessSize(m_settings.width, m_settings.height);
    if (m_settings.use3D) {
        m_renderer3D.init(m_renderer);
        m_renderAssets3D = std::make_unique<RenderAssets3D>(m_renderer3D, m_assets);
        m_renderer.setUnderlay([this] { m_renderer3D.render(); });
        bind3DScripts();
        m_physics = std::make_unique<PhysicsWorld>();
        m_physics->setMeshSource([this](std::string_view name) -> std::optional<MeshData> {
            if (auto primitive = primitives::byName(name)) {
                return primitive;
            }
            const std::string path(name);
            const auto bytes = m_assets.readText(path);
            if (!bytes) {
                return std::nullopt;
            }
            std::string error;
            const auto model = loadGltf(
                *bytes, path, [this](std::string_view p) { return m_assets.readText(p); }, &error);
            if (!model) {
                log::error("{}: {}", path, error);
                return std::nullopt;
            }
            MeshData merged;
            for (const ModelPart& part : model->parts) {
                merged.append(part.mesh);
            }
            merged.computeBounds();
            return merged;
        });
        bindPhysicsScripts();
    }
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
    m_uiRects.clear();
    if (m_physics) {
        m_physics->clear();
    }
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
    m_scripts->bind("ui", "size", [this](ScriptCall& call) {
        const Vec2 size = m_renderer.outputSize();
        call.push(static_cast<double>(size.x));
        call.push(static_cast<double>(size.y));
    });
    m_scripts->bind("game", "quit", [this](ScriptCall&) { requestQuit(); });
    m_scripts->bind("input", "captureMouse",
                    [this](ScriptCall& call) { setMouseCaptured(call.boolean(1)); });
}

void Game::bind3DScripts() {
    m_scripts->bind("camera", "ray", [this](ScriptCall& call) {
        const Vec2 pixel{static_cast<float>(call.number(1)), static_cast<float>(call.number(2))};
        if (!call.failed()) {
            const Ray ray = m_renderer3D.screenRay(pixel);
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
        const Ray ray = m_renderer3D.screenRay(pixel);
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
            call.push(static_cast<double>(p->x));
            call.push(static_cast<double>(p->y));
        } else {
            call.pushNil();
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
    m_scripts->bind("physics", "overlapSphere", [this](ScriptCall& call) {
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

void Game::setMouseCaptured(bool captured) {
    if (window() != nullptr) {
        SDL_SetWindowRelativeMouseMode(window(), captured);
    }
}

void Game::onFixedUpdate(double step) {
    const auto dt = static_cast<float>(step);
    m_inFixedStep = true;
    m_uiRects.clear();
    snapshotTransforms(m_world);
    snapshotTransforms3D(m_world);
    onSimulate(dt);
    m_scripts->update(dt);
    if (m_physics) {
        m_physics->step(m_world, dt);
        for (const ContactEvent& c : m_physics->contacts()) {
            // A handler may destroy either entity.
            if (m_world.alive(c.a) && m_world.alive(c.b)) {
                m_scripts->send(c.a, "onContact", c.b);
            }
            if (m_world.alive(c.a) && m_world.alive(c.b)) {
                m_scripts->send(c.b, "onContact", c.a);
            }
        }
    }
    CameraRigContext rigs;
    rigs.viewport = m_settings.use3D ? m_renderer3D.outputSize() : m_renderer.outputSize();
    rigs.pointerInside = window() != nullptr && SDL_GetMouseFocus() == window();
    updateCameraRigs(m_world, m_input, rigs, dt);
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
    if (!config().screenshotPath.empty()) {
        const std::uint64_t shotFrame = config().maxFrames ? *config().maxFrames - 1 : 60;
        if (frameCount() == shotFrame) {
            m_renderer.requestScreenshot(config().screenshotPath);
        }
    }
    const auto alpha = static_cast<float>(fixedAlpha());
    if (m_renderAssets3D) {
        renderWorld3D(m_world, m_renderer3D, *m_renderAssets3D, alpha);
    }
    renderWorld(m_world, m_renderer, *m_textures, alpha, [this](Renderer2D& renderer) {
        for (const UiRect& rect : m_uiRects) {
            renderer.drawScreenRect(rect.pixels, rect.color, 1000, rect.outline);
        }
    });
}

void Game::releaseDevices() {
    m_audioDevice.close();
    m_mixer.stopAll();
    // Textures and models hold GPU objects; drop them while the renderers still exist.
    m_textures.reset();
    m_renderAssets3D.reset();
    m_physics.reset();
    m_renderer.setUnderlay(nullptr);
    m_renderer3D.shutdown();
    m_renderer.shutdown();
}

void Game::onShutdown() {
    releaseDevices();
}

void Game::onPlatformEvent(const SDL_Event& event) {
    m_input.handleEvent(event);
}

} // namespace splitter
