// Plays the isometric RPG sample headless with scripted clicks, and checks
// that its scene stays in canonical form.
#include "TestUtil.hpp"

#include <splitter/camera/CameraRigs.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/fluid/Fluid.hpp>
#include <splitter/nav/Navigation.hpp>
#include <splitter/physics/Physics.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/render/Particles.hpp>
#include <splitter/render/SplineMesh.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/scene/Scene.hpp>
#include <splitter/script/ScriptEngine.hpp>
#include <splitter/terrain/Terrain.hpp>
#include <splitter/ui/TouchControls.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>
#include <vector>

using namespace splitter;

namespace {

std::string assetRoot() {
    return test::sourceDir() + "/apps/crpg/assets";
}

/// Clicks beyond the closed gate, opens the gate, and clicks there again.
class AutoPlayer final : public Game {
public:
    using Game::Game;
    static constexpr Vec3 kTarget{0.0f, 0.0f, -6.0f};
    std::string stateBeforeGate;
    Vec3 stopBeforeGate;
    std::vector<Vec3> villagerHomes;

protected:
    void onSceneLoaded() override {
        for (const Entity e : world().entities()) {
            if (world().nameOf(e) == "villager") {
                villagerHomes.push_back(world().get<Transform3D>(e)->position);
            }
        }
    }

    void onSimulate(float /*dt*/) override {
        ++m_step;
        if (m_step == 20 || m_step == 360) {
            clickOn(kTarget);
        } else {
            input().setMouseButton(MouseButton::Left, false);
        }
        if (m_step == 300) {
            const Entity hero = world().findByName("hero");
            stateBeforeGate = world().get<NavAgent>(hero)->state;
            stopBeforeGate = world().get<Transform3D>(hero)->position;
        }
        input().setKey(Key::G, m_step == 310);
    }

private:
    void clickOn(Vec3 point) {
        const auto pixel =
            worldToScreen(renderer3D().viewProjection(), point, renderer3D().outputSize());
        REQUIRE(pixel.has_value());
        input().setMousePosition(*pixel);
        input().setMouseButton(MouseButton::Left, true);
    }

    int m_step = 0;
};

} // namespace

TEST_CASE("the isometric RPG sample plays headless: click to move, the gate reroutes") {
    auto settings = GameSettings::load(assetRoot());
    REQUIRE(settings.has_value());
    settings->hotReload = false;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 700;

    AutoPlayer game(config, *settings);
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);

    // The closed gate stops the hero on the near side of the wall (z = 1).
    CHECK(game.stateBeforeGate == "unreachable");
    CHECK(game.stopBeforeGate.z > 1.0f);
    CHECK(game.stopBeforeGate.z < 3.0f);

    // Once it opens, the same click gets there.
    const Entity hero = game.world().findByName("hero");
    const Vec3 end = game.world().get<Transform3D>(hero)->position;
    INFO("hero ended at " << end.x << "," << end.y << "," << end.z);
    CHECK(game.world().get<NavAgent>(hero)->state == "arrived");
    CHECK(std::hypot(end.x - AutoPlayer::kTarget.x, end.z - AutoPlayer::kTarget.z) < 0.5f);

    // The villagers have been out walking.
    int wandered = 0;
    std::size_t i = 0;
    for (const Entity e : game.world().entities()) {
        if (game.world().nameOf(e) == "villager" && i < game.villagerHomes.size()) {
            const Vec3 p = game.world().get<Transform3D>(e)->position;
            wandered += distance(p, game.villagerHomes[i++]) > 0.5f ? 1 : 0;
        }
    }
    CHECK(wandered >= 3);
}

TEST_CASE("the isometric RPG sample village is saved in canonical form") {
    const std::string path = assetRoot() + "/scenes/village.json";
    const auto text = fs::readFile(path);
    REQUIRE(text.has_value());

    World world;
    registerTouchComponents(world.registry());
    registerRender3DComponents(world.registry());
    registerSplineComponents(world.registry());
    registerSplineRenderComponents(world.registry());
    registerTerrainComponents(world.registry());
    registerParticleComponents(world.registry());
    registerFluidComponents(world.registry());
    registerCameraComponents(world.registry());
    registerPhysicsComponents(world.registry());
    registerNavComponents(world.registry());
    registerScriptComponents(world.registry());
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
        const auto out = std::filesystem::current_path() / "village.canonical.json";
        fs::writeFile(out.generic_string(), saved);
        FAIL("village.json is not canonical; compare it with " << out.generic_string());
    }
}
