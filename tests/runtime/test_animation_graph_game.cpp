// Animation state machines in a running game: parameters, triggers, blends,
// built-in movement parameters, events, and saving.
#include "TestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/render/Animation.hpp>
#include <splitter/render/AnimationGraph.hpp>
#include <splitter/render/RenderSystem3D.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/scene/Scene.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <fstream>
#include <functional>
#include <sstream>

using namespace splitter;

namespace {

std::string robotFile() {
    std::ifstream in(std::string(SPLITTER_SOURCE_DIR) + "/apps/crpg/assets/models/robot.gltf",
                     std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

constexpr const char* kGraph = R"({
  "parameters": {"speed": 0.0, "wave": "trigger"},
  "states": {
    "move": {"blendBy": "speed", "clips": [{"clip": "idle", "at": 0}, {"clip": "walk", "at": 2}]},
    "wave": {"clip": "wave", "loop": false, "speed": 3}
  },
  "transitions": [
    {"from": "move", "to": "wave", "when": "wave", "blend": 0},
    {"from": "wave", "to": "move", "atEnd": true, "blend": 0.1}
  ]
})";

constexpr const char* kScene = R"({"entities": [
  {"name": "camera", "Transform3D": {"position": {"x": 0.0, "y": 2.0, "z": 8.0}}, "Camera3D": {}},
  {
    "name": "robot",
    "Transform3D": {},
    "MeshRenderer": {"mesh": "models/robot.gltf"},
    "AnimationStateMachine": {"graph": "anims/robot.anim.json"},
    "Script": {"path": "scripts/robot.lua"}
  },
  {"name": "plain", "Transform3D": {}, "MeshRenderer": {"mesh": "cube"}}
]})";

// Frame by frame: walk forward at 2 m/s for 30 steps, wave at step 31, then stand.
constexpr const char* kScript = R"(
local Robot = {}
function Robot:start()
    local state, t = anim.state(self.entity)
    assert(state == "move" and t == 0, "starts in the start state")
    assert(anim.get(self.entity, "speed") == 0)
    assert(anim.get(self.entity, "wave") == false)
    assert(anim.set(self.entity, "bogus", 1) == false)
    assert(anim.set(self.entity, "$speed", 1) == false, "built-ins are read-only")
    assert(anim.get(world.find("plain"), "speed") == nil)
    assert(anim.play(self.entity, "dance") == false)
    assert(anim.set(self.entity, "speed", 1))
    self.steps = 0
    _G.events = {}
end
function Robot:onAnimationState(e)
    table.insert(_G.events, "state:" .. e.previous .. ">" .. e.state)
end
function Robot:onAnimationEnd(e)
    table.insert(_G.events, "end:" .. e.state .. ":" .. e.clip)
end
function Robot:update(dt)
    self.steps = self.steps + 1
    if self.steps <= 30 then
        local t = world.get(self.entity, "Transform3D")
        world.set(self.entity, "Transform3D", {position = {x = t.position.x + 2 * dt}})
        if self.steps > 2 then
            _G.measured = anim.get(self.entity, "$speed")
        end
    elseif self.steps == 31 then
        assert(anim.trigger(self.entity, "wave"))
    elseif self.steps == 32 then
        assert(anim.get(self.entity, "wave") == false, "the transition used the trigger")
        assert(anim.state(self.entity) == "wave")
        _G.waveLength = anim.length(self.entity)
    end
end
return Robot
)";

/// Runs `probe` at the start of one fixed step, while everything is loaded.
class ProbeGame : public Game {
public:
    using Game::Game;
    std::function<void(Game&)> probe;
    int probeStep = 0;

protected:
    void onSimulate(float /*dt*/) override {
        if (++m_steps == probeStep && probe) {
            probe(*this);
        }
    }

private:
    int m_steps = 0;
};

std::unique_ptr<ProbeGame> makeGame(const test::TempDir& dir, int frames) {
    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = static_cast<std::uint64_t>(frames);
    return std::make_unique<ProbeGame>(config, *settings);
}

