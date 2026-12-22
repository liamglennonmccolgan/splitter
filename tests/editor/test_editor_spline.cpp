// Editing splines in the editor: the point operations, and the mouse and
// keyboard in the scene view, in 2D and 3D.
#include "editor/EditorTestUtil.hpp"

#include <splitter/ecs/Hierarchy.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/editor/EditorCamera.hpp>
#include <splitter/editor/Picking.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/render/SplineMesh.hpp>
#include <splitter/scene/SplineCopies.hpp>
#include <splitter/spline/Spline.hpp>

#include <doctest/doctest.h>
#include <imgui.h>

#include <ImGuizmo.h>

#include <cmath>

using namespace splitter;

namespace {

struct Fixture {
    test::TempDir dir;
    std::optional<GameSettings> settings;
    Fixture(const std::string& name, bool is3D) : dir("editor-spline-" + name) {
        dir.write("game.json", is3D ? R"({"startScene": "scenes/main.json", "graphics": "3d"})"
                                    : R"({"startScene": "scenes/main.json"})");
        dir.write("scenes/main.json", is3D ? R"({"entities": [
            {"name": "camera", "Transform3D": {"position": {"x": 0, "y": 12, "z": 12},
             "rotation": {"x": -45, "y": 0, "z": 0}}, "Camera3D": {}},
            {"name": "path", "Transform3D": {"position": {"x": 1, "y": 0, "z": 0}},
             "Spline": {"points": [{"x": -4, "y": 0, "z": 0}, {"x": 0, "y": 0, "z": 0},
                                   {"x": 4, "y": 0, "z": 0}]}}]})"
                                           : R"({"entities": [
            {"name": "camera", "Transform2D": {}, "Camera2D": {}},
            {"name": "path", "Transform2D": {"position": {"x": 1, "y": 0}},
             "Spline": {"points": [{"x": -4, "y": 0, "z": 0}, {"x": 0, "y": 0, "z": 0},
                                   {"x": 4, "y": 0, "z": 0}]}}]})");
        settings = GameSettings::load(dir.path());
        REQUIRE(settings.has_value());
    }
};

Spline& path(Game& game) {
    return *game.world().get<Spline>(game.world().findByName("path"));
}

/// Where the editor camera (which starts at the game camera) shows a place.
ImVec2 pixelOf(Game& game, bool is3D, Vec3 at) {
    const Rect view = *game.renderer().viewport();
    if (is3D) {
        EditorCamera3D cam;
        cam.matchSceneCamera(game.world());
        const auto pixel = cam.worldToScreen(at, {view.w, view.h});
        REQUIRE(pixel.has_value());
        return {view.x + pixel->x, view.y + pixel->y};
    }
    EditorCamera2D cam;
    cam.matchSceneCamera(game.world());
    const Vec2 pixel = cam.worldToScreen({at.x, at.y}, {view.w, view.h});
    return {view.x + pixel.x, view.y + pixel.y};
}

/// Adds a click at a world position, spread over the frames after `frame`.
void click(std::map<int, test::FrameScript::Step>& steps, int frame, bool is3D, Vec3 at,
           bool shift = false) {
    steps[frame] = [=](Game& g, EditorState&) {
        const ImVec2 p = pixelOf(g, is3D, at);
        ImGui::GetIO().AddMousePosEvent(p.x, p.y);
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, shift);
    };
    steps[frame + 2] = [](Game&, EditorState&) {
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    };
    steps[frame + 3] = [](Game&, EditorState&) {
        ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    };
    steps[frame + 5] = [](Game&, EditorState&) {
        ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, false);
    };
}

void press(std::map<int, test::FrameScript::Step>& steps, int frame, ImGuiKey key) {
    steps[frame] = [key](Game&, EditorState&) { ImGui::GetIO().AddKeyEvent(key, true); };
    steps[frame + 1] = [key](Game&, EditorState&) { ImGui::GetIO().AddKeyEvent(key, false); };
}

