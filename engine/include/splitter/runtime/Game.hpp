#pragma once

#include "splitter/assets/AssetCache.hpp"
#include "splitter/assets/AssetManager.hpp"
#include "splitter/audio/Audio.hpp"
#include "splitter/core/Application.hpp"
#include "splitter/core/Profiler.hpp"
#include "splitter/ecs/World.hpp"
#include "splitter/loc/Localization.hpp"
#include "splitter/net/Session.hpp"
#include "splitter/physics/Contacts.hpp"
#include "splitter/platform/Input.hpp"
#include "splitter/render/Renderer2D.hpp"
#include "splitter/render/Renderer3D.hpp"
#include "splitter/render/Text.hpp"
#include "splitter/render/Texture.hpp"
#include "splitter/scene/Scene.hpp"
#include "splitter/script/ScriptEngine.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

/// Project settings, read from `game.json` at the root of a game's assets:
///
///     {
///       "title": "My Game",
///       "window": {"width": 1280, "height": 720},
///       "startScene": "scenes/level1.json",
///       "input": "config/input.json",
///       "graphics": "3d",       (or "2d", with "gpu": true for shaders and GPU particles)
///       "hotReload": true,
///       "quality": "high",       (how much work 3D may be: "high", "medium", "low", or settings;
///       "phoneQuality": "low",    on phones the second one counts; see render/Quality3D.hpp)
///       "localization": {"folder": "locales", "source": "en"},   (these are the defaults)
///       "uiScale": "auto",       (how large HUDs and menus are; see Game::uiScale)
///       "profilerKey": "F3"      (shows the profiler; "" for no key, for example in a release)
///     }
struct GameSettings {
    std::string assetRoot = ".";
    std::string title = "Splitter Game";
    int width = 1280;
    int height = 720;
    std::string startScene;
    std::string inputMap;
    /// "2d" (default) or "3d". 3D games get Renderer3D on the GPU (or the
    /// software fallback), camera rigs, and the `camera` script API; 2D still
    /// works on top for sprites and UI.
    bool use3D = false;
    /// 2D games: draw on the GPU API that 3D games use, which GPU particles and
    /// compressed textures need. Falls back to the usual renderer without it.
    bool useGpu = false;
    /// Pixels per interface pixel. Fixed is `uiScale`. Fit makes the interface grow and shrink
    /// with the screen, so that it always looks as it does in a window of `width` by `height`.
    /// Auto is Fit on phones and tablets, and a scale of 1 elsewhere.
    enum class UiScaling : std::uint8_t { Auto, Fit, Fixed };
    UiScaling uiScaling = UiScaling::Auto;
    float uiScale = 1.0f;
    /// What this device draws 3D with: "quality", or "phoneQuality" on phones and tablets.
    Quality3D quality = defaultQuality();
    /// Watch asset files and reload them when they change on disk. Never on Android, where they
    /// are inside the app.
    bool hotReload = true;
    /// Key that shows and hides the profiler. The game does not see it. Empty for none.
    std::string profilerKey = "F3";
    /// Folder for save games. Empty uses the platform's per-user data folder.
    std::string saveDirectory;
    AudioBuses audioBuses;
    /// Folder with a file for each language the game has (see Localization). It need not exist.
    std::string localeFolder = "locales";
    /// The language the game is written in, whose texts stand in for any that others lack.
    std::string sourceLanguage = "en";

    /// Reads `<assetRoot>/game.json`. Returns nullopt and fills `error` on failure.
    static std::optional<GameSettings> load(const std::string& assetRoot,
                                            std::string* error = nullptr);
    /// "low" on phones and tablets, and "high" elsewhere.
    static Quality3D defaultQuality();
    /// An AppConfig with this game's title and window size.
    [[nodiscard]] AppConfig appConfig() const;

private:
    bool loadQuality(const std::string& text, std::string* error);
};

