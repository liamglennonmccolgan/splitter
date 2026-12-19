// The whole editor UI, run headless on every sample game: panels draw, the
// inspector shows every component, and play mode works with each game's C++.
#include "editor/EditorTestUtil.hpp"

#include "FpsGame.hpp"
#include "PlatformerGame.hpp"
#include "RtsGame.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/editor/EditorCamera.hpp>
#include <splitter/scene/Scene.hpp>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

// After imgui.h, which ImGuizmo.h needs but does not include.
#include <ImGuizmo.h>

#include <cmath>
#include <map>
#include <utility>

using namespace splitter;

namespace {

template <typename G> void exerciseEditor(const std::string& sample, const std::string& select) {
    const std::string root = test::sourceDir() + "/apps/" + sample + "/assets";
    std::string error;
    const auto settings = GameSettings::load(root, &error);
    REQUIRE_MESSAGE(settings.has_value(), error);
    // Copy nothing to disk: this test never saves.
    G game(test::headlessConfig(*settings, 40), *settings);
    std::string before;
    bool checked = false;
    EditorOptions options;
    options.select = select;
    test::runWithEditor(
        game,
        {
            {3,
             [&](Game& g, EditorState& ed) {
                 for (const char* window : {"Scene", "Hierarchy", "Inspector", "Assets"}) {
                     CHECK_MESSAGE(ImGui::FindWindowByName(window) != nullptr, window);
                 }
                 CHECK(g.world().nameOf(ed.selected()) == select);
                 // The scene view, not the whole window, is what the game draws into.
                 REQUIRE(g.renderer().viewport().has_value());
                 CHECK(g.renderer().viewport()->w < static_cast<float>(g.settings().width));
                 before = ed.sceneJson();
                 ed.play();
             }},
            {30,
             [&](Game& g, EditorState& ed) {
                 CHECK(g.simulating());
                 ed.stop();
                 CHECK(ed.sceneJson() == before);
                 CHECK(g.world().nameOf(ed.selected()) == select);
                 CHECK(g.scripts().errorCount() == 0);
                 checked = true;
             }},
        },
        options);
    CHECK(checked);
}

} // namespace

TEST_CASE("the editor runs headless on the platformer sample (2D, its own C++)") {
    exerciseEditor<sample::PlatformerGame>("platformer", "player");
}

TEST_CASE("the editor runs headless on the FPS sample") {
    exerciseEditor<sample::FpsGame>("fps", "player");
}

TEST_CASE("the editor runs headless on the isometric RPG sample (data only)") {
    exerciseEditor<Game>("crpg", "hero");
}

TEST_CASE("the editor runs headless on the RTS sample") {
    exerciseEditor<sample::RtsGame>("rts", "camera");
}

TEST_CASE("clicking in the scene view selects what is under the mouse") {
    const std::string root = test::sourceDir() + "/apps/crpg/assets";
    const auto settings = GameSettings::load(root);
    REQUIRE(settings.has_value());
    Game game(test::headlessConfig(*settings, 12), *settings);
    ImVec2 target;
    bool checked = false;
    auto mouse = [](ImVec2 at, bool down) {
        ImGuiIO& io = ImGui::GetIO();
        io.AddMousePosEvent(at.x, at.y);
        io.AddMouseButtonEvent(ImGuiMouseButton_Left, down);
    };
    test::runWithEditor(
        game, {
                  {3,
                   [&](Game& g, EditorState& ed) {
                       CHECK(ed.selected() == kNullEntity);
                       // Where the editor camera (which starts at the game camera) shows the hero.
                       EditorCamera3D cam;
                       cam.matchSceneCamera(g.world());
                       const Rect view = *g.renderer().viewport();
                       const Vec3 hero =
                           g.world().get<Transform3D>(g.world().findByName("hero"))->position;
                       const auto pixel =
                           cam.worldToScreen(hero + Vec3{0.0f, 0.9f, 0.0f}, {view.w, view.h});
                       REQUIRE(pixel.has_value());
                       target = {view.x + pixel->x, view.y + pixel->y};
                       ImGui::GetIO().AddMousePosEvent(target.x, target.y);
                   }},
                  {4, [&](Game&, EditorState&) { mouse(target, true); }},
                  {5, [&](Game&, EditorState&) { mouse(target, false); }},
                  {7,
                   [&](Game& g, EditorState& ed) {
                       CHECK(g.world().nameOf(ed.selected()) == "hero");
                       checked = true;
                   }},
              });
    CHECK(checked);
}

