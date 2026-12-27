// The main menu bar (File, Edit, View, Help), the play controls, keyboard
// shortcuts, and the file popups (Save As, New Scene, unsaved changes).
#include "editor/EditorContext.hpp"
#include "splitter/runtime/Game.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <array>

namespace splitter::editor {

namespace {

const char* kShortcutHelp = R"(Ctrl+S        Save scene
Ctrl+Z        Undo
Ctrl+Y        Redo (also Ctrl+Shift+Z)
Ctrl+D        Duplicate the selection
Delete        Delete the selection
Ctrl+P        Play / Stop
F             Frame the selection
W / E / R     Move / Rotate / Scale gizmo
Ctrl (drag)   Snap while dragging a gizmo

Splines (select one first)
  Click a point       Select it, to move, lean (Rotate), or widen (Scale) it
  Shift+click         Add a point on the path, or at its end
  Delete              Remove the selected point
  Esc                 Back to the whole spline
  Alt (drag handle)   Move one Bezier handle without the other

Terrain (select one first, then a brush in the Inspector)
  Drag                Use the brush
  Ctrl+drag           The opposite: lower, wipe, close, or remove
  Shift+drag          Smooth
  [ and ]             Smaller and larger brush
  Esc                 Put the brush away

Particle effects (double-click one in Assets)
  Click a curve       Add a key; drag it to move it, right-click to remove it
  Drag the gizmo      Move or turn the copy, with no entity selected

Scene view, 2D:  middle or right drag pans, wheel zooms
Scene view, 3D:  right drag orbits, right drag + WASD/QE flies,
                 middle drag pans, wheel zooms
Playing:         click the scene to give the game the keyboard;
                 Shift+Esc frees a captured mouse)";

void playControls(Context& ctx) {
    EditorState& ed = ctx.editor();
    const bool playing = ed.mode() == EditorState::Mode::Play;
    const bool paused = ed.mode() == EditorState::Mode::Pause;
    if (playing || paused) {
        if (ImGui::Button("Stop")) {
            ed.stop();
        }
        ImGui::SameLine();
        if (playing ? ImGui::Button("Pause") : ImGui::Button("Resume")) {
            playing ? ed.pause() : ed.play();
        }
    } else if (ImGui::Button("Play")) {
        ed.play();
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(!ed.playing());
    if (ImGui::Button("Step")) {
        ed.step();
    }
    ImGui::EndDisabled();
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) {
        ImGui::SetTooltip("Pause and run one simulation step");
    }
}

/// Shows the game in another of its languages. This is not kept for the next run.
void languageMenu(Context& ctx) {
    const Localization& localization = ctx.game->localization();
    if (!ImGui::BeginMenu("Language", !localization.languages().empty())) {
        return;
    }
    std::string chosen;
    const auto item = [&](const std::string& label, const std::string& code) {
        if (ImGui::MenuItem(label.c_str(), nullptr, localization.language() == code)) {
            chosen = code;
        }
    };
    for (const LanguageInfo& language : localization.languages()) {
        // The editor's font only has the letters up to U+00FF, whose UTF-8 bytes are below C4.
        const bool shown = std::none_of(language.name.begin(), language.name.end(), [](char c) {
            return static_cast<unsigned char>(c) >= 0xC4;
        });
        item(language.code + (shown ? "  " + language.name : ""), language.code);
    }
    ImGui::Separator();
    item("Stretched, with accents", std::string(Localization::kPseudoLanguage));
    ImGui::SetItemTooltip("Text that stays plain cannot be translated.\n"
                          "Text that is cut off will not fit in some languages.");
    ImGui::Separator();
    if (ImGui::MenuItem("Check Translations")) {
        localization.logProblems();
        ctx.showConsole = true;
    }
    ImGui::EndMenu();
    if (!chosen.empty()) {
        ctx.game->setLanguage(chosen);
    }
}

void gizmoControls(Context& ctx) {
    auto modeButton = [&](const char* label, GizmoOp op) {
        const bool active = ctx.gizmo == op && !brushActive(ctx);
        if (active) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        if (ImGui::Button(label)) {
            ctx.gizmo = op;
            ctx.brush.tool = BrushTool::None;
        }
        if (active) {
            ImGui::PopStyleColor();
        }
        ImGui::SameLine();
    };
    modeButton("Move", GizmoOp::Move);
    modeButton("Rotate", GizmoOp::Rotate);
    modeButton("Scale", GizmoOp::Scale);
    if (ImGui::Button(ctx.gizmoLocal ? "Local" : "World")) {
        ctx.gizmoLocal = !ctx.gizmoLocal;
    }
    ImGui::SameLine();
    ImGui::Checkbox("Snap", &ctx.snap);
}

} // namespace

