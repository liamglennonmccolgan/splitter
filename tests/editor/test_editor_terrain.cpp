// Terrain in the editor: files with undo, brushes with the mouse, and
// scattering prefabs.
#include "editor/EditorTestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/editor/EditorCamera.hpp>
#include <splitter/editor/Picking.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/scene/Scene.hpp>
#include <splitter/terrain/TerrainBrush.hpp>
#include <splitter/terrain/TerrainFile.hpp>
#include <splitter/terrain/TerrainSystem.hpp>

#include <doctest/doctest.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>

using namespace splitter;

namespace {

struct Fixture {
    test::TempDir dir;
    std::optional<GameSettings> settings;
    explicit Fixture(const std::string& name) : dir("editor-terrain-" + name) {
        dir.write("game.json", R"({"startScene": "scenes/main.json", "graphics": "3d"})");
        dir.write("scenes/main.json", R"({"entities": [
            {"name": "camera", "Transform3D": {"position": {"x": 0, "y": 20, "z": 20},
             "rotation": {"x": -45, "y": 0, "z": 0}}, "Camera3D": {}},
            {"name": "land", "Transform3D": {}, "MeshRenderer": {},
             "Terrain": {"file": "land.terrain.json"}}]})");
        dir.write("bush.json", R"({"name": "bush", "Transform3D": {}, "MeshRenderer": {}})");
        for (const auto& file : saveTerrain(TerrainData(64, 64, 1.0f), "land.terrain.json")) {
            dir.write(file.assetPath, file.bytes);
        }
        settings = GameSettings::load(dir.path());
        REQUIRE(settings.has_value());
    }
    /// The file as it is on disk.
    [[nodiscard]] float savedHeight(float x, float z) const {
        AssetManager assets(dir.path());
        const auto data = loadTerrain("land.terrain.json",
                                      [&](std::string_view p) { return assets.readText(p); });
        REQUIRE(data.has_value());
        return data->heightAt(x, z);
    }
};

float heightAt(Game& game, float x, float z) {
    const auto hit = terrainAt(game.world(), {x, 0.0f, z});
    REQUIRE(hit.has_value());
    return hit->position.y;
}

void hill(EditorState& ed, float x, float z, float height) {
    CHECK(ed.editTerrain(ed.selected(), [&](TerrainData& data) {
        terrain::raise(data, {{x, z}, 4.0f, 0.5f}, height);
    }));
    ed.commit();
}

} // namespace

TEST_CASE("sculpting in the editor is undone, saved, and discarded with the scene") {
    Fixture f("undo");
    Game game(test::headlessConfig(*f.settings, 8), *f.settings);
    bool checked = false;
    test::runWithEditor(
        game, {{3, [&](Game& g, EditorState& ed) {
                    ed.select(g.world().findByName("land"));
                    g.world().get<Transform3D>(g.world().findByName("camera"))->position.x = 1.0f;
                    ed.commit();
                    hill(ed, 0, 0, 3.0f);
                    hill(ed, 10, 0, 2.0f);
                    CHECK(heightAt(g, 0, 0) == doctest::Approx(3.0f));
                    CHECK(ed.dirty());
                    CHECK(ed.undo());
                    CHECK(heightAt(g, 10, 0) == doctest::Approx(0.0f));
                    CHECK(heightAt(g, 0, 0) == doctest::Approx(3.0f));
                    // Back past the first stroke, to before terrain was touched at all.
                    CHECK(ed.undo());
                    CHECK(heightAt(g, 0, 0) == doctest::Approx(0.0f));
                    CHECK(ed.undo());
                    CHECK_FALSE(ed.canUndo());
                    CHECK_FALSE(ed.dirty());
                    CHECK(ed.redo());
                    CHECK(ed.redo());
                    CHECK(ed.redo());
                    CHECK(heightAt(g, 10, 0) == doctest::Approx(2.0f));

                    CHECK(f.savedHeight(0, 0) == 0.0f);
                    std::string error;
                    REQUIRE_MESSAGE(ed.save(&error), error);
                    CHECK_FALSE(ed.dirty());
                    CHECK(f.savedHeight(0, 0) == doctest::Approx(3.0f));
                    ed.commit();
                    CHECK_FALSE(ed.dirty()); // rounding to the file is not a change

                    // Playing changes nothing for good, and cannot be sculpted.
                    ed.play();
                    CHECK_FALSE(ed.editTerrain(g.world().findByName("land"), [](TerrainData&) {}));
                    g.terrains().edit(g.world(), g.world().findByName("land"),
                                      [](TerrainData& data) {
                                          terrain::raise(data, {{0, 0}, 4.0f, 0.5f}, -9.0f);
                                      });
                    g.terrains().update(g.world());
                    CHECK(heightAt(g, 0, 0) < 0.0f);
                    ed.stop();
                    CHECK(heightAt(g, 0, 0) == doctest::Approx(3.0f));

                    // Opening the scene again drops what was not saved.
                    ed.select(g.world().findByName("land"));
                    hill(ed, 0, 0, 5.0f);
                    CHECK(heightAt(g, 0, 0) == doctest::Approx(8.0f));
                    CHECK_FALSE(ed.open("scenes/none.json"));
                    CHECK(heightAt(g, 0, 0) == doctest::Approx(8.0f));
                    CHECK(ed.open("scenes/main.json"));
                    CHECK(heightAt(g, 0, 0) == doctest::Approx(3.0f));
                    CHECK_FALSE(ed.dirty());
                    checked = true;
                }}});
    CHECK(checked);
}

