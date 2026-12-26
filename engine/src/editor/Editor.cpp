#include "splitter/editor/Editor.hpp"

#include "editor/EditorContext.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/render/Components.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/render/RenderSystem3D.hpp"
#include "splitter/spline/SplineSystem.hpp"

#include <ImGuizmo.h>
#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_impl_null.h>
#include <imgui_impl_sdl3.h>
#include <imgui_impl_sdlrenderer3.h>
#include <imgui_internal.h>

#include <algorithm>
#include <filesystem>
#include <string_view>
#include <utility>

namespace splitter {

using editor::Context;

struct Editor::Impl {
    EditorOptions options;
    Context ctx;
    ImGuiContext* imgui = nullptr;
    std::string iniPath;
    bool started = false;
};

namespace {

bool isMouseEvent(const SDL_Event& e) {
    return e.type == SDL_EVENT_MOUSE_MOTION || e.type == SDL_EVENT_MOUSE_BUTTON_DOWN ||
           e.type == SDL_EVENT_MOUSE_BUTTON_UP || e.type == SDL_EVENT_MOUSE_WHEEL;
}

bool isKeyboardEvent(const SDL_Event& e) {
    return e.type == SDL_EVENT_KEY_DOWN || e.type == SDL_EVENT_KEY_UP ||
           e.type == SDL_EVENT_TEXT_INPUT || e.type == SDL_EVENT_TEXT_EDITING;
}

bool isGamepadEvent(const SDL_Event& e) {
    return e.type >= SDL_EVENT_GAMEPAD_AXIS_MOTION && e.type < SDL_EVENT_FINGER_DOWN;
}

/// Moves a mouse event from window coordinates into the scene view, in pixels,
/// so the game sees positions relative to the picture it draws.
void toSceneView(const Context& ctx, SDL_Event& e) {
    auto convert = [&](float& x, float& y) {
        x = (x - ctx.viewPos.x) * ctx.pixelScale.x;
        y = (y - ctx.viewPos.y) * ctx.pixelScale.y;
    };
    switch (e.type) {
    case SDL_EVENT_MOUSE_MOTION:
        convert(e.motion.x, e.motion.y);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
    case SDL_EVENT_MOUSE_BUTTON_UP:
        convert(e.button.x, e.button.y);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        convert(e.wheel.mouse_x, e.wheel.mouse_y);
        break;
    default:
        break;
    }
}

void applyStyle() {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 2.0f;
    style.FrameRounding = 2.0f;
    style.TabRounding = 2.0f;
    style.ScrollbarRounding = 2.0f;
    style.WindowBorderSize = 1.0f;
}

/// Builds the default layout: hierarchy left, inspector right, assets and
/// console below, the scene in the middle.
void buildLayout(ImGuiID dock, const ImGuiViewport* viewport) {
    ImGui::DockBuilderRemoveNode(dock);
    ImGui::DockBuilderAddNode(dock, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(dock, viewport->WorkSize);
    ImGuiID center = dock;
    const ImGuiID left =
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Left, 0.18f, nullptr, &center);
    const ImGuiID right =
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Right, 0.28f, nullptr, &center);
    const ImGuiID bottom =
        ImGui::DockBuilderSplitNode(center, ImGuiDir_Down, 0.27f, nullptr, &center);
    ImGui::DockBuilderDockWindow("Hierarchy", left);
    ImGui::DockBuilderDockWindow("Inspector", right);
    ImGui::DockBuilderDockWindow("Effect", right);
    ImGui::DockBuilderDockWindow("Assets", bottom);
    ImGui::DockBuilderDockWindow("Console", bottom);
    // The central node stays empty: the dockspace leaves a hole there, and the
    // Scene view (an undecorated window kept over it) shows the game through it.
    ImGui::DockBuilderFinish(dock);
}

/// The clear color of the scene's camera, so the editor view looks like the game.
Color sceneClearColor(World& world, bool use3D) {
    Color color = use3D ? Camera3D{}.clearColor : Camera2D{}.clearColor;
    bool found = false;
    if (use3D) {
        world.each<Camera3D>([&](Entity, Camera3D& cam) {
            if (!found) {
                color = cam.clearColor;
                found = true;
            }
        });
    } else {
        world.each<Camera2D>([&](Entity, Camera2D& cam) {
            if (!found) {
                color = cam.clearColor;
                found = true;
            }
        });
    }
    return color;
}

} // namespace