void drawMenuBar(Context& ctx) {
    EditorState& ed = ctx.editor();
    // Tint the bar while playing, so it is obvious that changes will not be kept.
    const bool playing = ed.playing();
    if (playing) {
        ImGui::PushStyleColor(ImGuiCol_MenuBarBg, ImVec4{0.32f, 0.22f, 0.08f, 1.0f});
    }
    if (!ImGui::BeginMainMenuBar()) {
        if (playing) {
            ImGui::PopStyleColor();
        }
        return;
    }
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New Scene...")) {
            ctx.openNewScene = true;
        }
        if (ImGui::MenuItem("Save", "Ctrl+S", false, !playing)) {
            ctx.saveOrAsk();
        }
        if (ImGui::MenuItem("Save As...", nullptr, false, !playing)) {
            ctx.openSaveAs = true;
        }
        if (ImGui::MenuItem("Reload From Disk", nullptr, false, !ed.scenePath().empty())) {
            ctx.requestOpen(ed.scenePath());
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Quit")) {
            if (ed.dirty()) {
                ctx.pending = PendingAction{PendingAction::Kind::Quit, {}};
            } else {
                ctx.game->requestQuit();
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, ed.canUndo())) {
            ed.undo();
        }
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, ed.canRedo())) {
            ed.redo();
        }
        ImGui::Separator();
        if (ImGui::MenuItem("New Entity")) {
            const Vec3 at = ctx.is3D() ? ctx.camera3D.focus
                                       : Vec3{ctx.camera2D.center.x, ctx.camera2D.center.y, 0.0f};
            ed.createEntity("entity", at);
        }
        if (ImGui::MenuItem("New Spline")) {
            const Vec3 at = ctx.is3D() ? ctx.camera3D.focus
                                       : Vec3{ctx.camera2D.center.x, ctx.camera2D.center.y, 0.0f};
            ed.addComponent(ed.createEntity("spline", at), "Spline");
        }
        for (const auto& [label, name, component] : {std::array{"New Water", "water", "Water"},
                                                     std::array{"New Liquid", "liquid", "Fluid"}}) {
            if (ImGui::MenuItem(label)) {
                const Vec3 at = ctx.is3D()
                                    ? ctx.camera3D.focus
                                    : Vec3{ctx.camera2D.center.x, ctx.camera2D.center.y, 0.0f};
                ed.addComponent(ed.createEntity(name, at), component);
            }
        }
        if (ctx.is3D() && ImGui::MenuItem("New Terrain...", nullptr, false, !playing)) {
            ctx.openNewTerrain = true;
        }
        if (ctx.is3D() && ImGui::MenuItem("Scatter Prefabs", nullptr, false, !playing)) {
            ctx.brush.tool = BrushTool::Scatter;
        }
        if (ImGui::MenuItem("New Particle Effect...")) {
            ctx.requestNewEffect();
        }
        const bool selected = ed.selected() != kNullEntity;
        if (ImGui::MenuItem("Duplicate", "Ctrl+D", false, selected)) {
            ed.duplicate(ed.selected());
        }
        if (ImGui::MenuItem("Delete", "Delete", false, selected)) {
            ed.destroy(ed.selected());
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("View")) {
        ImGui::MenuItem("Hierarchy", nullptr, &ctx.showHierarchy);
        ImGui::MenuItem("Inspector", nullptr, &ctx.showInspector);
        ImGui::MenuItem("Effect", nullptr, &ctx.effect.open);
        ImGui::MenuItem("Assets", nullptr, &ctx.showAssets);
        ImGui::MenuItem("Console", nullptr, &ctx.showConsole);
        ImGui::Separator();
        ImGui::MenuItem("Grid", nullptr, &ctx.showGrid);
        ImGui::MenuItem("Editor Camera While Playing", nullptr, &ctx.editorCameraInPlay);
        if (ImGui::MenuItem("Match Game Camera")) {
            ctx.camera2D.matchSceneCamera(ctx.game->world());
            ctx.camera3D.matchSceneCamera(ctx.game->world());
        }
        if (ctx.is3D()) {
            ImGui::MenuItem("Orthographic", nullptr, &ctx.camera3D.orthographic);
        }
        ImGui::Separator();
        languageMenu(ctx);
        ImGui::Separator();
        if (ImGui::MenuItem("Reset Layout")) {
            ctx.resetLayout = true;
            ctx.showHierarchy = ctx.showInspector = ctx.showAssets = ctx.showConsole = true;
        }
        ImGui::MenuItem("ImGui Demo", nullptr, &ctx.showDemo);
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Help")) {
        ImGui::TextUnformatted(kShortcutHelp);
        ImGui::EndMenu();
    }

    ImGui::Separator();
    playControls(ctx);
    ImGui::Separator();
    gizmoControls(ctx);

    // Scene name and state on the right.
    const std::string& path = ed.scenePath();
    std::string status = (path.empty() ? std::string("untitled") : path) + (ed.dirty() ? " *" : "");
    if (playing) {
        status = (ed.mode() == EditorState::Mode::Play ? "PLAYING  " : "PAUSED  ") + status;
    }
    const float width = ImGui::CalcTextSize(status.c_str()).x;
    const float x = ImGui::GetWindowWidth() - width - ImGui::GetStyle().ItemSpacing.x * 2.0f;
    if (x > ImGui::GetCursorPosX()) {
        ImGui::SetCursorPosX(x);
    }
    ImGui::TextUnformatted(status.c_str());
    ImGui::EndMainMenuBar();
    if (playing) {
        ImGui::PopStyleColor();
    }
}