void clickThroughSpline(bool is3D) {
    Fixture f(is3D ? "clicks3d" : "clicks2d", is3D);
    Game game(test::headlessConfig(*f.settings, 80), *f.settings);
    std::map<int, test::FrameScript::Step> steps;
    // A click on the line selects the spline; the next one, a point of it.
    click(steps, 4, is3D, {-1.0f, 0.0f, 0.0f});
    steps[10] = [](Game& g, EditorState& ed) {
        CHECK(g.world().nameOf(ed.selected()) == "path");
        CHECK_FALSE(ed.splinePoint());
    };
    click(steps, 11, is3D, {5.0f, 0.0f, 0.0f});
    steps[17] = [](Game&, EditorState& ed) { CHECK(ed.splinePoint() == std::size_t{2}); };
    // The second point sits under the whole entity's gizmo.
    press(steps, 18, ImGuiKey_Escape);
    steps[20] = [](Game&, EditorState& ed) { CHECK_FALSE(ed.splinePoint()); };
    click(steps, 21, is3D, {1.0f, 0.0f, 0.0f});
    steps[27] = [](Game&, EditorState& ed) { CHECK(ed.splinePoint() == std::size_t{1}); };
    // Shift+click on the line adds a point there; elsewhere, after the end.
    click(steps, 28, is3D, {3.4f, 0.0f, 0.0f}, true);
    steps[34] = [](Game& g, EditorState& ed) {
        REQUIRE(path(g).points.size() == 4);
        CHECK(ed.splinePoint() == std::size_t{2});
        CHECK(path(g).points[2].x == doctest::Approx(2.4f).epsilon(0.05));
    };
    const Vec3 beyond = is3D ? Vec3{3.0f, 0.0f, 3.0f} : Vec3{3.0f, 2.0f, 0.0f};
    click(steps, 35, is3D, beyond, true);
    steps[41] = [=](Game& g, EditorState& ed) {
        REQUIRE(path(g).points.size() == 5);
        CHECK(ed.splinePoint() == std::size_t{4});
        const Vec3 added = path(g).points[4] + Vec3{1.0f, 0.0f, 0.0f};
        CHECK(length(added - beyond) < 0.05f);
    };
    // Delete takes the point, not the entity.
    press(steps, 42, ImGuiKey_Delete);
    bool checked = false;
    steps[46] = [&](Game& g, EditorState& ed) {
        CHECK(path(g).points.size() == 4);
        ed.undo();
        CHECK(path(g).points.size() == 5);
        ed.undo();
        ed.undo();
        CHECK(path(g).points.size() == 3);
        CHECK_FALSE(ed.canUndo());
        checked = true;
    };
    test::runWithEditor(game, std::move(steps));
    CHECK(checked);
}

/// Drags the gizmo of a spline's last point after pressing a tool's key: W
/// moves the point, E leans it, R widens it.
void dragPoint(bool is3D, ImGuiKey tool = ImGuiKey_W) {
    Fixture f((is3D ? "drag3d-" : "drag2d-") + std::to_string(tool), is3D);
    Game game(test::headlessConfig(*f.settings, 400), *f.settings);
    EditorOptions options;
    options.select = "path";
    int probe = -1;
    int still = 0;
    int wait = 0;
    ImVec2 handle;
    ImVec2 direction;
    bool done = false;
    const auto step = [&](Game& g, EditorState& ed) {
        ImGuiIO& io = ImGui::GetIO();
        if (done) {
            return;
        }
        if (probe < 0) {
            ed.selectSplinePoint(std::size_t{2});
            io.AddKeyEvent(tool, true);
        } else if (probe == 1) {
            io.AddKeyEvent(tool, false);
        }
        // Hovering is noticed a frame or two after the mouse moves.
        if (wait == 0 && probe >= 0 && ++still < 4) {
            return;
        }
        if (wait == 0 && (probe < 0 || !ImGuizmo::IsOver())) {
            still = 0;
            ++probe;
            const float radius = 14.0f + 6.0f * static_cast<float>(probe / 8);
            REQUIRE(radius < 200.0f);
            const float angle = 0.7853982f * static_cast<float>(probe % 8);
            direction = {std::cos(angle), std::sin(angle)};
            const ImVec2 center = pixelOf(g, is3D, {5.0f, 0.0f, 0.0f});
            handle = {center.x + radius * direction.x, center.y + radius * direction.y};
            io.AddMousePosEvent(handle.x, handle.y);
            return;
        }
        ++wait;
        if (wait == 1) {
            if (tool == ImGuiKey_E) {
                direction = {-direction.y, direction.x}; // around the ring, not across it
            }
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
        } else if (wait < 7) {
            const float along = 10.0f * static_cast<float>(wait);
            io.AddMousePosEvent(handle.x + along * direction.x, handle.y + along * direction.y);
        } else if (wait == 7) {
            io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
        } else if (wait == 11) {
            CHECK(ed.splinePoint() == std::size_t{2});
            const float moved = length(path(g).points[2] - Vec3{4.0f, 0.0f, 0.0f});
            const float leaned = std::abs(spline::roll(path(g), 2));
            const float widened = std::abs(spline::width(path(g), 2) - 1.0f);
            CHECK((moved > 0.1f) == (tool == ImGuiKey_W));
            CHECK((leaned > 0.1f) == (tool == ImGuiKey_E));
            CHECK((widened > 0.1f) == (tool == ImGuiKey_R));
            CHECK(path(g).points[1] == Vec3{});
            // The entity itself stayed, and the drag is one undo step.
            CHECK(worldTransform3D(g.world(), ed.selected()).position == Vec3{1.0f, 0.0f, 0.0f});
            ed.undo();
            CHECK(path(g).points[2] == Vec3{4.0f, 0.0f, 0.0f});
            CHECK_FALSE(ed.canUndo());
            CHECK(ed.splinePoint() == std::size_t{2});
            done = true;
        }
    };
    std::map<int, test::FrameScript::Step> steps;
    for (int frame = 3; frame < 398; ++frame) {
        steps[frame] = step;
    }
    test::runWithEditor(game, std::move(steps), options);
    CHECK(done);
}

} // namespace