/// A ready-to-use game application: wires input, the ECS world, assets with
/// hot reload, the 2D and 3D renderers, audio, Lua scripts, and scene files together.
///
/// Each fixed step runs, in order: onSimulate() (your C++ systems), every
/// entity's Lua script, navigation agents, physics, then camera rigs. Each frame then renders the
/// world: 3D first, then 2D sprites and UI on top.
///
/// Scripts get these extra functions on top of ScriptEngine's:
///   audio.play(path [, volume [, loop]]) -> voice, audio.playing(voice),
///   audio.play(path, options), audio.voice(id), audio.setVoice(id, options),
///   audio.seek(id, seconds), audio.bus(name), audio.setBus(name, options),
///   audio.stopBus(name), audio.stop(voice), audio.stopAll(),
///   scene.load(path), scene.current(), game.quit(),
///   assets.json(path) -> value, assets.text(path) -> text   (a data file of the game's own, or
///       nil), assets.list(folder) -> {paths}
///   input.captureMouse(on)  (hide the cursor and report only motion, for FPS look)
///   input.actions(), input.bindings(action), input.setBindings(action, bindings),
///   input.capture([devices]), input.captured(), and more for controls menus
///       (see "Rebinding controls" in docs/ARCHITECTURE.md)
///   ui.rect(x, y, w, h [, color [, outline]])  (a screen rectangle in pixels, drawn
///       until the next simulation step; call it from update for a HUD)
///   loc.text(key [, values]) -> text, loc.setLanguage(code), loc.languages(), and more
///       (see "Localization" in docs/ARCHITECTURE.md)
///   profiler.show([on]), profiler.visible(), profiler.begin(name), profiler.finish(),
///   profiler.stats()   (see "Profiling" in docs/ARCHITECTURE.md)
///   graphics.setQuality("low"), graphics.quality(), graphics.resolution() -> width, height
///       (see "Quality" in docs/ARCHITECTURE.md)
///   ui.size() -> width, height                 (of the screen, in interface pixels, as are all
///       positions scripts see: input.mouse, ui.rect, camera.toScreen; see Game::uiScale)
///   ui.safeArea() -> x, y, width, height       (of the screen, without a phone's notch)
///   input.device() -> "keyboard", "gamepad", or "touch"   (what the player used last)
///   input.pan() -> x, y, input.twist() -> angle  (two fingers dragging and turning)
///   input.setAction(action, strength)          (presses an action, for your own controls)
/// and, in 3D games:
///   camera.ray(x, y) -> origin, direction      (through a pixel)
///   camera.pickGround(x, y [, height]) -> point (where that ray meets a level plane, or nil)
///   camera.toScreen(point) -> x, y              (nil if behind the camera)
/// and, in 2D games:
///   camera.toWorld(x, y) -> point              (what is at a pixel: under the mouse, say)
///   camera.toScreen(point) -> x, y
/// and in every game (vectors are {x, y} in 2D games and {x, y, z} in 3D ones):
///   physics.raycast(origin, direction [, maxDistance [, ignore]])
///       -> entity, point, normal, distance       (nil if nothing is hit)
///   physics.overlap(center, radius) -> {entities}  (inside a circle or sphere)
///   physics.impulse(entity, impulse [, point])  (push a dynamic body)
///   physics.gravity() -> vector, physics.setGravity(vector)
///   nav.setDestination(entity, point) -> ok      (walk a NavAgent or NavAgent2D there)
///   nav.stop(entity)
///   nav.findPath(from, to) -> {points}           (nil if there is no way to start)
///   spline.length(entity), spline.at(entity, distance), spline.nearest(entity, point),
///   spline.pointDistance(entity, index)       (see "Splines" in docs/ARCHITECTURE.md)
/// and, in 3D games:
///   nav.nearest(point [, range]) -> point        (closest point on the navmesh, or nil)
///   nav.randomPoint([center, radius]) -> point   (a random walkable point, or nil)
///   terrain.at(point) -> position, normal, entity  (the ground above or below, or nil)
///   terrain.height(point), terrain.mask(point, name)
///   terrain.raise, level, smooth, roughen, paint (see "Terrain and foliage" in
///   docs/ARCHITECTURE.md)
/// and in every game again:
///   fluid.at(point) -> {fluid, depth, surface, velocity}   (the liquid there, or nil)
///   fluid.volume([entity [, center, size]])     (how much there is, or how much in a box)
///   fluid.add(entity, point, volume [, velocity]), fluid.remove(entity, point, radius),
///   fluid.push(point, radius, velocity), fluid.burst(point, radius, speed),
///   fluid.clear(entity)                       (see "Fluids" in docs/ARCHITECTURE.md)
/// Scripts on bodies get `self:onFluidEnter(event)` and `self:onFluidExit(event)`
/// when they go into a liquid and come out.
/// All scripts get `self:onSuspend()` when a phone puts the game in the background, where the
/// system may end it, and `self:onResume()` when it is back.
/// Scripts on entities with colliders get `self:onContact(other)` when they
/// start touching another body or enter a trigger.
class RenderAssets3D;
struct Model;
class Game;
class PhysicsWorld;
class PhysicsWorld2D;
class NavWorld;
class GridNav;
class TextRenderer;
class UiSystem;
class TouchControls;
class SaveStore;
class HyperSystem;
class ParticleSystem;
class SplineSystem;
class SplineShapes2D;
class TerrainSystem;
class FluidSystem;
class FluidScene;
class ProfilerOverlay;
struct HyperStepResult;