TEST_CASE("the editor makes terrain and imports images into it") {
    Fixture f("create");
    TerrainData picture(8, 8, 1.0f);
    picture.setHeight(4, 4, 1.0f);
    for (const auto& file : saveTerrain(picture, "picture.terrain.json")) {
        f.dir.write(file.assetPath, file.bytes);
    }
    Game game(test::headlessConfig(*f.settings, 6), *f.settings);
    bool checked = false;
    test::runWithEditor(
        game,
        {{3, [&](Game& g, EditorState& ed) {
              std::string error;
              CHECK(ed.createTerrain("land.terrain.json", 8, 8, 1.0f, {}, &error) == kNullEntity);
              CHECK_FALSE(error.empty());
              const Entity made =
                  ed.createTerrain("terrain/new.terrain.json", 32, 16, 2.0f, {200, 5, 0}, &error);
              REQUIRE_MESSAGE(made.valid(), error);
              CHECK(ed.selected() == made);
              CHECK(heightAt(g, 230, 15) == doctest::Approx(5.0f));
              CHECK(g.assets().readText("terrain/new.heights.png").has_value());
              CHECK(ed.importTerrainImage(made, "picture.heights.png", "", -1.0f, 9.0f, &error));
              CHECK(heightAt(g, 200, 0) == doctest::Approx(14.0f));
              CHECK(heightAt(g, 170, 15) == doctest::Approx(4.0f));
              CHECK(ed.importTerrainImage(made, "picture.heights.png", "wet", 0, 1, &error));
              const TerrainData& data = g.world().get<TerrainGround>(made)->data;
              CHECK(data.maskAt(data.maskIndex("wet"), 0, 0) == doctest::Approx(1.0f));
              CHECK_FALSE(ed.importTerrainImage(made, "none.png", "", 0, 1, &error));
              CHECK(ed.undo());
              CHECK(ed.undo());
              CHECK(heightAt(g, 200, 0) == doctest::Approx(5.0f));
              checked = true;
          }}});
    CHECK(checked);
}

TEST_CASE("scattered prefabs keep apart, follow the ground, and can be erased") {
    Fixture f("scatter");
    Game game(test::headlessConfig(*f.settings, 6), *f.settings);
    bool checked = false;
    test::runWithEditor(
        game,
        {{3, [&](Game& g, EditorState& ed) {
              World& world = g.world();
              ed.select(world.findByName("land"));
              CHECK(ed.editTerrain(ed.selected(), [](TerrainData& data) {
                  for (int z = 0; z <= 64; ++z) {
                      for (int x = 0; x <= 64; ++x) {
                          data.setHeight(x, z,
                                         x < 32 ? static_cast<float>(x) * 0.5f
                                                : static_cast<float>(x) * 2.0f);
                      }
                  }
              }));
              ed.commit();
              ScatterSettings s;
              s.prefab = "bush.json";
              s.spacing = 1.5f;
              s.align = 1.0f;
              const auto surface = [&](Vec3 p) -> std::optional<std::pair<Vec3, Vec3>> {
                  const auto hit = terrainAt(world, p);
                  return hit ? std::optional(std::pair(hit->position, hit->normal)) : std::nullopt;
              };
              int placed = 0;
              for (int i = 0; i < 10; ++i) {
                  placed += ed.scatter(s, {0, 0, 0}, 10.0f, surface);
              }
              ed.commit();
              CHECK(placed > 30);
              const Entity group = ed.scatterGroup("bush.json");
              const std::vector<Entity> copies = world.childrenOf(group);
              CHECK(copies.size() == static_cast<std::size_t>(placed));
              for (const Entity a : copies) {
                  const Transform3D t = *world.get<Transform3D>(a);
                  CHECK(t.position.x < 0.5f); // the other half is too steep
                  CHECK(t.position.y == doctest::Approx(heightAt(g, t.position.x, t.position.z)));
                  CHECK(rotate(t.rotation, kUp).x < -0.3f);
                  CHECK(world.get<Prefab>(a)->path == "bush.json");
                  for (const Entity b : copies) {
                      const Vec3 other = world.get<Transform3D>(b)->position;
                      CHECK((a == b ||
                             std::hypot(other.x - t.position.x, other.z - t.position.z) >= 1.499f));
                  }
              }
              const int erased = ed.eraseScattered("bush.json", {-5, 0, 0}, 3.0f);
              CHECK(erased > 3);
              ed.commit();
              CHECK(world.childrenOf(group).size() ==
                    copies.size() - static_cast<std::size_t>(erased));
              CHECK(ed.undo());
              CHECK(world.childrenOf(ed.scatterGroup("bush.json")).size() == copies.size());
              CHECK(ed.undo());
              CHECK_FALSE(ed.scatterGroup("bush.json").valid());
              s.prefab = "none.json";
              CHECK(ed.scatter(s, {}, 5.0f, surface) == 0);
              checked = true;
          }}});
    CHECK(checked);
}

