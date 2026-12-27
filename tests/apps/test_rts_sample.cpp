// Plays the RTS sample headless: box-selects one squad, orders it across the
// map, and checks that it gets there in formation. Also checks that the
// scene stays in canonical form.
#include "RtsGame.hpp"
#include "TestUtil.hpp"

#include <splitter/assets/AssetManager.hpp>
#include <splitter/camera/CameraRigs.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/kits/rts/Rts.hpp>
#include <splitter/nav/Navigation.hpp>
#include <splitter/physics/Physics.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/platform/Input.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/render/Particles.hpp>
#include <splitter/scene/Scene.hpp>
#include <splitter/script/ScriptEngine.hpp>
#include <splitter/ui/TouchControls.hpp>

#include <doctest/doctest.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <thread>

using namespace splitter;

namespace {

std::string assetRoot() {
    return test::sourceDir() + "/apps/rts/assets";
}

/// Drags a box around the blue squad, then right-clicks beyond the ridge.
class AutoPlayer final : public sample::RtsGame {
public:
    using RtsGame::RtsGame;
    static constexpr Vec3 kTarget{-10.0f, 0.0f, -16.0f};
    int unitCount = 0;
    int selectedCount = 0;
    double slowestStepMs = 0.0;

protected:
    void onSimulate(float /*dt*/) override {
        ++m_step;
        if (m_step == 1) {
            m_previous = std::chrono::steady_clock::now();
        }
        const auto now = std::chrono::steady_clock::now();
        if (m_step > 30) {
            slowestStepMs = std::max(
                slowestStepMs, std::chrono::duration<double, std::milli>(now - m_previous).count());
        }
        m_previous = now;

        const rts::ScreenView view = screen();
        if (m_step == 10) {
            // A box around every blue unit (x < 0) on screen.
            Rect box{1e9f, 1e9f, 0.0f, 0.0f};
            float x1 = -1e9f;
            float y1 = -1e9f;
            world().each<rts::Selectable, Transform3D>([&](Entity, rts::Selectable&,
                                                           Transform3D& t) {
                ++unitCount;
                if (t.position.x > 0.0f) {
                    return;
                }
                const auto p = worldToScreen(view.viewProjection,
                                             t.position + Vec3{0.0f, 0.45f, 0.0f}, view.viewport);
                REQUIRE(p.has_value());
                box.x = std::min(box.x, p->x - 5.0f);
                box.y = std::min(box.y, p->y - 5.0f);
                x1 = std::max(x1, p->x + 5.0f);
                y1 = std::max(y1, p->y + 5.0f);
            });
            input().setMousePosition({box.x, box.y});
            input().setMouseButton(MouseButton::Left, true);
            m_boxEnd = {x1, y1};
        }
        if (m_step == 12) {
            input().setMousePosition(m_boxEnd);
        }
        if (m_step == 14) {
            input().setMouseButton(MouseButton::Left, false);
        }
        if (m_step == 20) {
            selectedCount = static_cast<int>(rts::selected(world(), "player").size());
            const auto p = worldToScreen(view.viewProjection, kTarget, view.viewport);
            REQUIRE(p.has_value());
            input().setMousePosition(*p);
        }
        input().setMouseButton(MouseButton::Right, m_step == 21);
    }

private:
    rts::ScreenView screen() { return {renderer3D().viewProjection(), renderer3D().outputSize()}; }

    int m_step = 0;
    Vec2 m_boxEnd;
    std::chrono::steady_clock::time_point m_previous;
};

} // namespace

TEST_CASE("the RTS sample plays headless: box-select a squad and march it in formation") {
    auto settings = GameSettings::load(assetRoot());
    REQUIRE(settings.has_value());
    settings->hotReload = false;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 60 * 20;

    AutoPlayer game(config, *settings);
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
    CHECK(game.unitCount == 240);
    CHECK(game.selectedCount == 120);
    MESSAGE("slowest step with 240 agents: " << game.slowestStepMs << " ms");

    // The selected squad went round the ridge and stands near the target.
    int arrived = 0;
    int moved = 0;
    float farthest = 0.0f;
    game.world().each<rts::Selectable, NavAgent, Transform3D>(
        [&](Entity, rts::Selectable& s, NavAgent& agent, Transform3D& t) {
            if (!s.selected) {
                CHECK(agent.state == "idle");
                return;
            }
            ++moved;
            arrived += agent.state == "arrived" ? 1 : 0;
            farthest = std::max(farthest, std::hypot(t.position.x - AutoPlayer::kTarget.x,
                                                     t.position.z - AutoPlayer::kTarget.z));
        });
    CHECK(moved == 120);
    CHECK(arrived >= 110);
    CHECK(farthest < 15.0f); // a 120-unit block 1.2 m apart is about 18 x 9 m
}