void handleShortcuts(Context& ctx) {
    EditorState& ed = ctx.editor();
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_P)) {
        ed.playing() ? ed.stop() : ed.play();
    }
    if (ed.playing() && ctx.sceneFocused) {
        // The game has the keyboard; only Ctrl+P (above) reaches the editor.
        return;
    }
    if (io.WantTextInput) {
        return;
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_S)) {
        ctx.saveOrAsk();
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Z)) {
        ed.undo();
    }
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_Y) ||
        ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_Z)) {
        ed.redo();
    }
    if (brushActive(ctx)) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket)) {
            ctx.brush.radius = std::max(ctx.brush.radius / 1.15f, 0.1f);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_RightBracket)) {
            ctx.brush.radius = std::min(ctx.brush.radius * 1.15f, 500.0f);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            ctx.brush.tool = BrushTool::None;
        }
    }
    const Entity selected = ed.selected();
    if (selected != kNullEntity) {
        if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiKey_D)) {
            ed.duplicate(selected);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Delete, false) && !ed.removeSplinePoint()) {
            ed.destroy(selected);
        }
        if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) {
            ed.selectSplinePoint(std::nullopt);
        }
    }
    // Single keys only when no modifier is held, and never while flying (right drag uses WASD).
    if (io.KeyMods == ImGuiMod_None && !ImGui::IsMouseDown(ImGuiMouseButton_Right)) {
        if (ImGui::IsKeyPressed(ImGuiKey_F, false) && selected != kNullEntity) {
            ctx.frameSelected();
        }
        if (ImGui::IsKeyPressed(ImGuiKey_W, false)) {
            ctx.gizmo = GizmoOp::Move;
            ctx.brush.tool = BrushTool::None;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_E, false)) {
            ctx.gizmo = GizmoOp::Rotate;
            ctx.brush.tool = BrushTool::None;
        }
        if (ImGui::IsKeyPressed(ImGuiKey_R, false)) {
            ctx.gizmo = GizmoOp::Scale;
            ctx.brush.tool = BrushTool::None;
        }
    }
}

