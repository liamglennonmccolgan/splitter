// The whole editor UI, run headless on every sample game: panels draw, the
// inspector shows every component, and play mode works with each game's C++.
#include "editor/EditorTestUtil.hpp"

#include "FpsGame.hpp"
#include "PlatformerGame.hpp"
#include "RtsGame.hpp"

#include <splitter/core/Licenses.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/editor/EditorCamera.hpp>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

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

TEST_CASE("Help > Third-Party Licenses lists the editor's libraries as editor-only") {
    const auto notices = splitter::linkedLicenses();
    const auto part = [&](std::string_view name) {
        const auto it =
            std::find_if(notices.begin(), notices.end(),
                         [&](const splitter::LicenseNotice& n) { return n.name == name; });
        return it == notices.end() ? std::string_view("missing") : it->part;
    };
    CHECK(part("Dear ImGui") == "editor");
    CHECK(part("ImGuizmo") == "editor");
    CHECK(part("FreeType") == "engine");

    const std::string root = test::sourceDir() + "/apps/crpg/assets";
    const auto settings = GameSettings::load(root);
    REQUIRE(settings.has_value());
    Game game(test::headlessConfig(*settings, 4), *settings);
    EditorOptions options;
    options.licenses = true;
    bool checked = false;
    test::runWithEditor(game,
                        {{3,
                          [&](Game&, EditorState&) {
                              CHECK(ImGui::FindWindowByName("Third-Party Licenses") != nullptr);
                              checked = true;
                          }}},
                        options);
    CHECK(checked);
}