// --- Context helpers -----------------------------------------------------------------------

namespace editor {

bool Context::is3D() const {
    return game->settings().use3D;
}

Vec2 Context::viewportPixels() const {
    return {std::max(1.0f, std::floor(viewSize.x * pixelScale.x)),
            std::max(1.0f, std::floor(viewSize.y * pixelScale.y))};
}

Vec2 Context::mousePixels() const {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    return {(mouse.x - viewPos.x) * pixelScale.x, (mouse.y - viewPos.y) * pixelScale.y};
}

ImVec2 Context::toScreen(Vec2 pixels) const {
    return {viewPos.x + pixels.x / pixelScale.x, viewPos.y + pixels.y / pixelScale.y};
}

float Context::markerSize() const {
    // About 24 pixels on screen, whatever the zoom.
    const float pixels = 24.0f * pixelScale.y;
    const float height = viewportPixels().y;
    if (is3D()) {
        const float visible = camera3D.orthographic ? camera3D.distance
                                                    : 2.0f * camera3D.distance *
                                                          std::tan(camera3D.fieldOfView * 0.5f);
        return visible * pixels / height;
    }
    return camera2D.viewHeight * pixels / height;
}

ModelBounds Context::modelBounds() const {
    Game* g = game;
    return [g](Entity e) -> std::optional<Aabb> {
        auto* models = g->renderAssets3D();
        const auto* mr = g->world().get<MeshRenderer>(e);
        if (models == nullptr || mr == nullptr) {
            return std::nullopt;
        }
        const Model* model = models->model(g->world(), e);
        return model == nullptr ? std::nullopt : std::optional<Aabb>(model->bounds);
    };
}

ExactPick Context::exactPick() const {
    Game* g = game;
    return [g](Entity e, const Ray& ray) -> std::optional<float> {
        auto* models = g->renderAssets3D();
        const Model* model = models != nullptr ? models->model(g->world(), e) : nullptr;
        const auto* t = g->world().get<Transform3D>(e);
        if (model == nullptr || t == nullptr) {
            return std::nullopt;
        }
        const Mat4 matrix =
            t->matrix() * Mat4::translation(g->world().get<MeshRenderer>(e)->offset);
        std::optional<float> best;
        for (const Model::Part& part : model->parts) {
            const MeshData& mesh = part.mesh.data();
            for (std::size_t i = 0; i + 2 < mesh.indices.size(); i += 3) {
                const auto corner = [&](std::size_t k) {
                    return transformPoint(matrix, mesh.vertices[mesh.indices[i + k]].position);
                };
                const Vec3 a = corner(0);
                const Vec3 ab = corner(1) - a;
                const Vec3 ac = corner(2) - a;
                const Vec3 normal = cross(ab, ac);
                const float facing = -dot(ray.direction, normal);
                if (facing <= 1e-12f) {
                    continue; // edge-on or seen from behind
                }
                const Vec3 from = ray.origin - a;
                const Vec3 turned = cross(from, ray.direction);
                const float u = dot(ac, turned) / facing;
                const float v = -dot(ab, turned) / facing;
                const float d = dot(from, normal) / facing;
                if (u >= 0.0f && v >= 0.0f && u + v <= 1.0f && d >= 0.0f && (!best || d < *best)) {
                    best = d;
                }
            }
        }
        return best;
    };
}

void Context::requestOpen(const std::string& path) {
    if (editor().dirty()) {
        pending = PendingAction{PendingAction::Kind::Open, path};
        return;
    }
    std::string error;
    if (!editor().open(path, &error)) {
        log::error("Cannot open '{}': {}", path, error);
        return;
    }
    camera2D.matchSceneCamera(game->world());
    camera3D.matchSceneCamera(game->world());
}

void Context::saveOrAsk() {
    if (editor().scenePath().empty()) {
        openSaveAs = true;
        return;
    }
    std::string error;
    if (!editor().save(&error)) {
        log::error("Cannot save: {}", error);
    }
}

void Context::frameSelected() {
    const Entity e = editor().selected();
    if (const SplineCurve* curve = game->splines().curve(game->world(), e)) {
        Aabb box;
        for (const SplineSample& s : curve->samples()) {
            box.add(s.position - Vec3{0.5f, 0.5f, 0.5f});
            box.add(s.position + Vec3{0.5f, 0.5f, 0.5f});
        }
        if (is3D()) {
            camera3D.frame(box);
        } else {
            camera2D.frame({box.min.x, box.min.y, box.max.x - box.min.x, box.max.y - box.min.y});
        }
        return;
    }
    if (is3D()) {
        if (const auto box = bounds3D(game->world(), e, modelBounds(), 1.0f)) {
            camera3D.frame(*box);
        }
    } else if (const auto rect = bounds2D(game->world(), e, 1.0f)) {
        camera2D.frame(*rect);
    }
}

void Context::rescanAssets() {
    namespace fs = std::filesystem;
    const fs::path root(game->assets().root());
    std::error_code ec;
    auto scan = [&](auto& self, const fs::path& dir, AssetEntry& into) -> void {
        std::vector<fs::directory_entry> items;
        for (const auto& item : fs::directory_iterator(dir, ec)) {
            items.push_back(item);
        }
        // Folders first, then files, each alphabetically.
        std::sort(items.begin(), items.end(), [](const auto& a, const auto& b) {
            if (a.is_directory() != b.is_directory()) {
                return a.is_directory();
            }
            return a.path().filename() < b.path().filename();
        });
        for (const auto& item : items) {
            const std::string name = item.path().filename().generic_string();
            if (name.empty() || name[0] == '.') {
                continue;
            }
            AssetEntry entry;
            entry.name = name;
            entry.path = fs::relative(item.path(), root, ec).generic_string();
            entry.folder = item.is_directory();
            if (entry.folder) {
                self(self, item.path(), entry);
            }
            into.children.push_back(std::move(entry));
        }
    };
    AssetEntry fresh;
    fresh.folder = true;
    fresh.name = root.filename().generic_string();
    scan(scan, root, fresh);
    assets = std::move(fresh);
}

} // namespace editor