TEST_CASE("clicking empty sky in a 2D level clears the selection") {
    const std::string root = test::sourceDir() + "/apps/platformer/assets";
    const auto settings = GameSettings::load(root);
    REQUIRE(settings.has_value());
    sample::PlatformerGame game(test::headlessConfig(*settings, 10), *settings);
    ImVec2 target;
    bool checked = false;
    EditorOptions options;
    options.select = "player";
    test::runWithEditor(game,
                        {
                            {3,
                             [&](Game& g, EditorState& ed) {
                                 CHECK(g.world().nameOf(ed.selected()) == "player");
                                 // The top middle of the view is sky (the level has no tiles
                                 // there).
                                 const Rect view = *g.renderer().viewport();
                                 target = {view.x + view.w * 0.5f, view.y + 30.0f};
                                 ImGui::GetIO().AddMousePosEvent(target.x, target.y);
                             }},
                            {4,
                             [&](Game&, EditorState&) {
                                 ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
                             }},
                            {5,
                             [&](Game&, EditorState&) {
                                 ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
                             }},
                            {7,
                             [&](Game&, EditorState& ed) {
                                 CHECK(ed.selected() == kNullEntity);
                                 checked = true;
                             }},
                        },
                        options);
    CHECK(checked);
}

namespace {

/// Finds a gizmo handle near the selected entity, drags it, and checks the
/// entity moved, stayed selected, and that one undo puts it back.
/// `locate` returns the entity's position and its pixel in the window.
template <typename Locate>
void dragGizmo(Game& game, const std::string& select, Locate locate, int frames) {
    EditorOptions options;
    options.select = select;
    enum class Phase { Find, Press, Drag, Release, Check, Done };
    Phase phase = Phase::Find;
    Vec3 before;
    ImVec2 center;
    ImVec2 handle;
    ImVec2 direction;
    int probe = 0;
    int wait = 0;
    bool started = false;

    auto step = [&](Game& g, EditorState& ed) {
        ImGuiIO& io = ImGui::GetIO();
        switch (phase) {
        case Phase::Find: {
            // Probe rings around the entity (8 directions, growing radius) until
            // ImGuizmo reports the mouse is over a handle.
            if (!started) {
                REQUIRE(g.world().nameOf(ed.selected()) == select);
                started = true;
                const auto [position, pixel] = locate(g);
                before = position;
                center = pixel;
            } else if (ImGuizmo::IsOver()) {
                phase = Phase::Press;
                break;
            } else {
                ++probe;
            }
            const float radius = 6.0f + 6.0f * static_cast<float>(probe / 8);
            REQUIRE_MESSAGE(radius < 200.0f, "no gizmo handle found near ", select);
            const float angle = 0.7853982f * static_cast<float>(probe % 8);
            direction = {std::cos(angle), std::sin(angle)};
            handle = {center.x + radius * direction.x, center.y + radius * direction.y};
            io.AddMousePosEvent(handle.x, handle.y);
            break;
        }
        case Phase::Press:
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
            phase = Phase::Drag;
            break;
        case Phase::Drag: {
            ++wait;
            const float along = 12.0f * static_cast<float>(wait);
            io.AddMousePosEvent(handle.x + along * direction.x, handle.y + along * direction.y);
            if (wait == 4) {
                CHECK(ImGuizmo::IsUsing());
                phase = Phase::Release;
            }
            break;
        }
        case Phase::Release:
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
            phase = Phase::Check;
            wait = 0;
            break;
        case Phase::Check:
            if (++wait < 3) {
                break;
            }
            {
                const Vec3 after = locate(g).first;
                const Vec3 moved = after - before;
                CHECK(moved.x * moved.x + moved.y * moved.y + moved.z * moved.z > 0.01f);
                // Releasing on the gizmo is not a click that changes the selection.
                CHECK(g.world().nameOf(ed.selected()) == select);
                // The whole drag is one undo step.
                REQUIRE(ed.canUndo());
                ed.undo();
                const Vec3 undone = locate(g).first;
                CHECK(undone.x == doctest::Approx(before.x));
                CHECK(undone.y == doctest::Approx(before.y));
                CHECK(undone.z == doctest::Approx(before.z));
            }
            phase = Phase::Done;
            break;
        case Phase::Done:
            break;
        }
    };
    std::map<int, test::FrameScript::Step> steps;
    for (int frame = 3; frame <= frames - 2; ++frame) {
        steps[frame] = step;
    }
    test::runWithEditor(game, std::move(steps), options);
    CHECK(phase == Phase::Done);
}

} // namespace