TEST_CASE("the editor adds, moves, and removes spline points, each undoable") {
    Fixture f("state", true);
    Game game(test::headlessConfig(*f.settings, 6), *f.settings);
    bool checked = false;
    test::runWithEditor(
        game,
        {{3, [&](Game& g, EditorState& ed) {
              using Part = EditorState::SplinePart;
              CHECK_FALSE(ed.addSplinePoint({}));
              ed.select(g.world().findByName("path"));
              CHECK_FALSE(ed.removeSplinePoint());

              // World positions become local ones (the entity stands at x = 1).
              CHECK(ed.addSplinePoint({9.0f, 1.0f, 0.0f}));
              CHECK(path(g).points.back() == Vec3{8.0f, 1.0f, 0.0f});
              CHECK(ed.splinePoint() == std::size_t{3});
              // With the first point selected, the path grows from its start.
              ed.selectSplinePoint(std::size_t{0});
              CHECK(ed.addSplinePoint({-7.0f, 0.0f, 0.0f}));
              CHECK(path(g).points.front() == Vec3{-8.0f, 0.0f, 0.0f});
              CHECK(ed.splinePoint() == std::size_t{0});
              CHECK(ed.splitSpline(0.5f));
              CHECK(path(g).points.size() == 6);
              CHECK(ed.splinePoint() == std::size_t{1});

              // Moving a handle turns the other one too, unless told not to.
              spline::setPointMode(path(g), 1, spline::PointMode::Bezier);
              ed.selectSplinePoint(std::size_t{1}, Part::HandleOut);
              const Vec3 at = path(g).points[1] + Vec3{1.0f, 0.0f, 0.0f};
              const float inLength = length(spline::handles(path(g), 1).in);
              CHECK(ed.moveSplinePoint(at + Vec3{0.0f, 2.0f, 0.0f}));
              CHECK(length(*ed.splinePointPosition() - (at + Vec3{0.0f, 2.0f, 0.0f})) < 1e-4f);
              CHECK(length(spline::handles(path(g), 1).in - Vec3{0.0f, -inLength, 0.0f}) < 1e-4f);
              CHECK(ed.moveSplinePoint(at + Vec3{0.0f, 0.0f, 2.0f}, true));
              CHECK(length(spline::handles(path(g), 1).in - Vec3{0.0f, -inLength, 0.0f}) < 1e-4f);
              ed.commit();

              CHECK(ed.removeSplinePoint());
              CHECK(path(g).points.size() == 5);
              // Selecting another entity forgets the point.
              ed.select(g.world().findByName("camera"));
              CHECK_FALSE(ed.splinePoint());
              while (ed.canUndo()) {
                  ed.undo();
              }
              CHECK(path(g).points.size() == 3);

              // A spline added in the editor has something to drag.
              const Entity fresh = ed.createEntity("fresh", {});
              CHECK(ed.addComponent(fresh, "Spline"));
              CHECK(g.world().get<Spline>(fresh)->points.size() == 2);
              checked = true;
          }}});
    CHECK(checked);
}