// --- Editor ------------------------------------------------------------------------------

Editor::Editor(EditorOptions options) : m_impl(std::make_unique<Impl>()) {
    m_impl->options = std::move(options);
}

Editor::~Editor() {
    if (m_impl->imgui != nullptr) {
        ImGui::DestroyContext(m_impl->imgui);
    }
}

EditorState* Editor::state() {
    return m_impl->ctx.state ? &*m_impl->ctx.state : nullptr;
}

bool Editor::onStart(Game& game) {
    Context& ctx = m_impl->ctx;
    ctx.game = &game;
    ctx.state.emplace(game);
    ctx.headless = game.window() == nullptr || game.renderer().sdlRenderer() == nullptr;
    log::setListener(
        [&ctx](log::Level level, std::string_view text) { ctx.console.add(level, text); });

    IMGUI_CHECKVERSION();
    m_impl->imgui = ImGui::CreateContext();
    ImGui::SetCurrentContext(m_impl->imgui);
    ImGuizmo::SetImGuiContext(m_impl->imgui);
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable | ImGuiConfigFlags_NavEnableKeyboard;
    applyStyle();

    if (ctx.headless) {
        io.IniFilename = nullptr;
        ImGui_ImplNullPlatform_Init();
        ImGui_ImplNullRender_Init();
    } else {
        // The layout is saved per user, not in the game's folder.
        if (char* pref = SDL_GetPrefPath("Splitter", "Editor")) {
            m_impl->iniPath = std::string(pref) + "layout.ini";
            SDL_free(pref);
            io.IniFilename = m_impl->iniPath.c_str();
            ctx.resetLayout = !std::filesystem::exists(m_impl->iniPath);
        } else {
            io.IniFilename = nullptr;
        }
        const float scale = SDL_GetWindowDisplayScale(game.window());
        if (scale > 1.0f) {
            ImGui::GetStyle().ScaleAllSizes(scale);
            ImGui::GetStyle().FontScaleDpi = scale;
        }
        ImGui_ImplSDL3_InitForSDLRenderer(game.window(), game.renderer().sdlRenderer());
        ImGui_ImplSDLRenderer3_Init(game.renderer().sdlRenderer());
    }

    ctx.camera2D.matchSceneCamera(game.world());
    ctx.camera3D.matchSceneCamera(game.world());
    ctx.rescanAssets();
    if (!m_impl->options.select.empty()) {
        const Entity e = game.world().findByName(m_impl->options.select);
        if (e == kNullEntity) {
            log::warn("--select: no entity named '{}'", m_impl->options.select);
        }
        ctx.editor().select(e);
    }
    if (const std::string& brush = m_impl->options.brush; !brush.empty()) {
        ctx.brush.tool = editor::brushNamed(brush);
        if (ctx.brush.tool == editor::BrushTool::None) {
            log::warn("--brush: no brush named '{}'", brush);
        }
    }
    if (!m_impl->options.effect.empty()) {
        ctx.openEffect(m_impl->options.effect);
        editor::frameEffect(ctx);
    }
    if (m_impl->options.play) {
        ctx.editor().play();
    }
    m_impl->started = true;
    log::info("Editor ready: {} game '{}'", ctx.is3D() ? "3D" : "2D", game.settings().title);
    return true;
}