TEST_CASE("the RTS sample field is saved in canonical form") {
    const std::string path = assetRoot() + "/scenes/field.json";
    const auto text = fs::readFile(path);
    REQUIRE(text.has_value());

    World world;
    registerTouchComponents(world.registry());
    registerRender3DComponents(world.registry());
    registerParticleComponents(world.registry());
    registerCameraComponents(world.registry());
    registerPhysicsComponents(world.registry());
    registerNavComponents(world.registry());
    registerScriptComponents(world.registry());
    rts::registerComponents(world.registry());
    std::string error;
    REQUIRE_MESSAGE(scene::load(world, *text, &error), error);

    const std::string saved = scene::save(world);
    if (saved != *text) {
        const auto out = std::filesystem::current_path() / "field.canonical.json";
        fs::writeFile(out.generic_string(), saved);
        FAIL("field.json is not canonical; compare it with " << out.generic_string());
    }
}

#ifndef __EMSCRIPTEN__
namespace {
struct MatchPlayer {
    World world;
    Input input;
    AssetManager assets{assetRoot()};
    ScriptEngine scripts{world, input, assets};
    net::Session session;

    void start() {
        registerRender3DComponents(world.registry());
        registerParticleComponents(world.registry());
        registerCameraComponents(world.registry());
        registerPhysicsComponents(world.registry());
        registerNavComponents(world.registry());
        registerScriptComponents(world.registry());
        registerTouchComponents(world.registry());
        rts::registerComponents(world.registry());
        auto sceneText = fs::readFile(assetRoot() + "/scenes/field.json");
        REQUIRE(sceneText);
        REQUIRE(scene::load(world, *sceneText));
        session.enableLockstep();
        session.bind(scripts);
        scripts.bind("ui", "text", [](ScriptCall&) {});
        // Run the sample's actual command methods without a renderer.
        REQUIRE(scripts.run(R"(
            c = require("scripts/commander.lua")
            c:start()
            assert(#c.units == 240)
            for _,u in ipairs(c.armies[c.team]) do
                world.set(u.entity, "Selectable", {selected=true})
            end
            assert(c:queueOrder({x=c.team=="blue" and -10 or 10,z=-16}))
        )"));
    }
    void tick() {
        session.beginStep(world);
        REQUIRE(scripts.run("c:lockstep()"));
        session.endStep(world, 1.0f / 60.0f);
    }
};
} // namespace

TEST_CASE("RTS lockstep keeps 240 units aligned around the ridge despite unequal frame rates") {
    MatchPlayer blue, green;
    REQUIRE(blue.session.host("127.0.0.1", 0, false));
    REQUIRE(green.session.join("127.0.0.1", blue.session.port()));
    blue.start();
    green.start();
    REQUIRE(blue.scripts.run("assert(c.team=='blue')"));
    REQUIRE(green.scripts.run("assert(c.team=='green')"));
    constexpr std::uint64_t turns = 70;
    // Bounded by time, not by tries: a busy machine may take a while to deliver a packet.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
    for (int i = 0; (blue.session.turn() < turns || green.session.turn() < turns) &&
                    std::chrono::steady_clock::now() < deadline;
         ++i) {
        const std::uint64_t before = blue.session.turn() + green.session.turn();
        if (blue.session.turn() < turns)
            blue.tick();
        if (i % 2 == 0 && green.session.turn() < turns)
            green.tick();
        if (i % 2 == 0 && blue.session.turn() + green.session.turn() == before)
            std::this_thread::sleep_for(std::chrono::milliseconds(1)); // waiting for the other
    }
    REQUIRE(blue.session.turn() == turns);
    REQUIRE(green.session.turn() == turns);
    for (auto* player : {&blue, &green}) {
        REQUIRE(player->scripts.run(R"(
            while c.phase < 12 do c:lockstep() end
            local cells = {}
            local crossed = {blue=0,green=0}
            for _,team in ipairs({"blue","green"}) do
                for _,u in ipairs(c.armies[team]) do
                    assert(c.open[u.cell] and not cells[u.cell])
                    cells[u.cell] = true
                    if world.get(u.entity,"Transform3D").position.z < -4 then
                        crossed[team] = crossed[team]+1
                    end
                end
                assert(crossed[team] > 90, team .. " crossed " .. crossed[team])
            end
        )"));
    }
    auto unitsA = rts::selected(blue.world, "blue");
    auto unitsB = rts::selected(green.world, "green");
    CHECK(unitsA.size() == 120);
    CHECK(unitsB.size() == 120);
    for (auto e : blue.world.entities()) {
        if (!blue.world.has<rts::Selectable>(e))
            continue;
        REQUIRE(green.world.has<rts::Selectable>(e));
        CHECK(blue.world.get<Transform3D>(e)->position ==
              green.world.get<Transform3D>(e)->position);
    }
}
#endif
