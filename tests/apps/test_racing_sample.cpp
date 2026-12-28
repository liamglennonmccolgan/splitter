// Drives the racing sample headless, and checks that its scene stays in canonical form.
#include "TestUtil.hpp"

#include <splitter/audio/Components.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/physics/Physics.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/render/Particles.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/scene/Scene.hpp>
#include <splitter/script/ScriptEngine.hpp>
#include <splitter/ui/TouchControls.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>

using namespace splitter;

namespace {

std::string assetRoot() {
    return test::sourceDir() + "/apps/racing/assets";
}

/// Holds the throttle down, then steers into the wall and keeps pushing.
class Driver final : public Game {
public:
    using Game::Game;
    Vec3 start;
    Vec3 afterStraight;
    float topSpeed = 0.0f;
    float topSpin = 0.0f;
    float lowest = 1e9f;
    float wheelTurn = 0.0f;
    bool skidded = false;

protected:
    void onSimulate(float /*dt*/) override {
        ++m_step;
        input().setKey(Key::W, m_step > 30);
        input().setKey(Key::A, m_step > 150);
        const Entity ball = world().findByName("ball");
        const Entity truck = world().findByName("truck");
        const Vec3 at = world().get<Transform3D>(truck)->position;
        if (m_step == 30) {
            start = at;
        } else if (m_step == 150) {
            afterStraight = at;
        }
        const auto* body = world().get<RigidBody>(ball);
        topSpeed = std::max(topSpeed, length(body->velocity));
        topSpin = std::max(topSpin, length(body->angularVelocity));
        lowest = std::min(lowest, at.y);
        const Entity wheel = world().findByName("wheel-front-left");
        const Quat turn = world().get<LocalTransform3D>(wheel)->rotation;
        wheelTurn = std::max(wheelTurn, std::abs(rotate(turn, {1.0f, 0.0f, 0.0f}).z));
        const Entity skid = world().findByName("skid");
        skidded = skidded || world().get<AudioSource>(skid)->volume > 0.1f;
    }

private:
    int m_step = 0;
};

} // namespace

TEST_CASE("the racing sample plays headless: the truck drives, steers, and stays on the track") {
    auto settings = GameSettings::load(assetRoot());
    REQUIRE(settings.has_value());
    settings->hotReload = false;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 600;

    Driver game(config, *settings);
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);

    // It faces along +Z and drives straight ahead.
    INFO("from z " << game.start.z << " to " << game.afterStraight.z << ", top speed "
                   << game.topSpeed << ", spin " << game.topSpin);
    CHECK(game.afterStraight.z - game.start.z > 5.0f);
    CHECK(std::abs(game.afterStraight.x - game.start.x) < 0.5f);
    CHECK(game.topSpeed > 6.0f);
    // The ball rolls: its spin is its speed over its radius, give or take some slip.
    CHECK(game.topSpin > game.topSpeed);
    CHECK(game.wheelTurn > 0.3f);
    CHECK(game.skidded);

    // The walls keep it on the road.
    CHECK(game.lowest > -0.5f);
    const Vec3 end = game.world().get<Transform3D>(game.world().findByName("truck"))->position;
    INFO("ended at " << end.x << ", " << end.z);
    CHECK(end.x > 0.0f);
    CHECK(end.x < 7.5f);
}

TEST_CASE("the racing sample's scene is saved in canonical form") {
    const std::string path = assetRoot() + "/scenes/race.json";
    const auto text = fs::readFile(path);
    REQUIRE(text.has_value());

    World world;
    registerTouchComponents(world.registry());
    registerRender3DComponents(world.registry());
    registerParticleComponents(world.registry());
    registerAudioComponents(world.registry());
    registerPhysicsComponents(world.registry());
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
        const auto out = std::filesystem::current_path() / "race.canonical.json";
        fs::writeFile(out.generic_string(), saved);
        FAIL("race.json is not canonical; compare it with " << out.generic_string());
    }
}
