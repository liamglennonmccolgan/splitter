// Checks that the stress scenes stay in canonical form. How they run is covered by the
// stress_*_headless_smoke tests.
#include "TestUtil.hpp"

#include <splitter/camera/CameraRigs.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/fluid/FluidSystem.hpp>
#include <splitter/nav/Navigation.hpp>
#include <splitter/physics/Physics.hpp>
#include <splitter/physics/Physics2D.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/render/Components3D.hpp>
#include <splitter/render/Particles.hpp>
#include <splitter/scene/Scene.hpp>
#include <splitter/script/ScriptEngine.hpp>

#include <doctest/doctest.h>

#include <filesystem>
#include <string>

using namespace splitter;

TEST_CASE("the stress scenes are saved in canonical form") {
    for (const std::string file :
         {"assets/scenes/battle", "assets/scenes/horde", "assets/scenes/demolition",
          "assets/scenes/city", "assets/scenes/flood", "assets/scenes/storm",
          "assets2d/scenes/swarm"}) {
        CAPTURE(file);
        const auto text = fs::readFile(test::sourceDir() + "/apps/stress/" + file + ".json");
        REQUIRE(text.has_value());
        World world;
        registerSceneComponents(world.registry());
        registerRenderComponents(world.registry());
        registerRender3DComponents(world.registry());
        registerParticleComponents(world.registry());
        registerCameraComponents(world.registry());
        registerPhysicsComponents(world.registry());
        registerPhysics2DComponents(world.registry());
        registerNavComponents(world.registry());
        registerFluidComponents(world.registry());
        registerScriptComponents(world.registry());
        std::string error;
        REQUIRE_MESSAGE(scene::load(world, *text, &error), error);
        const std::string saved = scene::save(world);
        if (saved != *text) {
            const auto out = std::filesystem::current_path() /
                             (std::filesystem::path(file).stem().string() + ".canonical.json");
            fs::writeFile(out.generic_string(), saved);
            FAIL_CHECK("not canonical; compare it with " << out.generic_string());
        }
    }
}
