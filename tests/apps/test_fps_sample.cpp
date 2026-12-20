// Plays the first-person sample headless with scripted input, and checks that
// its scene stays in canonical form.
#include "FpsGame.hpp"
#include "TestUtil.hpp"

#include <splitter/camera/CameraRigs.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/kits/fps/Fps.hpp>
#include <splitter/physics/Physics.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/render/Particles.hpp>
#include <splitter/scene/Scene.hpp>
#include <splitter/script/ScriptEngine.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <filesystem>

using namespace splitter;

namespace {

std::string assetRoot() {
    return test::sourceDir() + "/apps/fps/assets";
}

/// Looks at the crate stack and shoots the top crate, then walks forward.
class AutoPlayer final : public sample::FpsGame {
public:
    using FpsGame::FpsGame;
    Entity topCrate;
    Vec3 crateStart;
    Vec3 crateAfterShot;
    Vec3 playerStart;
    bool onGroundWhileWalking = true;

protected:
    void onSceneLoaded() override {
        // The highest crate is the top of the stack.
        float best = -1.0f;
        for (const Entity e : world().entities()) {
            if (world().nameOf(e) == "crate") {
                const float y = world().get<Transform3D>(e)->position.y;
                if (y > best) {
                    best = y;
                    topCrate = e;
                }
            }
        }
        crateStart = world().get<Transform3D>(topCrate)->position;
        playerStart = world().get<Transform3D>(world().findByName("player"))->position;
    }

    void onSimulate(float dt) override {
        ++m_step;
        if (m_step == 50) {
            // Aim from the eye at the top crate.
            auto& rig = *world().get<FirstPersonCamera>(world().findByName("camera"));
            const Vec3 eye = playerStart + Vec3{0.0f, 1.6f, 0.0f};
            const Vec3 d = crateStart - eye;
            rig.yaw = std::atan2(-d.x, -d.z);
            rig.pitch = std::atan2(d.y, std::sqrt(d.x * d.x + d.z * d.z));
        }
        input().setMouseButton(MouseButton::Left, m_step == 60);
        if (m_step == 120) {
            crateAfterShot = world().get<Transform3D>(topCrate)->position;
        }
        if (m_step > 120) {
            input().setKey(Key::W, true);
            if (m_step > 130) {
                const auto* cc = world().get<CharacterController>(world().findByName("player"));
                onGroundWhileWalking = onGroundWhileWalking && cc->onGround;
            }
        }
        FpsGame::onSimulate(dt);
    }

private:
    int m_step = 0;
};

} // namespace

TEST_CASE("the FPS sample plays headless: shooting knocks a crate off and the player walks") {
    auto settings = GameSettings::load(assetRoot());
    REQUIRE(settings.has_value());
    settings->hotReload = false;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 240;

    AutoPlayer game(config, *settings);
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
    INFO("crate before " << game.crateStart.x << "," << game.crateStart.y << ","
                         << game.crateStart.z << " after " << game.crateAfterShot.x << ","
                         << game.crateAfterShot.y << "," << game.crateAfterShot.z);
    CHECK(distance(game.crateAfterShot, game.crateStart) > 0.5f);
    const Vec3 end = game.world().get<Transform3D>(game.world().findByName("player"))->position;
    CHECK(end.z < game.playerStart.z - 3.0f);
    CHECK(game.onGroundWhileWalking);
}

TEST_CASE("the FPS sample room is saved in canonical form") {
    const std::string path = assetRoot() + "/scenes/room.json";
    const auto text = fs::readFile(path);
    REQUIRE(text.has_value());

    World world;
    registerRender3DComponents(world.registry());
    registerParticleComponents(world.registry());
    registerCameraComponents(world.registry());
    registerPhysicsComponents(world.registry());
    registerScriptComponents(world.registry());
    fps::registerComponents(world.registry());
    std::string error;
    REQUIRE_MESSAGE(scene::load(world, *text, &error), error);

    const std::string saved = scene::save(world);
    if (saved != *text) {
        const auto out = std::filesystem::current_path() / "room.canonical.json";
        fs::writeFile(out.generic_string(), saved);
        FAIL("room.json is not canonical; compare it with " << out.generic_string());
    }
}
