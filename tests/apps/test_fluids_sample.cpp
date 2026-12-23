// Works the fluid bench headless with a scripted mouse, and checks that its scene
// stays in canonical form.
#include "TestUtil.hpp"

#include <splitter/camera/CameraRigs.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/fluid/FluidSystem.hpp>
#include <splitter/physics/Physics.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/scene/Scene.hpp>
#include <splitter/script/ScriptEngine.hpp>
#include <splitter/ui/Ui.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>

using namespace splitter;

namespace {

std::string assetRoot() {
    return test::sourceDir() + "/apps/fluids/assets";
}

class AutoPlayer final : public Game {
public:
    using Game::Game;
    /// What to do at the start of a step.
    std::map<int, std::function<void()>> plan;

    void tap(Key key) {
        input().setKey(key, true);
        m_tapped = key;
    }
    void hold(Vec3 point) {
        moveTo(point);
        input().setMouseButton(MouseButton::Left, true);
    }
    void moveTo(Vec3 point) {
        const auto pixel =
            worldToScreen(renderer3D().viewProjection(), point, renderer3D().outputSize());
        REQUIRE(pixel.has_value());
        input().setMousePosition(*pixel);
    }
    void release() { input().setMouseButton(MouseButton::Left, false); }
    FluidShape shape(const char* name) { return *fluids().shape(world().findByName(name)); }

protected:
    void onSimulate(float /*dt*/) override {
        if (m_tapped) {
            input().setKey(*m_tapped, false);
            m_tapped.reset();
        }
        if (const auto found = plan.find(++m_step); found != plan.end()) {
            found->second();
        }
    }

private:
    int m_step = 0;
    std::optional<Key> m_tapped;
};

} // namespace

TEST_CASE("the fluid bench disturbs its liquids with every tool, and loses none") {
    auto settings = GameSettings::load(assetRoot());
    REQUIRE(settings.has_value());
    settings->hotReload = false;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 1000;
    AutoPlayer game(config, *settings);

    const Vec3 inPool{2.0f, 0.6f, 0.6f};
    const Vec3 inTank{-1.9f, 0.8f, 0.0f};
    FluidShape start;
    FluidShape before;
    double all = 0.0;
    auto& plan = game.plan;
    plan[10] = [&] {
        start = game.shape("pool water");
        CHECK(start.highest - start.lowest < 0.02f);
        game.hold(inPool); // press
    };
    plan[60] = [&] {
        CHECK(game.world().findByName("press ball").valid());
        const FluidShape now = game.shape("pool water");
        CHECK(now.highest - now.lowest > 0.03f);
        CHECK(now.volume == doctest::Approx(start.volume).epsilon(0.001));
        game.release();
    };
    plan[65] = [&] {
        CHECK_FALSE(game.world().findByName("press ball").valid());
        game.tap(Key::G); // break the dam
    };
    plan[160] = [&] {
        // It has run to the far side of the tank.
        CHECK(game.shape("tank liquid").bounds.max.x > -1.35f);
        game.tap(Key::Num2); // stir
    };
    plan[165] = [&] { game.hold(inTank); };
    for (int i = 1; i <= 10; ++i) {
        plan[165 + i] = [&, i] {
            game.moveTo(inTank + Vec3{-0.06f * static_cast<float>(i), 0.0f, 0.0f});
        };
    }
    plan[177] = [&] {
        CHECK(game.shape("tank liquid").topSpeed > 0.8f);
        game.release();
        game.tap(Key::Num3); // blast
    };
    plan[240] = [&] {
        before = game.shape("pool water");
        game.hold(inPool);
    };
    plan[244] = [&] {
        CHECK(game.shape("pool water").topSpeed > before.topSpeed + 1.0f);
        game.release();
        game.tap(Key::Num4); // pour
    };
    plan[260] = [&] {
        all = game.fluids().volume(kNullEntity);
        game.hold(inPool);
    };
    plan[320] = [&] {
        CHECK(game.fluids().volume(kNullEntity) == doctest::Approx(all + 0.4).epsilon(0.01));
        game.release();
        game.tap(Key::Num5); // drain
    };
    plan[330] = [&] {
        all = game.fluids().volume(kNullEntity);
        game.hold(inTank);
    };
    plan[334] = [&] {
        CHECK(game.fluids().volume(kNullEntity) < all - 0.02);
        game.release();
        game.tap(Key::Num6); // drop
    };
    plan[340] = [&] { game.hold(inPool); };
    plan[345] = [&] {
        CHECK(game.world().findByName("float ball").valid());
        game.release();
        game.tap(Key::T); // rock the tank
    };
    plan[350] = [&] { game.tap(Key::B); }; // and raise the pool's bed
    plan[355] = [&] { all = game.fluids().volume(kNullEntity); };
    plan[700] = [&] {
        CHECK(game.shape("tank liquid").averageSpeed > 0.1f);
        CHECK(game.fluids().volume(kNullEntity) == doctest::Approx(all).epsilon(0.002));
        const FluidShape now = game.shape("pool water");
        CHECK(now.highest - now.lowest < 0.15f);
        game.tap(Key::R); // start over
    };
    bool finished = false;
    plan[720] = [&] {
        const FluidShape now = game.shape("pool water");
        CHECK(now.volume == doctest::Approx(start.volume).epsilon(0.001));
        CHECK(now.highest - now.lowest < 0.02f);
        CHECK_FALSE(game.world().findByName("float ball").valid());
        finished = true;
    };
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
    CHECK(finished);
}

TEST_CASE("the fluid bench's tank stops rocking without throwing its liquid") {
    auto settings = GameSettings::load(assetRoot());
    REQUIRE(settings.has_value());
    settings->hotReload = false;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 700;
    AutoPlayer game(config, *settings);

    float rocking = 0.0f;
    float after = 0.0f;
    game.plan[10] = [&] { game.tap(Key::G); }; // break the dam
    game.plan[200] = [&] { game.tap(Key::T); };
    // Close to where the tank leans the farthest.
    game.plan[457] = [&] { game.tap(Key::T); };
    for (int step = 360; step < 700; ++step) {
        const auto measure = [&, step] {
            float& most = step <= 457 ? rocking : after;
            most = std::max(most, game.shape("tank liquid").highest);
        };
        if (auto& planned = game.plan[step]) {
            planned = [first = planned, measure] {
                measure();
                first();
            };
        } else {
            planned = measure;
        }
    }
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
    CHECK(rocking > 0.5f);
    CHECK(after < rocking + 0.1f);
    const auto* tank = game.world().get<Transform3D>(game.world().findByName("tank"));
    REQUIRE(tank != nullptr);
    CHECK(tank->rotation.z == doctest::Approx(0.0f));
}

TEST_CASE("the fluid bench scene is saved in canonical form") {
    const std::string path = assetRoot() + "/scenes/bench.json";
    const auto text = fs::readFile(path);
    REQUIRE(text.has_value());

    World world;
    registerRender3DComponents(world.registry());
    registerFluidComponents(world.registry());
    registerCameraComponents(world.registry());
    registerPhysicsComponents(world.registry());
    registerUiComponents(world.registry());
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
        const auto out = std::filesystem::current_path() / "bench.canonical.json";
        fs::writeFile(out.generic_string(), saved);
        FAIL("bench.json is not canonical; compare it with " << out.generic_string());
    }
}
