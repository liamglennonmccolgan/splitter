// Blend spaces, layers, and morph targets of animation graphs in a running game.
#include "TestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/render/Animation.hpp>
#include <splitter/render/AnimationGraph.hpp>
#include <splitter/render/RenderSystem3D.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/scene/Scene.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <functional>
#include <sstream>

using namespace splitter;

namespace {

constexpr float kStep = 1.0f / 60.0f;

std::string robotFile() {
    std::ifstream in(std::string(SPLITTER_SOURCE_DIR) + "/apps/crpg/assets/models/robot.gltf",
                     std::ios::binary);
    std::ostringstream s;
    s << in.rdbuf();
    return s.str();
}

constexpr const char* kScene = R"({"entities": [
  {"name": "camera", "Transform3D": {"position": {"x": 0.0, "y": 2.0, "z": 8.0}}, "Camera3D": {}},
  {
    "name": "robot",
    "Transform3D": {},
    "MeshRenderer": {"mesh": "models/robot.gltf"},
    "AnimationStateMachine": {"graph": "anims/robot.anim.json"},
    "Script": {"path": "scripts/robot.lua"}
  }
]})";

/// Runs `probe` once everything is loaded, at the start of the second fixed
/// step. The probe steps the animation itself.
class ProbeGame : public Game {
public:
    using Game::Game;
    std::function<void(ProbeGame&)> probe;

    World& w() { return world(); }
    RenderAssets3D& assets() { return *renderAssets3D(); }
    Entity robot() { return world().findByName("robot"); }
    const ModelRig& rig() { return *assets().model("models/robot.gltf")->rig; }
    bool set(const char* parameter, float value) {
        return setAnimationParameter(world(), assets(), robot(), parameter, value);
    }
    std::vector<AnimationEvent> step(int count = 1) {
        std::vector<AnimationEvent> all;
        for (int i = 0; i < count; ++i) {
            for (AnimationEvent& e : updateAnimators(world(), assets(), kStep)) {
                all.push_back(std::move(e));
            }
        }
        return all;
    }
    ModelPose drawn() {
        ModelPose pose;
        CHECK(animatedPose(world(), robot(), rig(), 1.0f, pose));
        return pose;
    }
    ModelPose clip(const char* name, float fraction = 0.0f) {
        ModelPose pose;
        const AnimationClip* c = rig().clip(name);
        REQUIRE(c != nullptr);
        sampleClip(rig(), *c, fraction * c->duration, 1.0f, pose);
        return pose;
    }
    Quat turn(const ModelPose& pose, const char* bone) {
        return pose.rotation[static_cast<std::size_t>(rig().node(bone))];
    }

protected:
    void onSimulate(float /*dt*/) override {
        if (++m_steps == 2 && probe) {
            probe(*this);
        }
    }

private:
    int m_steps = 0;
};

/// Degrees between two rotations.
float apart(Quat a, Quat b) {
    const float d = std::abs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
    return 2.0f * std::acos(std::min(d, 1.0f)) * 180.0f / kPi;
}

void play(const char* graph, const char* script, const std::function<void(ProbeGame&)>& probe) {
    test::TempDir dir("animation-layers");
    dir.write("game.json", R"({"startScene": "scenes/main.json", "graphics": "3d"})");
    dir.write("scenes/main.json", kScene);
    dir.write("scripts/robot.lua", script);
    dir.write("anims/robot.anim.json", graph);
    dir.write("models/robot.gltf", robotFile());
    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 10;
    ProbeGame game(config, *settings);
    bool probed = false;
    game.probe = [&](ProbeGame& g) {
        probed = true;
        if (probe) {
            probe(g);
        }
    };
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
    CHECK(probed);
}

} // namespace

TEST_CASE("blend spaces mix clips by two parameters") {
    play(R"({
      "parameters": {"x": 0.0, "y": 0.0},
      "states": {"move": {"blendBy": ["x", "y"], "clips": [
        {"clip": "aim", "at": [0, 0]}, {"clip": "aim_up", "at": [0, 1]},
        {"clip": "aim_down", "at": [0, -1]}, {"clip": "wave", "at": [1, 0]},
        {"clip": "walk", "at": [2, 2], "speed": -1}]}}
    })",
         "return {}", [](ProbeGame& g) {
             const auto head = [&](float x, float y) {
                 CHECK(g.set("x", x));
                 CHECK(g.set("y", y));
                 return g.turn(g.drawn(), "head");
             };
             // Exactly one clip at that clip's place, halfway between two, and held past the
             // outermost.
             CHECK(apart(head(0, 1), g.turn(g.clip("aim_up"), "head")) < 0.1f);
             CHECK(apart(head(0, -1), g.turn(g.clip("aim_down"), "head")) < 0.1f);
             CHECK(apart(head(0, 0.5f), Quat::fromEuler({18.0f * kPi / 180.0f, 0, 0})) < 0.1f);
             CHECK(apart(head(0, 5), head(0, 2)) < 0.1f);
             // Nothing jumps on the way around.
             Quat before = head(1, 0);
             for (int i = 1; i <= 360; ++i) {
                 const float a = static_cast<float>(i) * kPi / 180.0f;
                 const Quat now = head(1.3f * std::cos(a), 1.3f * std::sin(a));
                 if (i > 1) {
                     CHECK(apart(before, now) < 3.0f);
                 }
                 before = now;
             }
             // A negative speed plays backwards, in step with the rest.
             CHECK(g.set("x", 2));
             CHECK(g.set("y", 2));
             g.step(10);
             const auto state = animationState(g.w(), g.assets(), g.robot());
             REQUIRE(state.has_value());
             REQUIRE(state->second > 0.05f);
             CHECK(apart(g.turn(g.drawn(), "leg.R"),
                         g.turn(g.clip("walk", 1.0f - state->second), "leg.R")) < 0.1f);
         });
}