void drawPopups(Context& ctx) {
    EditorState& ed = ctx.editor();
    if (ctx.openSaveAs) {
        ctx.openSaveAs = false;
        ctx.pathInput = ed.scenePath().empty() ? "scenes/untitled.json" : ed.scenePath();
        ctx.fileError.clear();
        ImGui::OpenPopup("Save Scene As");
    }
    if (ctx.openNewScene) {
        ctx.openNewScene = false;
        ctx.pathInput = "scenes/new_scene.json";
        ctx.fileError.clear();
        ImGui::OpenPopup("New Scene");
    }
    if (ctx.openNewTerrain) {
        ctx.openNewTerrain = false;
        ctx.pathInput = "terrain/ground.terrain.json";
        ctx.fileError.clear();
        ImGui::OpenPopup("New Terrain");
    }
    if (ctx.effect.openNew) {
        ctx.effect.openNew = false;
        ctx.fileError.clear();
        ImGui::OpenPopup("New Particle Effect");
    }
    if (ctx.pending) {
        ImGui::OpenPopup("Unsaved Changes");
    }

    auto pathPopup = [&](const char* title, const char* action, auto&& run, auto&& more) {
        if (!ImGui::BeginPopupModal(title, nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
            return;
        }
        ImGui::TextUnformatted("Asset path (relative to the game's assets folder):");
        ImGui::SetNextItemWidth(420.0f);
        if (ImGui::IsWindowAppearing()) {
            ImGui::SetKeyboardFocusHere();
        }
        const bool enter =
            ImGui::InputText("##path", &ctx.pathInput, ImGuiInputTextFlags_EnterReturnsTrue);
        more();
        if (!ctx.fileError.empty()) {
            ImGui::TextColored({1.0f, 0.45f, 0.4f, 1.0f}, "%s", ctx.fileError.c_str());
        }
        if (ImGui::Button(action) || enter) {
            ctx.fileError.clear();
            if (run(ctx.pathInput, &ctx.fileError)) {
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel") || ImGui::IsKeyPressed(ImGuiKey_Escape)) {
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    };
    const auto nothingMore = [] {};
    pathPopup(
        "Save Scene As", "Save",
        [&](const std::string& path, std::string* error) { return ed.saveAs(path, error); },
        nothingMore);
    pathPopup(
        "New Terrain", "Create",
        [&](const std::string& path, std::string* error) {
            const int cells = ctx.newTerrainCells;
            return ed.createTerrain(path, cells, cells, ctx.newTerrainCellSize, {}, error).valid();
        },
        [&] {
            ImGui::InputInt("cells along a side", &ctx.newTerrainCells, 32, 128);
            ImGui::InputFloat("meters per cell", &ctx.newTerrainCellSize, 0.25f, 1.0f, "%.2f");
            ctx.newTerrainCells = std::clamp(ctx.newTerrainCells, 1, TerrainData::kMaxCells);
            ctx.newTerrainCellSize = std::max(ctx.newTerrainCellSize, 0.01f);
            const double side = static_cast<double>(ctx.newTerrainCellSize) * ctx.newTerrainCells;
            ImGui::TextDisabled("%.0f x %.0f m", side, side);
        });
    pathPopup(
        "New Particle Effect", "Create",
        [&](const std::string& path, std::string* error) {
            return createNewEffect(ctx, path, error);
        },
        [&] { drawNewEffectChoices(ctx); });
    pathPopup(
        "New Scene", "Create",
        [&](const std::string& path, std::string* error) {
            if (!ed.newScene(path, error)) {
                return false;
            }
            ctx.camera2D.matchSceneCamera(ctx.game->world());
            ctx.camera3D.matchSceneCamera(ctx.game->world());
            return true;
        },
        nothingMore);

    if (ImGui::BeginPopupModal("Unsaved Changes", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::Text("'%s' has unsaved changes.",
                    ed.scenePath().empty() ? "untitled" : ed.scenePath().c_str());
        auto finish = [&] {
            const PendingAction action = *ctx.pending;
            ctx.pending.reset();
            ImGui::CloseCurrentPopup();
            if (action.kind == PendingAction::Kind::Quit) {
                ctx.game->requestQuit();
            } else {
                std::string error;
                if (!ed.open(action.path, &error)) {
                    log::error("Cannot open '{}': {}", action.path, error);
                }
                ctx.camera2D.matchSceneCamera(ctx.game->world());
                ctx.camera3D.matchSceneCamera(ctx.game->world());
            }
        };
        if (ImGui::Button("Save")) {
            std::string error;
            if (ed.save(&error)) {
                finish();
            } else {
                log::error("Cannot save: {}", error);
            }
        }
        ImGui::SameLine();
        if (ImGui::Button("Discard")) {
            finish();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) {
            ctx.pending.reset();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
}

} // namespace splitter::editor