// The scene view's full-size button used to take every click, so ImGuizmo
// (which starts a drag only when no other item is hovered or active) never did.
TEST_CASE("dragging a 2D gizmo handle moves the entity, as one undo step") {
    const std::string root = test::sourceDir() + "/apps/platformer/assets";
    const auto settings = GameSettings::load(root);
    REQUIRE(settings.has_value());
    const int frames = 200;
    sample::PlatformerGame game(test::headlessConfig(*settings, frames), *settings);
    dragGizmo(
        game, "player",
        [](Game& g) {
            const Vec2 p = g.world().get<Transform2D>(g.world().findByName("player"))->position;
            EditorCamera2D cam;
            cam.matchSceneCamera(g.world());
            const Rect view = *g.renderer().viewport();
            const Vec2 pixel = cam.worldToScreen(p, {view.w, view.h});
            return std::pair{Vec3{p.x, p.y, 0.0f}, ImVec2{view.x + pixel.x, view.y + pixel.y}};
        },
        frames);
}

TEST_CASE("dragging a 3D gizmo handle moves the entity, as one undo step") {
    const std::string root = test::sourceDir() + "/apps/crpg/assets";
    const auto settings = GameSettings::load(root);
    REQUIRE(settings.has_value());
    const int frames = 200;
    Game game(test::headlessConfig(*settings, frames), *settings);
    dragGizmo(
        game, "hero",
        [](Game& g) {
            const Vec3 p = g.world().get<Transform3D>(g.world().findByName("hero"))->position;
            EditorCamera3D cam;
            cam.matchSceneCamera(g.world());
            const Rect view = *g.renderer().viewport();
            const auto pixel = cam.worldToScreen(p, {view.w, view.h});
            REQUIRE(pixel.has_value());
            return std::pair{p, ImVec2{view.x + pixel->x, view.y + pixel->y}};
        },
        frames);
}

TEST_CASE("typing a path into the Prefab field gives the entity the prefab's children") {
    const std::string root = test::sourceDir() + "/apps/crpg/assets";
    const auto settings = GameSettings::load(root);
    REQUIRE(settings.has_value());
    Game game(test::headlessConfig(*settings, 12), *settings);
    Entity lot = kNullEntity;
    bool checked = false;
    auto key = [](ImGuiKey k, bool down) { ImGui::GetIO().AddKeyEvent(k, down); };
    test::runWithEditor(
        game,
        {
            {2,
             [&](Game&, EditorState& ed) {
                 lot = ed.createEntity("lot");
                 REQUIRE(ed.addComponent(lot, "Prefab"));
             }},
            {3,
             [&](Game&, EditorState&) {
                 // The Inspector's Prefab > path field, as a click on it would.
                 const ImGuiWindow* inspector = ImGui::FindWindowByName("Inspector");
                 REQUIRE(inspector != nullptr);
                 ImGuiID id = ImHashStr("Prefab", 0, inspector->ID);
                 id = ImHashStr("path", 0, id);
                 id = ImHashStr("path", 0, id);
                 ImGui::ActivateItemByID(id);
             }},
            {5, [&](Game&,
                    EditorState&) { ImGui::GetIO().AddInputCharactersUTF8("prefabs/tree.json"); }},
            {6, [&](Game&, EditorState&) { key(ImGuiKey_Enter, true); }},
            {7, [&](Game&, EditorState&) { key(ImGuiKey_Enter, false); }},
            {9,
             [&](Game& g, EditorState& ed) {
                 World& w = g.world();
                 REQUIRE(w.alive(lot));
                 REQUIRE(w.has<Prefab>(lot));
                 CHECK(w.get<Prefab>(lot)->path == "prefabs/tree.json");
                 REQUIRE(w.childrenOf(lot).size() == 2);
                 CHECK(w.nameOf(w.childrenOf(lot)[0]) == "trunk");
                 CHECK(ed.sceneJson().find("removed") == std::string::npos);
                 checked = true;
             }},
        });
    CHECK(checked);
}
