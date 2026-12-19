// The editor's model, driven headless: selection, undo, play mode, and files.
#include "editor/EditorTestUtil.hpp"

#include <splitter/ecs/Reflection.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/scene/Scene.hpp>

#include <doctest/doctest.h>

#include <fstream>
#include <sstream>

using namespace splitter;

namespace {

constexpr const char* kScene = R"({
  "entities": [
    {"name": "camera", "Transform2D": {}, "Camera2D": {}},
    {
      "name": "player",
      "Transform2D": {"position": {"x": 1.0, "y": 2.0}},
      "Sprite": {"layer": 3},
      "Script": {"path": "scripts/walk.lua"}
    }
  ]
}
)";

// Moves its entity one unit right per step, so we can tell whether the game runs.
constexpr const char* kWalk = R"(
local Walk = {}
function Walk:update(dt)
    local t = world.get(self.entity, "Transform2D")
    world.set(self.entity, "Transform2D", {position = {x = t.position.x + 1}})
end
return Walk
)";

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

Vec2 positionOf(Game& game, std::string_view name) {
    return game.world().get<Transform2D>(game.world().findByName(name))->position;
}

struct Fixture {
    // Each test gets its own folder: CTest runs them in parallel.
    test::TempDir dir;
    std::optional<GameSettings> settings;
    explicit Fixture(const std::string& name) : dir("editor-" + name) {
        dir.write("game.json", R"({"startScene": "scenes/main.json"})");
        dir.write("scenes/main.json", kScene);
        dir.write("scripts/walk.lua", kWalk);
        settings = GameSettings::load(dir.path());
        REQUIRE(settings.has_value());
    }
};

} // namespace

TEST_CASE("the editor pauses the game until Play, and Stop restores the scene") {
    Fixture f("play");
    Game game(test::headlessConfig(*f.settings, 40), *f.settings);
    bool checked = false;
    test::runWithEditor(
        game, {
                  {5,
                   [](Game& g, EditorState& ed) {
                       CHECK(ed.mode() == EditorState::Mode::Edit);
                       CHECK_FALSE(g.simulating());
                       CHECK(positionOf(g, "player").x == doctest::Approx(1.0f));
                       ed.select(g.world().findByName("player"));
                       ed.play();
                   }},
                  {15,
                   [](Game& g, EditorState& ed) {
                       CHECK(g.simulating());
                       CHECK(positionOf(g, "player").x > 5.0f);
                       ed.pause();
                   }},
                  {16,
                   [](Game& g, EditorState& ed) {
                       const float x = positionOf(g, "player").x;
                       ed.step();
                       // Remember where it was; the step runs before frame 17's check.
                       g.world().get<Transform2D>(g.world().findByName("camera"))->position.x = x;
                   }},
                  {17,
                   [](Game& g, EditorState& ed) {
                       const float before =
                           g.world().get<Transform2D>(g.world().findByName("camera"))->position.x;
                       CHECK(positionOf(g, "player").x == doctest::Approx(before + 1.0f));
                       CHECK(ed.mode() == EditorState::Mode::Pause);
                       ed.stop();
                       CHECK(ed.mode() == EditorState::Mode::Edit);
                       CHECK(positionOf(g, "player").x == doctest::Approx(1.0f));
                       // The selection survives the restore.
                       CHECK(g.world().nameOf(ed.selected()) == "player");
                       CHECK_FALSE(ed.dirty());
                   }},
                  {30,
                   [&](Game& g, EditorState&) {
                       CHECK(positionOf(g, "player").x == doctest::Approx(1.0f));
                       checked = true;
                   }},
              });
    CHECK(checked);
}