/// An add-on that watches and steers a running Game without the game's code
/// knowing about it. The editor is one; a profiler, a replay recorder, or a
/// network debugger could be others. Add tools with Game::addTool before run().
class GameTool {
public:
    GameTool() = default;
    virtual ~GameTool() = default;
    GameTool(const GameTool&) = delete;
    GameTool& operator=(const GameTool&) = delete;

    /// After the game has started: renderers, physics, and the first scene
    /// exist. Return false to abort start-up.
    virtual bool onStart(Game& /*game*/) { return true; }
    /// Every platform event, before the game's input sees it. The tool may
    /// change the event (the editor moves mouse positions into its scene view).
    /// Return true to swallow it.
    virtual bool onEvent(Game& /*game*/, SDL_Event& /*event*/) { return false; }
    /// Before each fixed step. Return false to skip the step (the editor
    /// pauses the game while you edit). Any tool saying no skips it.
    virtual bool shouldSimulate(Game& /*game*/) { return true; }
    /// Once per frame, before the world is rendered.
    virtual void onFrame(Game& /*game*/, double /*delta*/) {}
    /// After the world is drawn, with the whole window as the target and
    /// before the frame is presented (see Renderer2D::setOverlay).
    virtual void onOverlay(Game& /*game*/) {}
    /// After a scene (re)loads, from a file or from Game::loadSceneJson.
    virtual void onSceneLoaded(Game& /*game*/) {}
    /// Before the game frees its renderers and audio device.
    virtual void onShutdown(Game& /*game*/) {}
};

class Game : public Application {
public:
    Game(AppConfig config, GameSettings settings);
    ~Game() override;