TEST_CASE("a terrain is picked by its surface, and dragging a brush sculpts it") {
    Fixture f("brush");
    Game game(test::headlessConfig(*f.settings, 60), *f.settings);
    const auto pixelOf = [](Game& g, Vec3 at) {
        const Rect view = *g.renderer().viewport();
        EditorCamera3D cam;
        cam.matchSceneCamera(g.world());
        const auto pixel = cam.worldToScreen(at, {view.w, view.h});
        REQUIRE(pixel.has_value());
        return ImVec2{view.x + pixel->x, view.y + pixel->y};
    };
    const auto button = [](bool down) {
        return [down](Game&, EditorState&) {
            ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, down);
        };
    };
    const auto moveTo = [&](Vec3 at) {
        return [&, at](Game& g, EditorState&) {
            const ImVec2 p = pixelOf(g, at);
            ImGui::GetIO().AddMousePosEvent(p.x, p.y);
        };
    };
    const auto key = [](ImGuiKey which, bool down) {
        return [=](Game&, EditorState&) { ImGui::GetIO().AddKeyEvent(which, down); };
    };
    // On a Mac the key that does what Ctrl does elsewhere is Cmd.
    const auto ctrl = [](bool down) {
        return [down](Game&, EditorState&) {
            ImGuiIO& io = ImGui::GetIO();
            io.AddKeyEvent(io.ConfigMacOSXBehaviors ? ImGuiMod_Super : ImGuiMod_Ctrl, down);
        };
    };
    EditorOptions options;
    options.brush = "raise"; // rests until a terrain is selected
    bool checked = false;
    test::runWithEditor(game,
                        {{4, moveTo({-6, 0, 2})},
                         {6, button(true)},
                         {7, button(false)},
                         {10,
                          [&](Game& g, EditorState& ed) {
                              CHECK(g.world().nameOf(ed.selected()) == "land");
                              CHECK_FALSE(ed.canUndo());
                              moveTo({4, 0, -3})(g, ed);
                          }},
                         {12, button(true)},
                         {20, button(false)},
                         {23,
                          [&](Game& g, EditorState& ed) {
                              CHECK(g.world().nameOf(ed.selected()) == "land");
                              CHECK(heightAt(g, 4, -3) > 0.05f);
                              CHECK(heightAt(g, -10, -3) == 0.0f);
                              CHECK(ed.undo()); // the whole stroke is one step
                              CHECK(heightAt(g, 4, -3) == 0.0f);
                              CHECK_FALSE(ed.canUndo());
                          }},
                         // With Ctrl it digs, and Escape puts it away: a click selects again.
                         {25, ctrl(true)},
                         {26, button(true)},
                         {32, button(false)},
                         {33, ctrl(false)},
                         {35, [&](Game& g, EditorState&) { CHECK(heightAt(g, 4, -3) < -0.05f); }},
                         {36, key(ImGuiKey_Escape, true)},
                         {37, key(ImGuiKey_Escape, false)},
                         {42, moveTo({12, 0, 8})},
                         {44, button(true)},
                         {50, button(false)},
                         {53,
                          [&](Game& g, EditorState&) {
                              CHECK(heightAt(g, 12, 8) == 0.0f);
                              checked = true;
                          }}},
                        options);
    CHECK(checked);
}