void writeGame(const test::TempDir& dir) {
    dir.write("game.json", R"({"startScene": "scenes/main.json", "graphics": "3d"})");
    dir.write("scenes/main.json", kScene);
    dir.write("scripts/robot.lua", kScript);
    dir.write("anims/robot.anim.json", kGraph);
    dir.write("models/robot.gltf", robotFile());
}

} // namespace

TEST_CASE("state machines follow parameters and triggers, and tell scripts") {
    test::TempDir dir("animation-graph-game");
    writeGame(dir);
    auto game = makeGame(dir, 90);
    CHECK(game->run() == 0);
    CHECK(game->scripts().errorCount() == 0);

    // $speed measured the scripted 2 m/s walk.
    CHECK(game->scripts().run("assert(math.abs(_G.measured - 2) < 0.01, _G.measured)"));
    // The wave (1.5 s at triple speed) lasted half a second, then it went back.
    CHECK(game->scripts().run("assert(math.abs(_G.waveLength - 0.5) < 1e-4, _G.waveLength)"));
    CHECK(game->scripts().run(R"(
        local e = table.concat(_G.events, ",")
        assert(e == "state:move>wave,end:wave:wave,state:wave>move", e))"));

    World& world = game->world();
    const Entity robot = world.findByName("robot");
    CHECK(world.get<AnimationStateMachine>(robot)->state == "move");
    const std::string saved = scene::save(world);
    CHECK(saved.find("\"state\": \"move\"") != std::string::npos);
}

TEST_CASE("blend states mix their clips in step, and the state field jumps") {
    test::TempDir dir("animation-graph-blend");
    writeGame(dir);
    dir.write("scripts/robot.lua", "return {}");
    auto game = makeGame(dir, 20);
    bool probed = false;
    game->probeStep = 12;
    game->probe = [&](Game& g) {
        probed = true;
        World& world = g.world();
        const Entity robot = world.findByName("robot");
        RenderAssets3D& assets = *g.renderAssets3D();
        const Model* model = assets.model("models/robot.gltf");
        REQUIRE(model != nullptr);
        const ModelRig& rig = *model->rig;
        const auto hand = static_cast<std::size_t>(rig.node("hand.R"));

        auto handZ = [&](const char* clip, float fraction) {
            ModelPose pose;
            const AnimationClip* c = rig.clip(clip);
            sampleClip(rig, *c, fraction * c->duration, 1.0f, pose);
            computeWorld(rig, pose);
            return pose.world[hand].m[14];
        };
        auto drawnZ = [&] {
            ModelPose pose;
            CHECK(animatedPose(world, robot, rig, 1.0f, pose));
            return pose.world[hand].m[14];
        };

        // Speed 0: pure idle. Speed 1: halfway to walk, both clips at the same point of their
        // cycle.
        const auto state = animationState(world, assets, robot);
        REQUIRE(state.has_value());
        CHECK(drawnZ() == doctest::Approx(handZ("idle", state->second)).epsilon(1e-3));
        CHECK(setAnimationParameter(world, assets, robot, "speed", 1.0f));
        const float idle = handZ("idle", state->second);
        const float walk = handZ("walk", state->second);
        const float mixed = drawnZ();
        CHECK(mixed == doctest::Approx((idle + walk) / 2).epsilon(0.02));
        // The blended cycle is the average of idle's 2 s and walk's 1 s.
        CHECK(*animationStateLength(world, assets, robot) == doctest::Approx(1.5f));

        // Naming a state in the component goes there on the next step.
        world.get<AnimationStateMachine>(robot)->state = "wave";
        std::vector<AnimationEvent> events = updateAnimators(world, assets, 1.0f / 60.0f);
        REQUIRE(events.size() == 1);
        CHECK(events[0].kind == AnimationEvent::Kind::StateChange);
        CHECK(events[0].state == "wave");
        CHECK(animationState(world, assets, robot)->first == "wave");
        // A name that is not a state is put back.
        world.get<AnimationStateMachine>(robot)->state = "nowhere";
        CHECK(updateAnimators(world, assets, 1.0f / 60.0f).empty());
        CHECK(world.get<AnimationStateMachine>(robot)->state == "wave");
    };
    CHECK(game->run() == 0);
    CHECK(probed);
}