TEST_CASE("layers play over part of the body while the legs keep walking") {
    play(R"({
      "parameters": {"aiming": false, "pitch": 0.0},
      "states": {"walk": {"clip": "walk"}},
      "masks": {"upper": ["spine", "!head"]},
      "layers": {
        "aim": {"mask": "upper", "weightBy": "aiming", "fade": 0.1,
                "states": {"aim": {"clip": "aim_up"}}},
        "pitch": {"additive": true, "relativeTo": "aim", "weightBy": "pitch",
                  "states": {"up": {"clip": "aim_up"}}, "mask": ["head"]}
      }
    })",
         "return {}", [](ProbeGame& g) {
             const auto walking = [&] {
                 return g.clip("walk", animationState(g.w(), g.assets(), g.robot())->second);
             };
             g.step(5);
             CHECK(apart(g.turn(g.drawn(), "arm.R"), g.turn(walking(), "arm.R")) < 0.1f);

             CHECK(g.set("aiming", 1));
             g.step(3); // half of its fade
             const Quat from = g.turn(walking(), "arm.R");
             const Quat to = g.turn(g.clip("aim_up"), "arm.R");
             CHECK(apart(g.turn(g.drawn(), "arm.R"), slerp(from, to, 0.5f)) < 0.5f);
             g.step(4);
             const ModelPose pose = g.drawn();
             CHECK(apart(g.turn(pose, "arm.R"), to) < 0.1f);
             CHECK(apart(g.turn(pose, "forearm.L"), g.turn(g.clip("aim_up"), "forearm.L")) < 0.1f);
             CHECK(apart(g.turn(pose, "leg.R"), g.turn(walking(), "leg.R")) < 0.1f);
             CHECK(apart(g.turn(pose, "head"), Quat{}) < 0.1f); // masked out; walk leaves it

             // The additive layer turns the head by the difference of its clip and "aim": 36
             // degrees.
             CHECK(g.set("pitch", 0.5f));
             g.step();
             CHECK(apart(g.turn(g.drawn(), "head"), Quat::fromEuler({18.0f * kPi / 180.0f, 0, 0})) <
                   0.1f);
             CHECK(apart(g.turn(g.drawn(), "arm.R"), to) < 0.1f);
         });
}

TEST_CASE("layers have states of their own, share triggers, and show what is below when empty") {
    play(R"({
      "parameters": {"go": "trigger"},
      "states": {"idle": {"clip": "idle"}, "walk": {"clip": "walk"}},
      "transitions": [{"from": "idle", "to": "walk", "when": "go", "blend": 0.0}],
      "layers": {"gesture": {
        "states": {"none": {}, "wave": {"clip": "wave", "loop": false}},
        "transitions": [{"from": "none", "to": "wave", "when": "go", "blend": 0.2},
                        {"from": "wave", "to": "none", "atEnd": true, "blend": 0.2}]
      }}
    })",
         R"(
        local Robot = {}
        function Robot:start()
            assert(anim.state(self.entity) == "idle")
            assert(anim.state(self.entity, "gesture") == "none")
            assert(anim.state(self.entity, "bogus") == nil)
            assert(anim.play(self.entity, "wave") == false, "not a base state")
            assert(anim.play(self.entity, "none", {layer = "gesture"}))
        end
        return Robot
    )",
         [](ProbeGame& g) {
             CHECK(g.set("go", 1));
             auto events = g.step();
             // Both took the trigger in the same step, and it is used up.
             REQUIRE(events.size() == 2);
             CHECK(events[0].layer.empty());
             CHECK(events[0].state == "walk");
             CHECK(events[1].layer == "gesture");
             CHECK(events[1].state == "wave");
             CHECK(*animationParameter(g.w(), g.assets(), g.robot(), "go") == 0.0f);
             CHECK(g.w().get<AnimationStateMachine>(g.robot())->state == "walk");

             // Fading in from nothing starts at the walk below it, without a jump.
             const auto walkArm = [&] {
                 return g.turn(g.clip("walk", animationState(g.w(), g.assets(), g.robot())->second),
                               "arm.L");
             };
             CHECK(apart(g.turn(g.drawn(), "arm.L"), walkArm()) < 0.1f);
             g.step(30);
             CHECK(apart(g.turn(g.drawn(), "arm.L"), walkArm()) > 90.0f);
             CHECK(g.drawn().morphs[1] > 0.99f); // the wave's surprised face
             events = g.step(62);
             REQUIRE(events.size() == 2);
             CHECK(events[0].kind == AnimationEvent::Kind::End);
             CHECK(events[0].layer == "gesture");
             CHECK(events[0].clip == "wave");
             CHECK(events[1].state == "none");
             g.step(15);
             CHECK(apart(g.turn(g.drawn(), "arm.L"), walkArm()) < 0.1f);

             // Jumping there by name.
             CHECK(playAnimationState(g.w(), g.assets(), g.robot(), "wave", "gesture"));
             CHECK(g.step().size() == 1);
             CHECK(animationState(g.w(), g.assets(), g.robot(), "gesture")->first == "wave");
             CHECK_FALSE(playAnimationState(g.w(), g.assets(), g.robot(), "walk", "gesture"));
         });
}