    [[nodiscard]] net::Session& network() { return m_network; }
    [[nodiscard]] World& world() { return m_world; }
    [[nodiscard]] Input& input() { return m_input; }
    [[nodiscard]] AssetManager& assets() { return m_assets; }
    [[nodiscard]] Renderer2D& renderer() { return m_renderer; }
    [[nodiscard]] Renderer3D& renderer3D() { return m_renderer3D; }
    /// Models and textures for MeshRenderers. Null in 2D games.
    [[nodiscard]] RenderAssets3D* renderAssets3D() { return m_renderAssets3D.get(); }
    /// Rigid bodies and characters. Null in 2D games.
    [[nodiscard]] PhysicsWorld* physics() { return m_physics.get(); }
    /// 2D rigid bodies. Null in 3D games.
    [[nodiscard]] PhysicsWorld2D* physics2D() { return m_physics2D.get(); }
    /// Navmesh and NavAgents. Null in 2D games.
    [[nodiscard]] NavWorld* nav() { return m_nav.get(); }
    /// Tilemap paths and NavAgent2Ds. Null in 3D games.
    [[nodiscard]] GridNav* gridNav() { return m_gridNav.get(); }
    /// The hyperspace (HyperStructure, HyperBody) and HyperShape spin.
    [[nodiscard]] HyperSystem& hyper() { return *m_hyper; }
    /// ParticleEmitters and one-shot effects (explosions, impacts).
    [[nodiscard]] ParticleSystem& particles() { return *m_particles; }
    /// Followers riding splines, and every spline's curve in world space.
    [[nodiscard]] SplineSystem& splines() { return *m_splines; }
    /// The heights and masks behind Terrain components.
    [[nodiscard]] TerrainSystem& terrains() { return *m_terrains; }
    /// The liquid behind Fluid and Water components.
    [[nodiscard]] FluidSystem& fluids() { return *m_fluids; }
    /// The game's texts in the language being played (see setLanguage).
    [[nodiscard]] Localization& localization() { return m_localization; }
    [[nodiscard]] Mixer& mixer() { return m_mixer; }
    [[nodiscard]] ScriptEngine& scripts() { return *m_scripts; }
    [[nodiscard]] AssetCache<Texture>& textures() { return *m_textures; }
    /// 2D shaders by the path of their file, for SpriteShader and Renderer2D::setShader().
    [[nodiscard]] AssetCache<Shader2D>& shaders() { return *m_shaders; }
    /// Draws text (fonts, sizes, wrapping). Null before onStart and after shutdown.
    [[nodiscard]] TextRenderer* text() { return m_text.get(); }
    /// The game UI (UiDocument components). Null before onStart and after shutdown.
    [[nodiscard]] UiSystem* ui() { return m_ui.get(); }
    /// Fingers on the screen, and the on-screen controls they use.
    [[nodiscard]] TouchControls& touch() { return *m_touch; }
    /// Whether on-screen controls are showing: the player touched the screen last.
    [[nodiscard]] bool touchShown() const;

    /// Pixels per interface pixel. HUDs, menus, on-screen controls, and everything scripts see
    /// are measured in interface pixels, so that they are not tiny on a phone, whose pixels are.
    /// `uiScale` in game.json sets it: "auto", "fit", or a number (see GameSettings::UiScaling).
    [[nodiscard]] float uiScale() const { return m_renderer.uiScale(); }
    /// The size of the screen in interface pixels, which input().mousePosition() is measured in.
    [[nodiscard]] Vec2 uiSize() const { return m_renderer.outputSize() * (1.0f / uiScale()); }
    [[nodiscard]] AssetCache<Sound>& sounds() { return *m_sounds; }
    [[nodiscard]] const GameSettings& settings() const { return m_settings; }

    /// Where the time goes, on the CPU and the GPU. Measures while enabled:
    /// showProfiler does that, or setEnabled to measure without showing it.
    [[nodiscard]] Profiler& profiler() { return m_profiler; }
    /// Shows the profiler over the game, and turns it on or off with it (it
    /// stays on in games started with --profile).
    void showProfiler(bool show);
    [[nodiscard]] bool profilerVisible() const { return m_profilerOverlay != nullptr; }

    /// How much work 3D pictures may be, for a graphics menu. The game does not remember it.
    void setQuality(const Quality3D& quality);

    /// Replaces the world with a scene file and watches the file for changes.
    /// Takes effect at once outside a simulation step; scripts should use
    /// scene.load, which waits for the end of the step. On error the current
    /// world is kept.
    bool loadScene(std::string_view assetPath);
    /// Creates an entity from a prefab file (see scene::Prefab). kNullEntity on error.
    Entity spawnPrefab(std::string_view assetPath, std::string* error = nullptr);
    /// Reads prefab files from this game's assets (for scene::load and scene::save).
    [[nodiscard]] PrefabReader prefabReader();