TEST_CASE("every edit is undoable, and redo replays it") {
    Fixture f("undo");
    Game game(test::headlessConfig(*f.settings, 10), *f.settings);
    bool checked = false;
    test::runWithEditor(game, {{2, [&](Game& g, EditorState& ed) {
                                    World& world = g.world();
                                    const Entity player = world.findByName("player");
                                    ed.select(player);
                                    world.get<Transform2D>(player)->position = {5.0f, 6.0f};
                                    ed.commit();
                                    CHECK(ed.canUndo());
                                    CHECK(ed.dirty());

                                    const Entity copy = ed.duplicate(player);
                                    CHECK(world.nameOf(copy) == "player 2");
                                    CHECK(world.get<Sprite>(copy)->layer == 3);
                                    CHECK(ed.selected() == copy);
                                    CHECK(world.nameOf(ed.duplicate(copy)) == "player 3");

                                    CHECK(ed.addComponent(player, "Tilemap"));
                                    CHECK(ed.removeComponent(player, "Sprite"));
                                    ed.rename(player, "hero");
                                    CHECK(world.findByName("hero") == player);
                                    const Entity made = ed.createEntity("rock", {3.0f, 4.0f, 0.0f});
                                    CHECK(world.get<Transform2D>(made)->position.x == 3.0f);

                                    // Undo everything, one step at a time, back to the file.
                                    int undos = 0;
                                    while (ed.undo()) {
                                        ++undos;
                                    }
                                    CHECK(undos == 7);
                                    CHECK_FALSE(ed.dirty());
                                    CHECK(positionOf(g, "player").x == doctest::Approx(1.0f));
                                    CHECK(world.findByName("player 2") == kNullEntity);
                                    CHECK(world.get<Sprite>(world.findByName("player")) != nullptr);

                                    // Redo the first two: the move and the duplicate.
                                    CHECK(ed.redo());
                                    CHECK(ed.redo());
                                    CHECK(positionOf(g, "player").x == doctest::Approx(5.0f));
                                    CHECK(world.findByName("player 2") != kNullEntity);
                                    // The selection came back with the record.
                                    CHECK(world.nameOf(ed.selected()) == "player 2");
                                    // A new edit drops the redo history.
                                    ed.destroy(world.findByName("player 2"));
                                    CHECK_FALSE(ed.canRedo());
                                    checked = true;
                                }}});
    CHECK(checked);
}

TEST_CASE("saving writes canonical scene JSON and tracks unsaved changes") {
    Fixture f("save");
    Game game(test::headlessConfig(*f.settings, 60), *f.settings);
    bool checked = false;
    test::runWithEditor(
        game, {
                  {2,
                   [&](Game& g, EditorState& ed) {
                       CHECK(ed.scenePath() == "scenes/main.json");
                       g.world().get<Transform2D>(g.world().findByName("player"))->position.y =
                           9.0f;
                       ed.commit();
                       CHECK(ed.dirty());
                       std::string error;
                       REQUIRE_MESSAGE(ed.save(&error), error);
                       CHECK_FALSE(ed.dirty());
                       const std::string saved = readFile(f.dir.path() + "/scenes/main.json");
                       CHECK(saved == scene::save(g.world()));
                       CHECK(saved.find("\"y\": 9.0") != std::string::npos);

                       REQUIRE_MESSAGE(ed.saveAs("scenes/copy.json", &error), error);
                       CHECK(ed.scenePath() == "scenes/copy.json");
                       CHECK(readFile(f.dir.path() + "/scenes/copy.json") == saved);

                       REQUIRE_MESSAGE(ed.newScene("scenes/fresh.json", &error), error);
                       CHECK(ed.scenePath() == "scenes/fresh.json");
                       CHECK(g.world().findByName("camera") != kNullEntity);
                       CHECK_FALSE(ed.canUndo());

                       CHECK_FALSE(ed.open("scenes/missing.json", &error));
                       REQUIRE_MESSAGE(ed.open("scenes/main.json", &error), error);
                       CHECK(positionOf(g, "player").y == doctest::Approx(9.0f));
                   }},
                  // Someone (a person or a tool) edits the file while the editor is open.
                  {5,
                   [&](Game&, EditorState&) {
                       std::string text = readFile(f.dir.path() + "/scenes/main.json");
                       text.replace(text.find("\"y\": 9.0"), 8, "\"y\": 4.0");
                       f.dir.write("scenes/main.json", text);
                       f.dir.touchLater("scenes/main.json");
                   }},
                  {50,
                   [&](Game& g, EditorState& ed) {
                       // Hot reload picked it up as an undoable change, and it matches the file.
                       CHECK(positionOf(g, "player").y == doctest::Approx(4.0f));
                       CHECK_FALSE(ed.dirty());
                       REQUIRE(ed.undo());
                       CHECK(positionOf(g, "player").y == doctest::Approx(9.0f));
                       CHECK(ed.dirty());
                       checked = true;
                   }},
              });
    CHECK(checked);
}