TEST_CASE("built-in parameters tell which way an entity moves and turns") {
    play(R"({"states": {"idle": {"clip": "idle"}}})", "return {}", [](ProbeGame& g) {
        // Facing +X (a quarter turn to the right), moving 2 m/s that way and 1 m/s to its
        // right (+Z), while turning left at 90 degrees per second.
        auto* sm = g.w().get<AnimationStateMachine>(g.robot());
        const auto value = [&](const char* name) {
            return *animationParameter(g.w(), g.assets(), g.robot(), name);
        };
        for (const float smoothing : {0.0f, 0.1f}) {
            CAPTURE(smoothing);
            sm->smoothing = smoothing;
            float yaw = -0.5f * kPi - 0.5f * kPi * 0.5f;
            for (int i = 0; i < 30; ++i) {
                auto* t = g.w().get<Transform3D>(g.robot());
                yaw += 0.5f * kPi * kStep;
                t->rotation = Quat::fromEuler({0.3f, yaw, 0.0f});
                t->position += Vec3{2.0f, 0.5f, 1.0f} * kStep;
                g.step();
            }
            CHECK(value("$speed") == doctest::Approx(std::sqrt(5.0f)).epsilon(0.01));
            CHECK(value("$verticalSpeed") == doctest::Approx(0.5f).epsilon(0.01));
            CHECK(value("$forwardSpeed") == doctest::Approx(2.0f).epsilon(0.01));
            CHECK(value("$rightSpeed") == doctest::Approx(1.0f).epsilon(0.01));
            CHECK(value("$turnSpeed") == doctest::Approx(90.0f).epsilon(0.01));
        }
        // Positions that arrive every third step (20 a second) read as an even speed.
        for (int i = 0; i < 30; ++i) {
            if (i % 3 == 0) {
                g.w().get<Transform3D>(g.robot())->position += Vec3{6.0f, 0.0f, 0.0f} * kStep;
            }
            g.step();
            if (i > 6) {
                CHECK(value("$speed") == doctest::Approx(2.0f).epsilon(0.01));
            }
        }
    });
}

TEST_CASE("scripts hold morph targets over the animation and let them go") {
    play(R"({"states": {"wave": {"clip": "wave"}}})",
         R"(
        local Robot = {}
        function Robot:start()
            local names = anim.morphs(self.entity)
            assert(#names == 2 and names[1] == "blink" and names[2] == "surprise")
            assert(#anim.morphs(world.find("camera")) == 0)
            assert(anim.morph(self.entity, "blink") == 0)
            assert(anim.morph(self.entity, "frown") == nil)
            assert(anim.morph(self.entity, "frown", 1) == false)
            assert(anim.morph(self.entity, "blink", 0.5) and anim.morph(self.entity, "blink", 0.75))
            assert(anim.morph(self.entity, "blink") == 0.75)
        end
        return Robot
    )",
         [](ProbeGame& g) {
             g.step(30);
             const ModelPose pose = g.drawn();
             CHECK(pose.morphs[0] == 0.75f);
             CHECK(pose.morphs[1] > 0.99f); // still the wave's
             CHECK(scene::save(g.w()).find("\"MorphTargets\"") != std::string::npos);
             CHECK(g.scripts().run("anim.morph(world.find('robot'), 'blink', false)"));
             CHECK(g.drawn().morphs[0] == 0.0f);
             CHECK(g.w().get<MorphTargets>(g.robot())->targets.empty());
             // They need no animation at all.
             g.w().remove<AnimationStateMachine>(g.robot());
             CHECK(g.scripts().run("anim.morph(world.find('robot'), 'surprise', 0.25)"));
             CHECK(g.drawn().morphs[1] == 0.25f);
         });
}