    /// Save slots for this game (see SaveStore).
    [[nodiscard]] SaveStore& saves();
    /// Keeps the player's changed controls for the next run, in a `settings`
    /// folder beside the save slots. They load on their own at startup, except
    /// in headless runs that set no saveDirectory (so tests see the defaults).
    bool saveBindings();
    /// Changes the language, everywhere at once: texts, documents, fonts, and assets that have a
    /// version for it. Scripts are told by `onLanguage(code)` in the next step. False if the game
    /// has nothing near that language.
    bool setLanguage(std::string_view code);
    /// Keeps the language for the next run, beside the saved controls. A game starts in, from
    /// first to last: AppConfig::language, the saved one, the first of the player's system
    /// languages that it has, its source language. Headless runs skip the middle two, except that
    /// with a saveDirectory they read the saved one.
    bool saveLanguage();
    /// Saves the world, the current scene path, the time scale, and every
    /// script's `onSave()` table to a slot. Returns false on failure.
    bool saveGame(std::string_view slot);
    /// Loads a slot written by saveGame: at the end of the current step (or
    /// now, outside a step), the world is replaced and each script gets
    /// `onLoad(state)` after `start`. Returns false if the slot is missing.
    bool loadGame(std::string_view slot);
    /// Replaces the world with scene JSON that is not (or not yet) a file: an
    /// editor's undo step, a level restored after play-testing, a generated
    /// level. A non-empty `assetPath` becomes currentScene() and is watched for
    /// changes; an empty one keeps the current path. On error the current
    /// world is kept and `error` says why.
    bool loadSceneJson(std::string_view json, std::string_view assetPath = {},
                       std::string* error = nullptr);
    [[nodiscard]] const std::string& currentScene() const { return m_scenePath; }

    /// Draws the 2D world from this view instead of the scene's Camera2D
    /// (editor cameras, cutscenes, debug views). nullopt returns to the scene camera.
    void setViewOverride(std::optional<CameraView> view) { m_viewOverride = view; }
    /// The same for 3D: replaces the Camera3D's view and projection.
    void setViewOverride3D(std::optional<View3D> view) { m_viewOverride3D = view; }

    /// Takes ownership of a tool (see GameTool). Call before run(). Tools are
    /// destroyed when the game shuts down, while its renderers still exist.
    void addTool(std::unique_ptr<GameTool> tool);
    /// False while a tool is pausing the simulation (for example, the editor
    /// outside play mode).
    [[nodiscard]] bool simulating() const { return m_simulating; }
    /// Speed of game time: 1 normal, 0.5 slow motion, 0 paused (scripts still
    /// run with dt = 0, so a pause menu can resume; physics and navigation stop).
    void setTimeScale(float scale) { m_timeScale = scale > 0.0f ? scale : 0.0f; }
    [[nodiscard]] float timeScale() const { return m_timeScale; }
    /// The game's own registration, for tools that build a scratch world
    /// with the same components (the editor validates scene files this way).
    void registerAllComponents(ComponentRegistry& registry) { registerAll(registry); }

    /// Hides the cursor and keeps it in the window, reporting only motion (FPS look).
    void setMouseCaptured(bool captured);

    /// Plays a sound by asset path. Returns 0 if it cannot be loaded.
    Mixer::VoiceId playSound(std::string_view assetPath, const VoiceOptions& options);
    Mixer::VoiceId playSound(std::string_view assetPath, float volume = 1.0f, bool loop = false);

protected:
    /// Register your own components here; they then work in scenes and scripts.
    virtual void registerComponents(ComponentRegistry& /*registry*/) {}
    /// Bind extra Lua functions here. Runs after the renderers, physics, and
    /// navigation exist, so it may use physics() and nav().
    virtual void bindScripts(ScriptEngine& /*scripts*/) {}
    /// Your C++ systems, once per fixed step, before scripts.
    virtual void onSimulate(float /*dt*/) {}
    /// Your own 2D drawing, once per frame, over the world and under the UI documents. Layers
    /// still decide what covers what, so give text and panels one of 1000 or more.
    virtual void onDraw(Renderer2D& /*renderer*/) {}
    /// After a scene (re)loads.
    virtual void onSceneLoaded() {}