TEST_CASE("prefabs placed or linked in the editor bring their children and save as instances") {
    Fixture f("prefab");
    f.dir.write("prefabs/tree.json", R"({
  "name": "tree",
  "Transform2D": {},
  "Sprite": {"layer": 2},
  "children": [
    {"name": "trunk", "Transform2D": {"position": {"x": 0.0, "y": 1.0}}},
    {"name": "leaves", "Transform2D": {"position": {"x": 0.0, "y": 3.0}}}
  ]
})");
    f.dir.write("prefabs/rock.json", R"({
  "name": "rock",
  "Transform2D": {},
  "children": [{"name": "moss", "Transform2D": {}}]
})");
    Game game(test::headlessConfig(*f.settings, 5), *f.settings);
    bool checked = false;
    auto childNames = [](World& w, Entity e) {
        std::vector<std::string> names;
        for (const Entity c : w.childrenOf(e)) {
            names.emplace_back(w.nameOf(c));
        }
        return names;
    };
    test::runWithEditor(
        game,
        {{2, [&](Game& g, EditorState& ed) {
              World& w = g.world();
              // Placing (as dropping the file on the scene view does).
              std::string error;
              const Entity tree = ed.placePrefab("prefabs/tree.json", {4.0f, 5.0f, 0.0f}, &error);
              REQUIRE_MESSAGE(tree.valid(), error);
              CHECK(ed.selected() == tree);
              CHECK(w.nameOf(tree) == "tree");
              CHECK(w.get<Transform2D>(tree)->position.x == doctest::Approx(4.0f));
              CHECK(childNames(w, tree) == std::vector<std::string>{"trunk", "leaves"});
              const Entity leaves = w.childrenOf(tree)[1];
              CHECK(w.get<Transform2D>(leaves)->position.y == doctest::Approx(8.0f));
              CHECK(ed.placePrefab("prefabs/tree.json", {}).valid());
              CHECK(w.findByName("tree 2") != kNullEntity);
              CHECK_FALSE(ed.placePrefab("prefabs/missing.json", {}, &error).valid());

              // Linking an existing entity, as the inspector's Prefab path does.
              const Entity e = ed.createEntity("bush", {1.0f, 0.0f, 0.0f});
              REQUIRE(ed.setPrefab(e, "prefabs/tree.json", &error));
              CHECK(w.nameOf(e) == "bush");
              CHECK(w.has<Sprite>(e));
              CHECK(childNames(w, e) == std::vector<std::string>{"trunk", "leaves"});
              CHECK(w.get<Transform2D>(w.childrenOf(e)[0])->position.x == doctest::Approx(1.0f));
              // Changing the path swaps the old prefab's children for the new one's,
              // keeping a child of its own after them.
              ed.createEntity("bird", {}, e);
              REQUIRE(ed.setPrefab(e, "prefabs/rock.json", &error));
              CHECK(childNames(w, e) == std::vector<std::string>{"moss", "bird"});
              CHECK_FALSE(ed.setPrefab(e, "prefabs/missing.json", &error));
              CHECK(w.get<Prefab>(e)->path == "prefabs/rock.json");

              // Saved as instances: no child marked removed, and they load back whole.
              const std::string json = ed.sceneJson();
              CHECK(json.find("removed") == std::string::npos);
              CHECK(json.find("\"trunk\"") == std::string::npos);
              REQUIRE_MESSAGE(ed.save(&error), error);
              REQUIRE_MESSAGE(ed.open("scenes/main.json", &error), error);
              CHECK(childNames(w, w.findByName("tree")) ==
                    std::vector<std::string>{"trunk", "leaves"});
              CHECK(childNames(w, w.findByName("bush")) ==
                    std::vector<std::string>{"moss", "bird"});
              checked = true;
          }}});
    CHECK(checked);
}