TEST_CASE("copies along a spline can be edited one by one, and undone") {
    Fixture f("copies", true);
    f.dir.write("post.json", R"({"name": "post", "Transform3D": {}, "MeshRenderer": {}})");
    Game game(test::headlessConfig(*f.settings, 20), *f.settings);
    const auto post = [](Game& g, int index) {
        for (const Entity e : g.world().childrenOf(g.world().findByName("path"))) {
            if (const auto* c = g.world().get<SplineCopy>(e); c != nullptr && c->index == index) {
                return e;
            }
        }
        return kNullEntity;
    };
    const auto count = [](Game& g) {
        return g.world().childrenOf(g.world().findByName("path")).size();
    };
    bool checked = false;
    test::runWithEditor(
        game,
        {{3,
          [&](Game& g, EditorState& ed) {
              const Entity path = g.world().findByName("path");
              g.world().add<SplineCopies>(path).prefab = "post.json";
              ed.commit();
          }},
         {5,
          [&](Game& g, EditorState& ed) {
              CHECK(count(g) == 5); // 8 m, every 2 m
              ed.select(post(g, 2));
              ed.destroy(post(g, 2));
              CHECK(count(g) == 4);
          }},
         {7,
          [&](Game& g, EditorState& ed) {
              CHECK(count(g) == 4); // it stays gone
              ed.undo();
              CHECK(count(g) == 5);
              CHECK(ed.selected() == post(g, 2));
              g.world().get<Transform3D>(post(g, 4))->position.z = 3.0f;
              ed.commit();
          }},
         {9,
          [&](Game& g, EditorState& ed) {
              CHECK(g.world().get<Transform3D>(post(g, 4))->position.z == 3.0f);
              ed.play();
          }},
         {12, [&](Game& g, EditorState& ed) {
              ed.stop();
              CHECK(g.world().get<Transform3D>(post(g, 4))->position.z == doctest::Approx(3.0f));
              ed.undo();
              CHECK(g.world().get<Transform3D>(post(g, 4))->position.z == doctest::Approx(0.0f));
              // A duplicate is an entity of its own, not a sixth copy.
              const Entity twin = ed.duplicate(post(g, 1));
              CHECK(count(g) == 6);
              CHECK_FALSE(g.world().has<SplineCopy>(twin));
              checked = true;
          }}});
    CHECK(checked);
}

TEST_CASE("clicks and keys edit a spline in the 2D scene view") {
    clickThroughSpline(false);
}

TEST_CASE("clicks and keys edit a spline in the 3D scene view") {
    clickThroughSpline(true);
}

TEST_CASE("dragging a spline point's gizmo moves the point, not the entity (2D)") {
    dragPoint(false);
}

TEST_CASE("dragging a spline point's gizmo moves the point, not the entity (3D)") {
    dragPoint(true);
}

TEST_CASE("the rotate and scale gizmos lean and widen a spline at a point") {
    dragPoint(true, ImGuiKey_E);
    dragPoint(true, ImGuiKey_R);
    dragPoint(false, ImGuiKey_R);
}

TEST_CASE("a road's bounding box does not catch clicks meant for what it surrounds") {
    World world;
    registerSplineRenderComponents(world.registry());
    const Entity road = world.create("road");
    world.add<Transform3D>(road);
    world.add<MeshRenderer>(road);
    world.add<SplineMesh>(road);
    const Entity rock = world.create("rock");
    world.add<Transform3D>(rock).position = {0.0f, 0.0f, -10.0f};
    world.add<MeshRenderer>(rock);
    const ModelBounds bounds = [&](Entity e) -> std::optional<Aabb> {
        const float half = e == road ? 5.0f : 0.5f;
        Aabb box;
        box.add({-half, -half, -half});
        box.add({half, half, half});
        return box;
    };
    const Ray ray{{0.0f, 0.0f, 20.0f}, {0.0f, 0.0f, -1.0f}};
    CHECK(pick3D(world, ray, bounds, 0.5f) == rock);
    const auto missed = [](Entity, const Ray&) { return std::optional<float>{}; };
    CHECK(pick3D(world, ray, bounds, 0.5f, missed) == rock);
    const auto hit = [](Entity, const Ray&) { return std::optional<float>{3.0f}; };
    CHECK(pick3D(world, ray, bounds, 0.5f, hit) == road);
}