    bool onStart() override;
    void onFixedUpdate(double step) override;
    void onUpdate(double delta) override;
    void onShutdown() override;
    void onPlatformEvent(const SDL_Event& event) override;
    void onWaiting() override;
    Profiler* waitProfiler() override { return &m_profiler; }
    /// Lets go of all input, and calls `onSuspend` and `onResume` in scripts.
    void onSuspend() override;
    void onResume() override;

private:
    void registerAll(ComponentRegistry& registry);
    void bindEngineScripts();
    void bindAudioScripts();
    void updateSpatialAudio(float dt);
    void resetSpatialAudio();
    void bind3DScripts();
    void bindAnimationScripts();
    /// The entity's MeshRenderer model, if it has a rig to animate.
    [[nodiscard]] const Model* animatedModel(Entity entity);
    void bindPhysicsScripts();
    void bind2DScripts();
    void bindNavScripts();
    void bindGridNavScripts();
    /// A model's triangles, one MeshData per part, for colliders and the navmesh.
    std::vector<MeshData> loadMeshParts(std::string_view name);
    void dispatchContacts(const std::vector<ContactEvent>& contacts);
    /// Sends clicks and form changes from UI documents to their entities' scripts.
    void dispatchUiEvents();
    void bindUiDocumentScripts();
    void bindSaveScripts();
    void bindNdimScripts();
    void bindParticleScripts();
    void bindSplineScripts();
    void bindTerrainScripts();
    /// What was done to a terrain since its file was read, for saved games ("" for nothing).
    std::string terrainChanges(Entity entity);
    void restoreTerrain(Entity entity, const std::string& changes);
    void bindFluidScripts();
    /// Moves liquids and tells scripts about what went in and out of them.
    void stepFluids(float dt);
    /// Moves SplineFollowers and tells their scripts about ends reached.
    void stepSplines(float dt);
    /// Carries velocities and cameras along when bodies cross cells.
    void applyHyperStep(const HyperStepResult& result);
    void applyPendingSave();
    bool loadInputMap();
    /// Applies the player's saved bindings once the save folder is readable.
    void loadSavedBindings();
    /// Finds the game's languages and starts in the right one.
    void startLocalization();
    /// Applies the player's saved language once the save folder is readable.
    void loadSavedLanguage();
    /// Brings fonts, documents, and assets into the current language, if it changed.
    void applyLanguage();
    /// Tells scripts about a language change.
    void dispatchLanguage();
    void bindLocalizationScripts();
    /// The player's settings. They sit beside the save slots, not among them, so that save.list()
    /// stays the player's own saves.
    [[nodiscard]] SaveStore settingsStore();
    void bindInputScripts();
    void bindGraphicsScripts();
    void startGraphics();
    /// Lowers and raises the resolution of 3D, where the quality allows it.
    void followFrameRate(double delta);
    void bindProfilerScripts();
    /// Finds the interface scale and the safe area for the screen as it is now.
    void updateScreen();
    /// Gives fingers to the touch controls. True if the event was for them.
    bool handleTouch(const SDL_Event& event);
    /// The event as Input takes it, with positions in interface pixels.
    [[nodiscard]] SDL_Event inInterfacePixels(const SDL_Event& event) const;
    void drawTouchControls();
    /// Makes textures again after the graphics device lost them.
    void restoreTextures();
    /// Calls a method without arguments in every script that has it.
    void tellScripts(std::string_view method);
    /// True if the event was the profiler's key.
    bool handleProfilerKey(const SDL_Event& event);
    /// Four fingers at once are the profiler's key on a touch screen.
    void countFingers(const SDL_Event& event);
    /// Ends the measured frame, and collects what the GPU has finished.
    void endProfiledFrame();
    void renderFrame();
    /// Frees GPU and audio resources while SDL is still running.
    void releaseDevices();