TEST_CASE("scene indexes find entities again after a reload") {
    Fixture f("index");
    Game game(test::headlessConfig(*f.settings, 3), *f.settings);
    bool checked = false;
    test::runWithEditor(game, {{2, [&](Game& g, EditorState&) {
                                    World& world = g.world();
                                    const Entity unsaved = world.create(); // no components
                                    const Entity player = world.findByName("player");
                                    CHECK(sceneIndexOf(world, unsaved) == std::nullopt);
                                    REQUIRE(sceneIndexOf(world, player) == std::size_t{1});
                                    CHECK(entityAtSceneIndex(world, 1) == player);
                                    CHECK(entityAtSceneIndex(world, 5) == kNullEntity);
                                    checked = true;
                                }}});
    CHECK(checked);
}

TEST_CASE("--select and --play set up the editor from the command line") {
    const char* argv[] = {"app", "--editor", "--select", "player", "--play"};
    CHECK(editorRequested(5, const_cast<char**>(argv)));
    const EditorOptions options = editorOptions(5, const_cast<char**>(argv));
    CHECK(options.select == "player");
    CHECK(options.play);

    Fixture f("options");
    Game game(test::headlessConfig(*f.settings, 5), *f.settings);
    bool checked = false;
    test::runWithEditor(game,
                        {{3,
                          [&](Game& g, EditorState& ed) {
                              CHECK(g.world().nameOf(ed.selected()) == "player");
                              CHECK(ed.playing());
                              checked = true;
                          }}},
                        options);
    CHECK(checked);
}

TEST_CASE("the editor reparents, duplicates, and deletes whole branches, undoably") {
    Fixture f("hierarchy");
    f.dir.write("scenes/main.json", R"({
  "entities": [
    {"name": "camera", "Transform2D": {}, "Camera2D": {}},
    {
      "name": "cart",
      "Transform2D": {"position": {"x": 10.0, "y": 0.0}},
      "children": [{"name": "wheel", "Transform2D": {"position": {"x": 1.0, "y": 0.0}}}]
    },
    {"name": "crate", "Transform2D": {"position": {"x": 3.0, "y": 0.0}}}
  ]
}
)");
    Game game(test::headlessConfig(*f.settings, 10), *f.settings);
    bool checked = false;
    test::runWithEditor(
        game, {{2, [&](Game& g, EditorState& ed) {
                    World& w = g.world();
                    const Entity cart = w.findByName("cart");
                    const Entity crate = w.findByName("crate");
                    // File order: parents before children.
                    CHECK(sceneIndexOf(w, w.findByName("wheel")) == 2u);

                    // Reparenting keeps the crate where it is.
                    CHECK(ed.setParent(crate, cart));
                    CHECK_FALSE(ed.setParent(cart, crate)); // a loop
                    CHECK(w.parentOf(crate) == cart);
                    CHECK(w.get<Transform2D>(crate)->position.x == doctest::Approx(3.0f));
                    CHECK(ed.sceneJson().find("\"x\": -7.0") != std::string::npos);

                    // A child made in the editor is placed relative to its parent.
                    const Entity bolt = ed.createEntity("bolt", {0.0f, 1.0f, 0.0f}, cart);
                    CHECK(w.get<Transform2D>(bolt)->position == Vec2{10.0f, 1.0f});

                    // Duplicating copies the branch under the same parent.
                    const Entity copy = ed.duplicate(cart);
                    REQUIRE(copy.valid());
                    CHECK(w.childrenOf(copy).size() == 3);
                    CHECK(w.nameOf(w.childrenOf(copy)[0]) == "wheel");
                    CHECK(w.get<Transform2D>(w.childrenOf(copy)[0])->position.x ==
                          doctest::Approx(11.0f));

                    // Deleting takes the children along; undo brings them back.
                    ed.destroy(cart);
                    CHECK_FALSE(w.findByName("wheel") == kNullEntity); // the copy's
                    CHECK(w.findByName("crate") != kNullEntity);       // the copy's
                    CHECK(ed.undo());
                    CHECK(g.world().findByName("cart").valid());
                    CHECK(ed.undo()); // the duplicate
                    CHECK(ed.undo()); // the bolt
                    CHECK(ed.undo()); // the reparent
                    CHECK_FALSE(g.world().parentOf(g.world().findByName("crate")).valid());
                    checked = true;
                }}});
    CHECK(checked);
}
