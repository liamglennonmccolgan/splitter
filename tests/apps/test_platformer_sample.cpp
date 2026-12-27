// Plays the platformer sample headless with scripted input, and checks that
// its data files stay in canonical form.
#include "PlatformerGame.hpp"
#include "TestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/fluid/Fluid.hpp>
#include <splitter/kits/platformer/Platformer.hpp>
#include <splitter/physics/Physics2D.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/render/Particles.hpp>
#include <splitter/render/SplineMesh.hpp>
#include <splitter/scene/Scene.hpp>
#include <splitter/ui/TouchControls.hpp>
#include <splitter/ui/Ui.hpp>

#include <doctest/doctest.h>

#include <filesystem>

using namespace splitter;

namespace {

std::string assetRoot() {
    return test::sourceDir() + "/apps/platformer/assets";
}

/// Holds "right" and taps "jump" every half second, like an eager player.
class AutoPlayer final : public sample::PlatformerGame {
public:
    using PlatformerGame::PlatformerGame;
    float startX = 0.0f;
    float bestX = 0.0f;
    std::size_t startCoins = 0;

protected:
    void onSceneLoaded() override {
        startX = playerX();
        startCoins = coins();
    }
    void onSimulate(float dt) override {
        ++m_step;
        input().setKey(Key::D, true);
        input().setKey(Key::Space, m_step % 30 < 20);
        PlatformerGame::onSimulate(dt);
        bestX = std::max(bestX, playerX());
    }

public:
    float playerX() {
        const auto* t = world().get<Transform2D>(world().findByName("player"));
        return t != nullptr ? t->position.x : 0.0f;
    }
    std::size_t coins() {
        std::size_t n = 0;
        for (const Entity e : world().entities()) {
            if (world().nameOf(e) == "coin") {
                ++n;
            }
        }
        return n;
    }

private:
    int m_step = 0;
};

} // namespace

TEST_CASE("the platformer sample plays headless: the player runs, jumps, and collects coins") {
    auto settings = GameSettings::load(assetRoot());
    REQUIRE(settings.has_value());
    settings->hotReload = false;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 300; // five seconds

    AutoPlayer game(config, *settings);
    CHECK(game.run() == 0);
    CHECK(game.startCoins > 0);
    CHECK(game.bestX > game.startX + 8.0f);
    CHECK(game.coins() < game.startCoins);
    CHECK(game.scripts().errorCount() == 0);
}

TEST_CASE("the ferry carries a player across the pit along its line") {
    class Passenger final : public sample::PlatformerGame {
    public:
        using PlatformerGame::PlatformerGame;
        float furthestX = 0.0f;
        float lowestY = 100.0f;
        float farthestApart = 0.0f;

    protected:
        void onSceneLoaded() override {
            const Vec2 ferry = position("ferry line");
            world().get<Transform2D>(world().findByName("player"))->position =
                ferry + Vec2{-1.6f, 0.6f};
        }
        void onSimulate(float dt) override {
            PlatformerGame::onSimulate(dt);
            if (++m_step > 30) { // landed
                const Vec2 player = position("player");
                furthestX = std::max(furthestX, player.x);
                lowestY = std::min(lowestY, player.y);
                farthestApart = std::max(farthestApart, std::abs(player.x - position("ferry").x));
            }
        }

    private:
        Vec2 position(std::string_view name) {
            return world().get<Transform2D>(world().findByName(name))->position;
        }
        int m_step = 0;
    };
    auto settings = GameSettings::load(assetRoot());
    REQUIRE(settings.has_value());
    settings->hotReload = false;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 170;

    Passenger game(config, *settings);
    CHECK(game.run() == 0);
    CHECK(game.furthestX > 49.5f);
    CHECK(game.lowestY > 0.9f); // it sags, but nobody falls in
    CHECK(game.farthestApart < 0.8f);
}

TEST_CASE("the sample level is saved in canonical form") {
    const std::string path = assetRoot() + "/scenes/level1.json";
    const auto text = fs::readFile(path);
    REQUIRE(text.has_value());

    World world;
    registerTouchComponents(world.registry());
    registerRenderComponents(world.registry());
    registerSplineComponents(world.registry());
    registerSplineRenderComponents(world.registry());
    registerParticleComponents(world.registry());
    registerFluidComponents(world.registry());
    registerScriptComponents(world.registry());
    registerPhysics2DComponents(world.registry());
    platformer::registerComponents(world.registry());
    registerUiComponents(world.registry());
    registerSceneComponents(world.registry());
    const PrefabReader prefabs = [](std::string_view prefab) {
        return fs::readFile(assetRoot() + "/" + std::string(prefab));
    };
    scene::LoadOptions options;
    options.prefabs = prefabs;
    std::string error;
    REQUIRE_MESSAGE(scene::load(world, *text, &error, options), error);

    const std::string saved = scene::save(world, prefabs);
    if (saved != *text) {
        // Write the canonical version next to the build so it can be copied over.
        const auto out = std::filesystem::current_path() / "level1.canonical.json";
        fs::writeFile(out.generic_string(), saved);
        FAIL("level1.json is not canonical; compare it with " << out.generic_string());
    }
}
