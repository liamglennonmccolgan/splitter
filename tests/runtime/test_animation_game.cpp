// Animated models in a running game: Animator, end events, anim.* in Lua, and bone attachments.
#include "TestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/render/Animation.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/scene/Scene.hpp>

#include <doctest/doctest.h>

#include <fstream>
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

constexpr const char* kScene = R"({"entities": [
  {"name": "camera", "Transform3D": {"position": {"x": 0.0, "y": 2.0, "z": 8.0}}, "Camera3D": {}},
  {
    "name": "robot",
    "Transform3D": {
      "position": {"x": 5.0, "y": 0.0, "z": 0.0},
      "rotation": {"x": 0.0, "y": 90.0, "z": 0.0}
    },
    "MeshRenderer": {"mesh": "models/robot.gltf"},
    "Animator": {"clip": "idle"},
    "Script": {"path": "scripts/robot.lua"},
    "children": [{"name": "sword", "Transform3D": {}, "BoneAttachment": {"bone": "hand.R"}, "MeshRenderer": {}}]
  },
  {"name": "statue", "Transform3D": {}, "MeshRenderer": {"mesh": "models/robot.gltf"}}
]})";

constexpr const char* kScript = R"(
local Robot = {}
function Robot:start()
    local clips = anim.clips(self.entity)
    assert(#clips == 9 and clips[1] == "idle", "clips")
    assert(anim.length(self.entity, "walk") == 1)
    assert(anim.length(self.entity) == 2) -- the clip playing: idle
    assert(anim.play(self.entity, "dance") == false)
    assert(anim.play(world.find("camera"), "walk") == false) -- nothing to animate
    assert(anim.bone(self.entity, "tail") == nil)
    assert(anim.play(self.entity, "wave", {loop = false, speed = 3, blend = 0}))
    _G.ends = 0
end
function Robot:onAnimationEnd(event)
    _G.ends = _G.ends + 1
    _G.ended = event.clip
    anim.play(self.entity, "walk", {loop = true, speed = 1, blend = 0.1})
end
function Robot:update(dt)
    -- The sword was put on the hand at the end of the last step, in the pose anim.bone sees now.
    local hand = anim.bone(self.entity, "hand.R")
    local sword = world.get(world.find("sword"), "Transform3D").position
    local dx, dy, dz = hand.x - sword.x, hand.y - sword.y, hand.z - sword.z
    _G.worst = math.max(_G.worst or 0, math.sqrt(dx * dx + dy * dy + dz * dz))
    _G.handHeight = hand.y
end
return Robot
)";

} // namespace

TEST_CASE("animators play clips, report ends to scripts, and carry bone attachments") {
    test::TempDir dir("animation-game");
    dir.write("game.json", R"({"startScene": "scenes/main.json", "graphics": "3d"})");
    dir.write("scenes/main.json", kScene);
    dir.write("scripts/robot.lua", kScript);
    dir.write("models/robot.gltf", robotFile());

    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 60; // one second: the wave (0.5 s at triple speed) ends, then a walk
    Game game(config, *settings);
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);

    World& world = game.world();
    const Entity robot = world.findByName("robot");
    const auto* animator = world.get<Animator>(robot);
    REQUIRE(animator != nullptr);
    CHECK(animator->clip == "walk");
    CHECK(animator->loop);
    CHECK(animator->time > 0.3f);
    CHECK(animator->time < 0.7f);
    CHECK(game.scripts().run("assert(_G.ends == 1 and _G.ended == 'wave')"));
    CHECK(game.scripts().run("assert(_G.worst < 1e-3, 'sword off the hand: ' .. _G.worst)"));
    // The hand hangs at the robot's side while walking (it was raised over the head to wave).
    CHECK(game.scripts().run("assert(_G.handHeight > 0.6 and _G.handHeight < 1.3)"));
    // The robot turned 90 degrees, so its right hand is on the world's -Z side of it.
    const auto* sword = world.get<Transform3D>(world.findByName("sword"));
    CHECK(sword->position.z < -0.2f);
    CHECK(sword->position.x == doctest::Approx(5.0f).epsilon(0.1));

    // Both robots drew skinned: one 13-joint palette per part, the statue's at rest.
    const Frame3D& frame = game.renderer3D().frame();
    CHECK(frame.palettes.size() >= 2);
    CHECK(frame.palettes.size() % 2 == 0);
    for (const auto& palette : frame.palettes) {
        CHECK(palette.size() == 13);
    }

    // Animators and attachments save with the scene.
    const std::string saved = scene::save(world);
    CHECK(saved.find("\"Animator\"") != std::string::npos);
    CHECK(saved.find("\"BoneAttachment\"") != std::string::npos);
}