bool Editor::onEvent(Game& game, SDL_Event& event) {
    Context& ctx = m_impl->ctx;
    if (!m_impl->started) {
        return false;
    }
    ImGui::SetCurrentContext(m_impl->imgui);
    if (!ctx.headless) {
        ImGui_ImplSDL3_ProcessEvent(&event);
    }
    if (event.type == SDL_EVENT_QUIT && ctx.editor().dirty()) {
        log::warn("Quitting with unsaved changes to '{}'", ctx.editor().scenePath());
    }
    const bool input = isMouseEvent(event) || isKeyboardEvent(event) || isGamepadEvent(event);
    if (!input) {
        return false;
    }
    if (!ctx.editor().playing()) {
        // While editing, input drives the editor, never the game.
        return true;
    }
    const bool captured = game.window() != nullptr && SDL_GetWindowRelativeMouseMode(game.window());
    if (captured && event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE &&
        (event.key.mod & SDL_KMOD_SHIFT) != 0) {
        // Shift+Escape always frees a mouse the game has captured.
        game.setMouseCaptured(false);
        return true;
    }
    if (isMouseEvent(event)) {
        if (!captured && !ctx.sceneHovered) {
            // Over a panel: the game sees the pointer leave its view (stops RTS edge scrolling).
            game.input().setPointerInside(false);
            return true;
        }
        toSceneView(ctx, event);
        return false;
    }
    if (isKeyboardEvent(event)) {
        // Keys reach the game once the scene view has been clicked, unless a text field is in use.
        return !(ctx.sceneFocused || captured) || ImGui::GetIO().WantTextInput;
    }
    return false;
}

bool Editor::shouldSimulate(Game& /*game*/) {
    return m_impl->ctx.state && m_impl->ctx.editor().takeSimulationStep();
}