    GameSettings m_settings;
    AssetManager m_assets;
    Localization m_localization{m_assets};
    World m_world;
    net::Session m_network;
    Input m_input;
    // Declared before the caches so GPU textures are destroyed before the renderers.
    Renderer2D m_renderer;
    Renderer3D m_renderer3D;
    std::unique_ptr<RenderAssets3D> m_renderAssets3D;
    std::unique_ptr<PhysicsWorld> m_physics;
    std::unique_ptr<PhysicsWorld2D> m_physics2D;
    std::unique_ptr<NavWorld> m_nav;
    std::unique_ptr<GridNav> m_gridNav;
    std::unique_ptr<HyperSystem> m_hyper;
    std::unique_ptr<ParticleSystem> m_particles;
    std::unique_ptr<SplineSystem> m_splines;
    std::unique_ptr<SplineShapes2D> m_splineShapes;
    std::unique_ptr<TerrainSystem> m_terrains;
    std::unique_ptr<FluidSystem> m_fluids;
    std::unique_ptr<FluidScene> m_fluidScene;
    double m_wallTime = 0.0; ///< seconds since the start, paused or not
    struct TrackedSound {
        Mixer::VoiceId id = 0;
        std::string sound;
        Vec3 position;
        bool seen = false;
    };
    std::map<std::uint64_t, TrackedSound> m_sources;
    Entity m_listenerEntity;
    Vec3 m_listenerPosition;
    Mixer m_mixer;
    AudioDevice m_audioDevice;
    std::unique_ptr<AssetCache<Texture>> m_textures;
    std::unique_ptr<AssetCache<Shader2D>> m_shaders;
    std::unique_ptr<TextRenderer> m_text;
    std::unique_ptr<UiSystem> m_ui;
    std::unique_ptr<TouchControls> m_touch;
    std::unique_ptr<AssetCache<Sound>> m_sounds;
    std::unique_ptr<ScriptEngine> m_scripts;

    Profiler m_profiler;
    ResolutionGovernor m_governor;
    int m_shorterSide = 0; ///< of the screen, that m_governor was started for
    /// Fingers on the screen, to count them.
    std::set<std::uint64_t> m_fingers;
    std::unique_ptr<ProfilerOverlay> m_profilerOverlay; ///< exists while shown
    std::vector<std::unique_ptr<GameTool>> m_tools;
    std::optional<CameraView> m_viewOverride;
    std::optional<View3D> m_viewOverride3D;
    bool m_simulating = true;
    float m_timeScale = 1.0f;
    std::string m_scenePath;
    AssetManager::WatchId m_sceneWatch = 0;
    std::vector<AssetManager::WatchId> m_prefabWatches;
    /// Prefabs that spawnPrefab() has used, and which of their files are watched.
    scene::PrefabCache m_spawned;
    std::set<std::string, std::less<>> m_spawnedWatched;
    std::unique_ptr<SaveStore> m_saves;
    bool m_bindingsPending = false;
    bool m_languagePending = false;      ///< the saved one is not read yet
    bool m_tellLanguage = false;         ///< scripts have not heard of the change
    std::uint64_t m_languageVersion = 0; ///< what applyLanguage() last applied
    std::optional<std::string> m_pendingSave;
    std::vector<Entity> m_loadedEntities;
    AssetManager::WatchId m_inputWatch = 0;
    std::optional<std::string> m_pendingScene;
    struct UiRect {
        Rect pixels;
        Color color;
        bool outline = false;
    };
    std::vector<UiRect> m_uiRects;
    struct UiText {
        std::string text;
        Vec2 position;
        Vec2 pivot;
        TextStyle style;
        int layer = 1000;
    };
    std::vector<UiText> m_uiTexts;
    bool m_inFixedStep = false;
    double m_reloadTimer = 0.0;
    double m_silentFrames = 0.0;
    std::vector<float> m_silentBuffer;
};

} // namespace splitter
