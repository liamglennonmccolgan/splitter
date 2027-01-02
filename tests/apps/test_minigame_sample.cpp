// Drives the Minigame sample headless, and checks that its scene stays in canonical form.
#include "TestUtil.hpp"

#include <splitter/ecs/Hierarchy.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/nav/Navigation.hpp>
#include <splitter/physics/Physics.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/scene/Scene.hpp>
#include <splitter/script/ScriptEngine.hpp>
#include <splitter/terrain/Terrain.hpp>
#include <splitter/ui/TouchControls.hpp>
#include <splitter/ui/Ui.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <functional>

using namespace splitter;

namespace {

std::string assetRoot() {
    return test::sourceDir() + "/apps/minigame/assets";
}

/// Calls `act` with the number of each step, before the scripts run.
class Player final : public Game {
public:
    using Game::Game;
    std::function<void(Player&, int)> act;

    /// Number of entities with this name.
    int count(std::string_view name) {
        int found = 0;
        world().each<Transform3D>(
            [&](Entity e, Transform3D&) { found += world().nameOf(e) == name; });
        return found;
    }
    Vec3 at(std::string_view name) {
        return world().get<Transform3D>(world().findByName(name))->position;
    }
    void place(const char* prefab, Vec3 position) {
        const Entity entity = spawnPrefab(prefab);
        REQUIRE(entity.valid());
        world().get<Transform3D>(entity)->position = position;
        updateTransforms(world());
    }
    /// Takes away what appears at random, so that each run is the same.
    void quiet() {
        for (const char* spawner : {"rocks", "shrooms"}) {
            world().remove<Script>(world().findByName(spawner));
        }
        for (const char* name : {"rock", "shroom"}) {
            while (world().findByName(name).valid()) {
                world().destroy(world().findByName(name));
            }
        }
    }

protected:
    void onSimulate(float /*dt*/) override { act(*this, ++m_step); }

private:
    int m_step = 0;
};

void play(int steps, std::function<void(Player&, int)> act) {
    auto settings = GameSettings::load(assetRoot());
    REQUIRE(settings.has_value());
    settings->hotReload = false;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = steps;
    Player game(config, *settings);
    game.act = std::move(act);
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
}

} // namespace

TEST_CASE("Minigame: the rat drives like a tank, picks up a rock, and throws it at a mushroom") {
    play(420, [](Player& game, int step) {
        Input& input = game.input();
        if (step == 5) {
            CHECK(game.count("rock") == 6);
            CHECK(game.count("shroom") == 1);
            game.quiet();
        }
        // Ahead is -Z. Keys ease in over a third of a second.
        input.setKey(Key::W, step > 10 && step <= 70);
        if (step == 100) {
            const Vec3 rat = game.at("player");
            CHECK(rat.x == doctest::Approx(-1.23f).epsilon(0.01));
            CHECK(11.53f - rat.z == doctest::Approx(10.0f).epsilon(0.05));
            CHECK(game.at("camera").z == doctest::Approx(rat.z));
            input.setKey(Key::Space, true); // nothing to throw yet
        } else if (step == 110) {
            input.setKey(Key::Space, false);
            CHECK(game.count("missile") == 0);
            game.place("prefabs/rock.json", game.at("player"));
        } else if (step == 120) {
            CHECK(game.count("rock") == 0); // picked up
            const Vec3 rat = game.at("player");
            game.place("prefabs/shroom.json", {rat.x, 3.75f, rat.z - 8.0f});
        } else if (step == 130) {
            input.setKey(Key::Space, true);
        } else if (step == 135) {
            CHECK(game.count("missile") == 1);
        } else if (step == 160) {
            CHECK(game.count("shroom") == 0);
            CHECK(game.count("cap") == 0);
        } else if (step == 400) {
            CHECK(game.count("missile") == 0); // two seconds after the hit
            CHECK(game.count("player") == 1);
        }
    });
}

TEST_CASE("Minigame: a mushroom hunts the rat down, and the game starts again") {
    bool beaten = false;
    bool retried = false;
    play(1500, [&](Player& game, int step) {
        if (step == 2) {
            game.quiet();
            game.place("prefabs/shroom.json", {-1.23f, 3.75f, -3.0f});
        }
        if (step > 2 && !beaten && game.count("player") == 0) {
            beaten = true;
            game.input().setKey(Key::R, true);
        } else if (beaten && game.count("player") == 1) {
            retried = true;
        }
    });
    CHECK(beaten);
    CHECK(retried);
}

TEST_CASE("Minigame: beating every mushroom wins, and the game starts again") {
    bool won = false;
    bool retried = false;
    play(200, [&](Player& game, int step) {
        // They look away from the rat, each with a rock falling on it.
        const float x = -40.0f + static_cast<float>(step) * 0.5f;
        if (step == 5) {
            game.quiet();
        } else if (step > 5 && step <= 5 + 24 * 4 && step % 4 == 2) {
            game.place("prefabs/shroom.json", {x, 3.75f, -30.0f});
            game.place("prefabs/missile.json", {x, 5.3f, -30.0f});
        } else if (step == 130) {
            won = game.world().get<TouchButton>(game.world().findByName("touch_retry"))->visible;
            CHECK(game.count("player") == 1);
            CHECK(game.count("shroom") == 0);
            game.input().setKey(Key::R, true);
        } else if (step == 140) {
            retried = game.count("rock") == 6;
        }
    });
    CHECK(won);
    CHECK(retried);
}

TEST_CASE("Minigame's scene is saved in canonical form") {
    const std::string path = assetRoot() + "/scenes/main.json";
    const auto text = fs::readFile(path);
    REQUIRE(text.has_value());

    World world;
    registerTouchComponents(world.registry());
    registerRender3DComponents(world.registry());
    registerPhysicsComponents(world.registry());
    registerNavComponents(world.registry());
    registerTerrainComponents(world.registry());
    registerUiComponents(world.registry());
    registerScriptComponents(world.registry());
    registerSceneComponents(world.registry());
    std::string error;
    REQUIRE_MESSAGE(scene::load(world, *text, &error), error);

    const std::string saved = scene::save(world);
    if (saved != *text) {
        const auto out = std::filesystem::current_path() / "minigame.canonical.json";
        fs::writeFile(out.generic_string(), saved);
        FAIL("main.json is not canonical; compare it with " << out.generic_string());
    }
}