void Editor::onFrame(Game& game, double delta) {
    Context& ctx = m_impl->ctx;
    ImGui::SetCurrentContext(m_impl->imgui);
    ImGuiIO& io = ImGui::GetIO();
    if (ctx.headless) {
        ImGui_ImplNullPlatform_NewFrame();
        ImGui_ImplNullRender_NewFrame();
        io.DisplaySize = {static_cast<float>(game.settings().width),
                          static_cast<float>(game.settings().height)};
        io.DeltaTime = static_cast<float>(std::max(delta, 1e-4));
    } else {
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
    }
    ctx.pixelScale = io.DisplayFramebufferScale;
    if (ctx.pixelScale.x <= 0.0f || ctx.pixelScale.y <= 0.0f) {
        ctx.pixelScale = {1.0f, 1.0f};
    }
    ctx.assetRescanTimer += delta;
    if (ctx.assetRescanTimer > 2.0) {
        ctx.assetRescanTimer = 0.0;
        ctx.rescanAssets();
    }

    ImGui::NewFrame();
    ImGuizmo::BeginFrame();

    editor::drawMenuBar(ctx);
    const ImGuiID dock = ImGui::GetID("SplitterDockSpace");
    if (ctx.resetLayout) {
        buildLayout(dock, ImGui::GetMainViewport());
        ctx.resetLayout = false;
    }
    ImGui::DockSpaceOverViewport(dock, ImGui::GetMainViewport(),
                                 ImGuiDockNodeFlags_PassthruCentralNode |
                                     ImGuiDockNodeFlags_NoDockingOverCentralNode);
    if (const ImGuiDockNode* central = ImGui::DockBuilderGetCentralNode(dock)) {
        ctx.viewPos = central->Pos;
        ctx.viewSize = central->Size;
    } else {
        ctx.viewPos = ImGui::GetMainViewport()->WorkPos;
        ctx.viewSize = ImGui::GetMainViewport()->WorkSize;
    }
    editor::handleShortcuts(ctx);
    editor::drawScenePanel(ctx);
    editor::drawHierarchyPanel(ctx);
    editor::drawInspectorPanel(ctx);
    editor::drawEffectPanel(ctx);
    editor::drawAssetsPanel(ctx);
    editor::drawConsolePanel(ctx);
    editor::drawPopups(ctx);
    if (ctx.showDemo) {
        ImGui::ShowDemoWindow(&ctx.showDemo);
    }
    ImGui::Render();

    // The game draws into the scene view, from the editor camera unless playing.
    const Vec2 size = ctx.viewportPixels();
    game.renderer().setViewport(Rect{std::floor(ctx.viewPos.x * ctx.pixelScale.x),
                                     std::floor(ctx.viewPos.y * ctx.pixelScale.y), size.x, size.y});
    const bool editorView = !ctx.editor().playing() || ctx.editorCameraInPlay;
    if (ctx.is3D()) {
        game.setViewOverride3D(editorView ? std::optional<View3D>(ctx.camera3D.view(
                                                size, sceneClearColor(game.world(), true)))
                                          : std::nullopt);
    } else {
        game.setViewOverride(editorView ? std::optional<CameraView>(ctx.camera2D.view(
                                              sceneClearColor(game.world(), false)))
                                        : std::nullopt);
    }

    if (game.window() != nullptr) {
        const std::string& path = ctx.editor().scenePath();
        const std::string title = "Splitter Editor - " + game.settings().title + " - " +
                                  (path.empty() ? std::string("untitled") : path) +
                                  (ctx.editor().dirty() ? " *" : "");
        SDL_SetWindowTitle(game.window(), title.c_str());
    }
}

void Editor::onOverlay(Game& game) {
    if (m_impl->ctx.headless || !m_impl->started) {
        return;
    }
    ImGui::SetCurrentContext(m_impl->imgui);
    if (ImDrawData* data = ImGui::GetDrawData()) {
        ImGui_ImplSDLRenderer3_RenderDrawData(data, game.renderer().sdlRenderer());
    }
}

void Editor::onSceneLoaded(Game& /*game*/) {
    if (m_impl->ctx.state) {
        m_impl->ctx.editor().onSceneLoaded();
    }
}

void Editor::onShutdown(Game& game) {
    if (!m_impl->started) {
        return;
    }
    Context& ctx = m_impl->ctx;
    log::setListener({});
    ImGui::SetCurrentContext(m_impl->imgui);
    if (ctx.headless) {
        ImGui_ImplNullRender_Shutdown();
        ImGui_ImplNullPlatform_Shutdown();
    } else {
        ImGui_ImplSDLRenderer3_Shutdown();
        ImGui_ImplSDL3_Shutdown();
    }
    ImGui::DestroyContext(m_impl->imgui);
    m_impl->imgui = nullptr;
    game.renderer().setViewport(std::nullopt);
    game.setViewOverride(std::nullopt);
    game.setViewOverride3D(std::nullopt);
    m_impl->started = false;
}

bool editorRequested(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        if (std::string_view(argv[i]) == "--editor") {
            return true;
        }
    }
    return false;
}

EditorOptions editorOptions(int argc, char** argv) {
    EditorOptions options;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        if (arg == "--select" && i + 1 < argc) {
            options.select = argv[++i];
        } else if (arg == "--brush" && i + 1 < argc) {
            options.brush = argv[++i];
        } else if (arg == "--effect" && i + 1 < argc) {
            options.effect = argv[++i];
        } else if (arg == "--play") {
            options.play = true;
        }
    }
    return options;
}

Editor& attachEditor(Game& game, EditorOptions options) {
    auto editor = std::make_unique<Editor>(std::move(options));
    Editor& ref = *editor;
    game.addTool(std::move(editor));
    return ref;
}

} // namespace splitter
