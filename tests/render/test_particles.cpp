// Particles: effect files, the simulation (shapes, bursts, rates, forces,
// curves, collisions), drawing in 2D and 3D, and the Lua API.
#include "TestUtil.hpp"
#include "render/Backend3D.hpp"

#include <splitter/assets/AssetManager.hpp>
#include <splitter/ecs/Transform.hpp>
#include <splitter/ecs/World.hpp>
#include <splitter/render/Particles.hpp>
#include <splitter/render/RenderSystem3D.hpp>
#include <splitter/render/Renderer2D.hpp>
#include <splitter/render/Renderer3D.hpp>
#include <splitter/runtime/Game.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

using namespace splitter;

namespace {

/// A world with the particle component registered and one emitter at `position`.
struct Fixture {
    explicit Fixture(const std::string& name) : dir(name), assets(dir.path()) {
        registerParticleComponents(world.registry());
    }
    Entity emitter(const std::string& effect, Vec3 position = {}, bool twoD = false) {
        dir.write(effect, files[effect]);
        const Entity e = world.create();
        if (twoD) {
            world.add(e, Transform2D{{position.x, position.y}, 0.0f, {1.0f, 1.0f}});
        } else {
            Transform3D t;
            t.position = position;
            world.add(e, t);
        }
        ParticleEmitter emitter;
        emitter.effect = effect;
        world.add(e, emitter);
        return e;
    }
    /// Steps at 60 Hz for `seconds`.
    void run(ParticleSystem& particles, float seconds) {
        const int steps = static_cast<int>(std::lround(seconds * 60.0f));
        for (int i = 0; i < steps; ++i) {
            for (const Entity e : particles.step(world, 1.0f / 60.0f)) {
                world.destroy(e);
            }
        }
    }

    test::TempDir dir;
    AssetManager assets;
    World world;
    std::map<std::string, std::string> files;
};

ParticleInstance dot(Vec3 at, float size, Color color, Vec3 stretch = {}) {
    ParticleInstance p;
    p.position = at;
    p.size = size;
    p.color = color;
    p.stretch = stretch;
    return p;
}

} // namespace

TEST_CASE("effect files parse every field, with ranges, curves, and hex colors") {
    std::string error;
    const auto effect = parseParticleEffect(R"({
        "localSpace": true, "maxParticles": 50, "duration": 2, "loop": false,
        "rate": 12, "rateOverDistance": 3,
        "bursts": [{"time": 0.5, "count": 8, "cycles": 3, "interval": 0.25}],
        "lifetime": [0.5, 1.5], "speed": 4, "size": [0.1, 0.2], "rotation": [0, 90], "spin": 45,
        "shape": {"type": "cone", "radius": 0.3, "angle": 20, "surface": true},
        "randomDirection": 0.2, "inheritVelocity": 0.5,
        "gravity": {"x": 0, "y": -9.81, "z": 0}, "drag": 0.5,
        "color": ["#ff000080", {"r": 0, "g": 1, "b": 0}], "sizeOverLife": [{"t": 0, "value": 1},
        {"t": 1, "value": 0}], "speedOverLife": [1, 0.5], "tint": "#ffffff",
        "emissive": 3, "texture": "fx/smoke.png", "columns": 4, "rows": 2, "frameRate": 12,
        "randomFrame": true, "blend": "additive", "align": "velocity", "stretch": 0.2,
        "collision": {"mode": "plane", "height": 1, "bounce": 0.5, "friction": 0.1, "die": true}
    })",
                                            &error);
    REQUIRE_MESSAGE(effect.has_value(), error);
    CHECK(effect->localSpace);
    CHECK(effect->maxParticles == 50);
    CHECK(effect->duration == doctest::Approx(2.0f));
    CHECK_FALSE(effect->loop);
    CHECK(effect->rate == doctest::Approx(12.0f));
    CHECK(effect->rateOverDistance == doctest::Approx(3.0f));
    REQUIRE(effect->bursts.size() == 1);
    CHECK(effect->bursts[0].count == 8);
    CHECK(effect->bursts[0].cycles == 3);
    CHECK(effect->lifetime.min == doctest::Approx(0.5f));
    CHECK(effect->lifetime.max == doctest::Approx(1.5f));
    CHECK(effect->speed.min == doctest::Approx(4.0f));
    CHECK(effect->speed.max == doctest::Approx(4.0f));
    CHECK(effect->shape == ParticleEffect::Shape::Cone);
    CHECK(effect->fromSurface);
    CHECK(effect->angle == doctest::Approx(20.0f));
    CHECK(effect->gravity.y == doctest::Approx(-9.81f));
    REQUIRE(effect->color.keys.size() == 2);
    CHECK(effect->color.keys[0].value.r == doctest::Approx(1.0f));
    CHECK(effect->color.keys[0].value.a == doctest::Approx(128.0f / 255.0f));
    CHECK(effect->color.keys[1].t == doctest::Approx(1.0f));
    CHECK(effect->sizeScale.keys.size() == 2);
    CHECK(effect->blend == ParticleEffect::Blend::Additive);
    CHECK(effect->align == ParticleEffect::Align::Velocity);
    CHECK(effect->columns == 4);
    CHECK(effect->rows == 2);
    CHECK(effect->collision == ParticleEffect::Collision::Plane);
    CHECK(effect->planeHeight == doctest::Approx(1.0f));
    CHECK(effect->dieOnCollision);

    // An empty object is a valid (default) effect; mistakes are reported.
    CHECK(parseParticleEffect("{}").has_value());
    CHECK_FALSE(parseParticleEffect(R"({"blend": "glow"})", &error).has_value());
    CHECK(error.find("blend") != std::string::npos);
    CHECK_FALSE(parseParticleEffect(R"({"shape": {"type": "torus"}})", &error).has_value());
    CHECK_FALSE(parseParticleEffect(R"({"color": "#12"})", &error).has_value());
    CHECK_FALSE(parseParticleEffect(R"({"lifetime": [1, 2, 3]})", &error).has_value());
    CHECK_FALSE(parseParticleEffect("[1]", &error).has_value());
}

TEST_CASE("effects are written as canonical JSON that reads back the same") {
    // Defaults are left out.
    CHECK(writeParticleEffect({}) == "{}\n");
    ParticleEffect e;
    e.bursts.push_back({});
    CHECK(writeParticleEffect(e) == "{\"rate\": 10, \"bursts\": [{\"time\": 0, \"count\": 10}]}\n");
    e.rate = 0.0f; // which is what a file with bursts and no rate means
    CHECK(writeParticleEffect(e) == "{\"bursts\": [{\"time\": 0, \"count\": 10}]}\n");
    e.bursts.clear();
    CHECK(writeParticleEffect(e) == "{\"rate\": 0}\n");

    // Every field survives.
    const std::string all = R"({"simulation": "gpu", "loop": false, "duration": 2, "rate": 12.5,
        "rateOverDistance": 3, "bursts": [{"time": 0.5, "count": 8, "cycles": 3, "interval": 0.25}],
        "maxParticles": 50, "fallbackParticles": 9, "lifetime": [0.5, 1.5], "speed": 4,
        "size": [0.1, 0.2], "rotation": [0, 90], "spin": 45, "shape": {"type": "box", "angle": 20,
        "radius": 0.3, "size": {"x": 1, "y": 2, "z": 3}, "surface": true}, "randomDirection": 0.2,
        "inheritVelocity": 0.5, "localSpace": true, "gravity": {"x": 0, "y": -9.81, "z": 0},
        "drag": 0.5, "color": ["#ff000080", {"r": 2, "g": 1, "b": 0, "a": 1}],
        "sizeOverLife": [{"t": 0, "value": 1}, {"t": 0.2, "value": 3}, {"t": 1, "value": 0}],
        "speedOverLife": [1, 0.5], "tint": "#808080", "blend": "additive", "emissive": 3,
        "lighting": 0.5, "softness": 2, "align": "velocity", "stretch": 0.2,
        "texture": "fx/smoke.png", "columns": 4, "rows": 2, "frameRate": 12, "randomFrame": true,
        "layer": 3, "collision": {"mode": "plane", "height": 1, "bounce": 0.5, "friction": 0.1,
        "die": true}})";
    const auto effect = parseParticleEffect(all);
    REQUIRE(effect.has_value());
    const std::string written = writeParticleEffect(*effect);
    const auto squeeze = [](std::string text) {
        std::erase_if(text, [](char c) { return c == ' ' || c == '\n'; });
        return text;
    };
    CHECK(squeeze(written) == squeeze(all));
    CHECK(writeParticleEffect(*parseParticleEffect(written)) == written);
}

TEST_CASE("writing an effect over its file changes only what changed") {
    const std::string file = R"({
  // By hand.
  "size": [0.1, 0.20],
  "note": "for the forge",
  "drag": 0,
  "bursts": [{"count": 5}],
  "color": "#ffffff"
}
)";
    auto effect = parseParticleEffect(file);
    REQUIRE(effect.has_value());
    CHECK(writeParticleEffect(*effect, file) == file); // comments and all
    effect->speed = {2.0f, 3.0f};
    effect->loop = false;
    CHECK(writeParticleEffect(*effect, file) == R"({
  "loop": false,
  "size": [0.1, 0.2],
  "note": "for the forge",
  "drag": 0,
  "bursts": [{"count": 5}],
  "speed": [2, 3],
  "color": "#ffffff"
}
)");
    effect->size = ParticleEffect{}.size;
    CHECK(writeParticleEffect(*effect, file).find("size") == std::string::npos);
    effect->bursts.clear(); // the rate it left out was 0, and still is
    const auto again = parseParticleEffect(writeParticleEffect(*effect, file));
    REQUIRE(again.has_value());
    CHECK(again->rate == 0.0f);
    CHECK(again->bursts.empty());

    // The samples' own files.
    for (const char* sample : {"fps", "crpg", "rts", "platformer", "stress"}) {
        const std::string folder = test::sourceDir() + "/apps/" + sample + "/assets/effects";
        for (const auto& item : std::filesystem::directory_iterator(folder)) {
            std::ifstream in(item.path(), std::ios::binary);
            const std::string text{std::istreambuf_iterator<char>(in), {}};
            const auto loaded = parseParticleEffect(text);
            REQUIRE_MESSAGE(loaded.has_value(), item.path().string());
            CHECK(writeParticleEffect(*loaded, text) == text);
            const auto copy = parseParticleEffect(writeParticleEffect(*loaded));
            REQUIRE(copy.has_value());
            CHECK_MESSAGE(writeParticleEffect(*copy, text) == text, item.path().string());
        }
    }
}

TEST_CASE("bursts and rates emit the right counts, and particles die at the end of life") {
    Fixture f("particles-counts");
    f.files["burst.json"] = R"({"loop": false, "duration": 1, "rate": 0,
        "bursts": [{"time": 0, "count": 30}, {"time": 0.5, "count": 5, "cycles": 2,
        "interval": 0.1}], "lifetime": 2, "speed": 1})";
    f.files["rate.json"] = R"({"rate": 20, "lifetime": 10, "speed": 0})";
    const Entity burst = f.emitter("burst.json");
    const Entity rate = f.emitter("rate.json", {5.0f, 0.0f, 0.0f});
    ParticleSystem particles(f.assets);

    particles.step(f.world, 1.0f / 60.0f);
    CHECK(particles.count(burst) == 30);
    f.run(particles, 0.5f); // the second burst fires at 0.5 s and 0.6 s
    CHECK(particles.count(burst) == 35);
    f.run(particles, 0.2f);
    CHECK(particles.count(burst) == 40);
    CHECK(particles.count(rate) == doctest::Approx(15).epsilon(0.1)); // 20/s for 0.72 s
    f.run(particles, 2.0f);
    CHECK(particles.count(burst) == 0); // every particle lived 2 s
    CHECK(particles.count() == particles.count(rate));

    // Stopping keeps the live particles; playing a one-shot again restarts it.
    f.world.get<ParticleEmitter>(rate)->playing = false;
    const std::size_t before = particles.count(rate);
    f.run(particles, 0.5f);
    CHECK(particles.count(rate) == before);
    f.world.get<ParticleEmitter>(burst)->playing = false;
    particles.step(f.world, 1.0f / 60.0f);
    f.world.get<ParticleEmitter>(burst)->playing = true;
    particles.step(f.world, 1.0f / 60.0f);
    CHECK(particles.count(burst) == 30);

    // burst() fires on demand; clear() removes; maxParticles caps.
    particles.burst(f.world, rate, 7);
    CHECK(particles.count(rate) == before + 7);
    particles.clear(rate);
    CHECK(particles.count(rate) == 0);
    f.files["capped.json"] = R"({"maxParticles": 10, "bursts": [{"count": 100}]})";
    const Entity capped = f.emitter("capped.json");
    particles.step(f.world, 1.0f / 60.0f);
    CHECK(particles.count(capped) == 10);
}

TEST_CASE("particles move by speed, gravity, and drag, and follow curves over life") {
    Fixture f("particles-motion");
    f.files["up.json"] = R"({"bursts": [{"count": 1}], "loop": false, "lifetime": 3,
        "shape": {"type": "cone", "angle": 0}, "speed": 5, "gravity": {"x": 0, "y": -10, "z": 0},
        "size": 1, "sizeOverLife": [1, 0], "color": [{"r": 1, "g": 0, "b": 0, "a": 1},
        {"r": 0, "g": 0, "b": 1, "a": 0}]})";
    const Entity e = f.emitter("up.json", {0.0f, 2.0f, 0.0f});
    ParticleSystem particles(f.assets);
    particles.step(f.world, 1.0f / 60.0f);
    auto list = particles.instances(e);
    REQUIRE(list.size() == 1);
    CHECK(list[0].position.y > 2.0f);
    CHECK(list[0].color.r > 0.95f);
    f.run(particles, 0.5f);
    list = particles.instances(e);
    REQUIRE(list.size() == 1);
    // y = 2 + 5t - 5t^2 at about t = 0.5: 3.25 (Euler steps land close).
    CHECK(list[0].position.y == doctest::Approx(3.25f).epsilon(0.05));
    CHECK(std::abs(list[0].position.x) < 1e-4f);
    // Halfway through a 3 s life at ~0.52 s: size ~0.83, color moving to blue.
    CHECK(list[0].size == doctest::Approx(1.0f - 0.52f / 3.0f).epsilon(0.03));
    CHECK(list[0].color.b > 0.1f);
    CHECK(list[0].color.a < 0.9f);

    // Drag slows particles to a near stop.
    f.files["drag.json"] = R"({"bursts": [{"count": 1}], "loop": false, "lifetime": 5,
        "shape": {"type": "cone", "angle": 0}, "speed": 10, "drag": 3})";
    const Entity d = f.emitter("drag.json");
    particles.step(f.world, 1.0f / 60.0f);
    f.run(particles, 2.0f);
    const float y1 = particles.instances(d)[0].position.y;
    f.run(particles, 1.0f);
    CHECK(particles.instances(d)[0].position.y - y1 < 0.05f);
    CHECK(y1 < 4.0f);

    // Velocity alignment stretches particles along their motion.
    f.files["streak.json"] = R"({"bursts": [{"count": 1}], "loop": false, "lifetime": 1,
        "shape": {"type": "cone", "angle": 0}, "speed": 10, "size": 0.1, "align": "velocity",
        "stretch": 0.05})";
    const Entity s = f.emitter("streak.json");
    particles.step(f.world, 1.0f / 60.0f);
    const ParticleInstance streak = particles.instances(s)[0];
    CHECK(streak.stretch.y == doctest::Approx(0.1f + 10.0f * 0.05f));
}

TEST_CASE("shapes place and aim particles, local space follows the emitter") {
    Fixture f("particles-shapes");
    f.files["sphere.json"] = R"({"bursts": [{"count": 200}], "lifetime": 1, "speed": 0,
        "shape": {"type": "sphere", "radius": 2, "surface": true}})";
    f.files["box.json"] = R"({"bursts": [{"count": 200}], "lifetime": 1, "speed": 0,
        "shape": {"type": "box", "size": {"x": 4, "y": 0, "z": 2}}})";
    f.files["local.json"] = R"({"localSpace": true, "bursts": [{"count": 5}], "lifetime": 5,
        "speed": 0})";
    const Entity sphere = f.emitter("sphere.json", {10.0f, 0.0f, 0.0f});
    const Entity box = f.emitter("box.json");
    const Entity local = f.emitter("local.json");
    ParticleSystem particles(f.assets);
    particles.step(f.world, 1.0f / 60.0f);
    for (const ParticleInstance& p : particles.instances(sphere)) {
        CHECK(length(p.position - Vec3{10.0f, 0.0f, 0.0f}) == doctest::Approx(2.0f));
    }
    for (const ParticleInstance& p : particles.instances(box)) {
        CHECK(std::abs(p.position.x) <= 2.0f);
        CHECK(std::abs(p.position.z) <= 1.0f);
        CHECK(p.position.y == doctest::Approx(0.0f));
    }
    f.world.get<Transform3D>(local)->position = {0.0f, 7.0f, 0.0f};
    particles.step(f.world, 1.0f / 60.0f);
    for (const ParticleInstance& p : particles.instances(local)) {
        CHECK(p.position.y == doctest::Approx(7.0f));
    }

    // 2D emitters keep particles on the XY plane.
    f.files["flat.json"] = R"({"bursts": [{"count": 50}], "lifetime": 1, "speed": 3,
        "shape": {"type": "sphere", "radius": 1}})";
    const Entity flat = f.emitter("flat.json", {1.0f, 1.0f, 0.0f}, true);
    f.run(particles, 0.2f);
    for (const ParticleInstance& p : particles.instances(flat)) {
        CHECK(p.position.z == 0.0f);
    }
}

TEST_CASE("particles bounce off a plane or the world, or die on contact") {
    Fixture f("particles-collision");
    f.files["rain.json"] = R"({"bursts": [{"count": 20}], "loop": false, "lifetime": 3,
        "shape": {"type": "box", "size": {"x": 2, "y": 0, "z": 2}},
        "speed": 0, "gravity": {"x": 0, "y": -20, "z": 0},
        "collision": {"mode": "plane", "height": 0, "bounce": 0.5}})";
    f.files["die.json"] = R"({"bursts": [{"count": 20}], "loop": false, "lifetime": 3,
        "speed": 0, "gravity": {"x": 0, "y": -20, "z": 0},
        "collision": {"mode": "plane", "height": 0, "die": true}})";
    f.files["world.json"] = R"({"bursts": [{"count": 10}], "loop": false, "lifetime": 3,
        "shape": {"type": "cone", "angle": 0}, "speed": 10,
        "collision": {"mode": "world", "bounce": 1, "friction": 0}})";
    const Entity rain = f.emitter("rain.json", {0.0f, 3.0f, 0.0f});
    const Entity die = f.emitter("die.json", {5.0f, 3.0f, 0.0f});
    const Entity wall = f.emitter("world.json", {-5.0f, 0.0f, 0.0f});
    ParticleSystem particles(f.assets);
    // A ceiling at y = 2 over the third emitter.
    particles.setCollider([](Vec3 from, Vec3 to, bool) -> std::optional<ParticleHit> {
        if (from.y < 2.0f && to.y >= 2.0f) {
            const float t = (2.0f - from.y) / (to.y - from.y);
            return ParticleHit{from + (to - from) * t, {0.0f, -1.0f, 0.0f}};
        }
        return std::nullopt;
    });
    f.run(particles, 1.5f);
    REQUIRE(particles.count(rain) == 20);
    for (const ParticleInstance& p : particles.instances(rain)) {
        CHECK(p.position.y >= 0.0f);
    }
    CHECK(particles.count(die) == 0);
    REQUIRE(particles.count(wall) == 10);
    for (const ParticleInstance& p : particles.instances(wall)) {
        CHECK(p.position.y < 2.0f); // turned back by the ceiling
    }
}

TEST_CASE("finished one-shots remove their entity, orphaned particles finish their lives") {
    Fixture f("particles-lifetime");
    f.files["pop.json"] = R"({"loop": false, "duration": 0.1, "bursts": [{"count": 4}],
        "lifetime": 0.5})";
    f.files["smoke.json"] = R"({"rate": 30, "lifetime": 1})";
    const Entity pop = f.emitter("pop.json");
    f.world.get<ParticleEmitter>(pop)->destroyWhenDone = true;
    const Entity smoke = f.emitter("smoke.json");
    ParticleSystem particles(f.assets);
    f.run(particles, 0.3f);
    CHECK(f.world.alive(pop));
    f.run(particles, 0.4f);
    CHECK_FALSE(f.world.alive(pop));

    const std::size_t alive = particles.count(smoke);
    CHECK(alive > 5);
    f.world.destroy(smoke);
    particles.step(f.world, 1.0f / 60.0f);
    CHECK(particles.count() > 0); // still drawn after the entity is gone
    f.run(particles, 1.1f);
    CHECK(particles.count() == 0);

    // Spawned effects need no entity, and play a looping effect once.
    CHECK(particles.spawn("fx/missing.json", {0.0f, 1.0f, 0.0f}) == false);
    f.dir.write("fx/boom.json", R"({"bursts": [{"count": 12}], "lifetime": 0.2})");
    CHECK(particles.spawn("fx/boom.json", {0.0f, 1.0f, 0.0f}));
    CHECK(particles.count() == 12);
    f.run(particles, 1.5f);
    CHECK(particles.count() == 0);
}

TEST_CASE("the same seed and steps give the same particles") {
    auto simulate = [](const char* name) {
        Fixture f(name);
        f.files["fx.json"] = R"({"rate": 50, "lifetime": [0.5, 1], "speed": [1, 3],
            "shape": {"type": "sphere", "radius": 1}, "randomDirection": 0.5})";
        const Entity e = f.emitter("fx.json");
        ParticleSystem particles(f.assets);
        f.run(particles, 0.5f);
        return particles.instances(e);
    };
    const auto a = simulate("particles-seed-a");
    const auto b = simulate("particles-seed-b");
    REQUIRE(a.size() == b.size());
    REQUIRE(!a.empty());
    for (std::size_t i = 0; i < a.size(); ++i) {
        CHECK(a[i].position == b[i].position);
    }
}

TEST_CASE("a preview plays without an entity, again and again, and can move") {
    Fixture f("particles-preview");
    f.dir.write("pop.json", R"({"loop": false, "duration": 0.1, "bursts": [{"count": 5}],
                                "lifetime": 0.2, "speed": 0})");
    f.dir.write("trail.json",
                R"({"rate": 0, "rateOverDistance": 10, "lifetime": 100, "speed": 0})");
    ParticleSystem particles(f.assets);
    ParticlePreview preview;
    preview.effect = "pop.json";
    particles.setPreview(preview);
    int pops = 0;
    std::size_t last = 0;
    for (int i = 0; i < 60; ++i) {
        particles.step(f.world, 1.0f / 60.0f);
        pops += particles.previewCount() > last ? 1 : 0;
        last = particles.previewCount();
    }
    CHECK(pops >= 4);
    CHECK(particles.count() == 0); // it is not one of the world's
    preview.speed = 0.0f;
    particles.setPreview(preview);
    particles.restartPreview();
    particles.step(f.world, 1.0f);
    CHECK(particles.previewCount() == 0);

    preview = {};
    preview.effect = "trail.json";
    preview.moveRadius = 2.0f;
    preview.moveSpeed = 4.0f;
    particles.setPreview(preview);
    for (int i = 0; i < 60; ++i) {
        particles.step(f.world, 1.0f / 60.0f);
    }
    CHECK(particles.previewCount() == doctest::Approx(40).epsilon(0.1));
    particles.setPreview(std::nullopt);
    CHECK(particles.previewCount() == 0);

    // An effect in place of a file's.
    ParticleEffect held;
    held.drag = -1.0f;
    held.rate = 77.0f;
    particles.setEffect("pop.json", held);
    CHECK(particles.effect("pop.json")->rate == 77.0f);
    CHECK(particles.effect("pop.json")->drag == 0.0f);
    particles.releaseEffects();
    CHECK(particles.effect("pop.json")->rate == 0.0f);
}

TEST_CASE("3D particles are submitted in batches, 2D particles become screen triangles") {
    Fixture f("particles-draw");
    f.files["sparks.json"] = R"({"bursts": [{"count": 6}], "lifetime": 1, "blend": "additive",
        "emissive": 4})";
    f.files["smoke.json"] = R"({"bursts": [{"count": 3}], "lifetime": 1, "speed": [0, 1]})";
    f.emitter("sparks.json");
    f.emitter("smoke.json");
    ParticleSystem particles(f.assets);
    particles.step(f.world, 1.0f / 60.0f);

    Renderer3D r; // headless
    RenderAssets3D assets(r, f.assets);
    View3D view;
    view.eye = {0.0f, 2.0f, 8.0f};
    view.view = Mat4::lookAt(view.eye, {});
    view.projection = Mat4::perspective(degreesToRadians(60.0f), 16.0f / 9.0f, 0.1f, 100.0f);
    r.beginFrame(view);
    particles.draw3D(r, assets);
    r.endFrame();
    REQUIRE(r.frame().particles.size() == 2);
    std::size_t total = 0;
    bool sawAdditive = false;
    for (const ParticleBatch3D& batch : r.frame().particles) {
        total += batch.particles.size();
        CHECK(batch.texture != 0); // the built-in dot
        if (batch.additive) {
            sawAdditive = true;
            CHECK(batch.emissive == doctest::Approx(4.0f));
        } else {
            // Blended particles are sorted far to near.
            for (std::size_t i = 1; i < batch.particles.size(); ++i) {
                CHECK(lengthSquared(batch.particles[i - 1].position - view.eye) >=
                      lengthSquared(batch.particles[i].position - view.eye));
            }
        }
    }
    CHECK(total == 9);
    CHECK(sawAdditive);
    CHECK(r.stats().particles == 9);
    particles.releaseTextures();

    // 2D: one geometry command per emitter, additive where asked.
    Fixture g("particles-draw2d");
    g.files["sparks.json"] = f.files["sparks.json"];
    g.emitter("sparks.json", {}, true);
    ParticleSystem flat(g.assets);
    flat.step(g.world, 1.0f / 60.0f);
    Renderer2D r2;
    AssetCache<Texture> textures(
        g.assets, [](const std::string&) -> std::optional<Texture> { return std::nullopt; });
    r2.beginFrame(CameraView{});
    flat.draw2D(r2, textures);
    r2.endFrame();
    REQUIRE(r2.commands().size() == 1);
    CHECK(r2.commands()[0].blend == Blend2D::Add);
    REQUIRE(r2.geometry().size() == 1);
    CHECK(r2.geometry()[0].vertices.size() == 24);
    CHECK(r2.geometry()[0].indices.size() == 36);
    flat.releaseTextures();
}

TEST_CASE("the software backend draws blended and additive particles") {
    SDL_Surface* surface = SDL_CreateSurface(64, 64, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer* sdl = SDL_CreateSoftwareRenderer(surface);
    REQUIRE(sdl != nullptr);
    auto pixel = [&] {
        const auto* p = static_cast<const std::uint8_t*>(surface->pixels) + (32 * 64 + 32) * 4;
        return std::array<int, 3>{p[0], p[1], p[2]};
    };
    Frame3D frame;
    frame.view.eye = {0.0f, 0.0f, 5.0f};
    frame.view.view = Mat4::lookAt(frame.view.eye, {});
    frame.view.projection = Mat4::perspective(degreesToRadians(60.0f), 1.0f, 0.1f, 50.0f);
    frame.view.clearColor = {0.2f, 0.2f, 0.2f, 1.0f};
    frame.view.post.tonemap = PostProcess3D::Tonemap::None;
    auto backend = detail::createSoftwareBackend(sdl);
    ParticleBatch3D red;
    red.particles.push_back(dot({}, 1.0f, {1.0f, 0.0f, 0.0f, 1.0f}));
    frame.particles = {red};
    backend->render(frame);
    SDL_FlushRenderer(sdl);
    const auto blended = pixel();
    CHECK(blended[0] > 200);
    CHECK(blended[1] < 30);

    ParticleBatch3D glow;
    glow.additive = true;
    glow.particles.push_back(dot({}, 1.0f, {0.0f, 0.5f, 0.0f, 1.0f}));
    frame.particles = {glow};
    backend->render(frame);
    SDL_FlushRenderer(sdl);
    const auto added = pixel();
    CHECK(added[0] > 100); // the grey background shows through
    CHECK(added[1] > added[0] + 50);
    backend.reset();
    SDL_DestroyRenderer(sdl);
    SDL_DestroySurface(surface);
}

TEST_CASE("the GPU backend draws particles over the scene (skipped without a GPU)") {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        MESSAGE("skipped: no video subsystem");
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        return;
    }
    {
        Renderer3D r;
        if (!r.initOffscreen(64, 64)) {
            MESSAGE("skipped: no GPU device");
        } else {
            View3D view;
            view.eye = {0.0f, 0.0f, 5.0f};
            view.view = Mat4::lookAt(view.eye, {});
            view.projection = Mat4::perspective(degreesToRadians(60.0f), 1.0f, 0.1f, 50.0f);
            view.clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
            view.post.bloom = 0.0f;
            view.post.ambientOcclusion = 0.0f;
            view.post.antialiasing = PostProcess3D::Antialiasing::None;
            view.post.tonemap = PostProcess3D::Tonemap::None;
            const auto draw = [&](bool additive, Vec3 at) {
                r.beginFrame(view);
                ParticleBatch3D batch;
                batch.additive = additive;
                batch.particles.push_back(dot(at, 1.0f, {0.0f, 1.0f, 0.0f, 1.0f}));
                // A streak, off to the side.
                batch.particles.push_back(
                    {{1.5f, 0.0f, 0.0f}, 0.2f, {0.0f, 1.0f, 0.0f, 1.0f}, {0.0f, 2.0f, 0.0f}});
                r.drawParticles(std::move(batch));
                r.endFrame();
                r.render();
                return *r.readPixels();
            };
            const auto green = [](const ImageData& image, int x, int y) {
                return image
                    .rgba[(static_cast<std::size_t>(y) * 64u + static_cast<std::size_t>(x)) * 4u +
                          1u];
            };
            const ImageData alpha = draw(false, {});
            CHECK(green(alpha, 32, 32) > 200);
            CHECK(green(alpha, 4, 4) < 10);
            // The streak at x = 1.5 is tall (2 m) and thin: lit at its middle and
            // 0.6 m up, dark beside it.
            const Vec4 mid = view.projection * view.view * Vec4{1.5f, 0.6f, 0.0f, 1.0f};
            const int sx = static_cast<int>((mid.x / mid.w * 0.5f + 0.5f) * 64.0f);
            const int sy = static_cast<int>((0.5f - mid.y / mid.w * 0.5f) * 64.0f);
            CHECK(green(alpha, sx, sy) > 150);
            CHECK(green(alpha, sx, 32 - (sy - 32) * 3 / 2 + 20) < 200);
            const ImageData added = draw(true, {});
            CHECK(green(added, 32, 32) > 200);
            // Behind the camera: nothing.
            const ImageData behind = draw(false, {0.0f, 0.0f, 10.0f});
            CHECK(green(behind, 32, 32) < 10);
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}

TEST_CASE("games run emitters from scene files and expose particles to Lua") {
    test::TempDir dir("particles-game");
    dir.write("game.json", R"({"startScene": "scenes/main.json", "graphics": "3d"})");
    dir.write("fx/fountain.particles.json",
              R"({"rate": 60, "lifetime": 1, "speed": 2, "shape": {"type": "cone", "angle": 15}})");
    dir.write("fx/boom.particles.json", R"({"bursts": [{"count": 25}], "lifetime": 0.5})");
    dir.write("scenes/main.json", R"({"entities": [
      {"name": "camera", "Transform3D": {"position": {"x": 0, "y": 2, "z": 8}}, "Camera3D": {}},
      {"name": "fountain", "Transform3D": {}, "ParticleEmitter": {"effect": "fx/fountain.particles.json"}},
      {"name": "driver", "Transform3D": {}, "Script": {"path": "scripts/driver.lua"}}
    ]})");
    dir.write("scripts/driver.lua", R"(
local Driver = {}
function Driver:update(dt)
    self.frames = (self.frames or 0) + 1
    if self.frames == 3 then
        _G.spawned = particles.spawn("fx/boom.particles.json", {x = 0, y = 1, z = 0}, {x = 1, y = 0, z = 0})
        _G.afterSpawn = particles.count()
        local fountain = world.find("fountain")
        particles.stop(fountain)
        particles.burst(fountain, 5)
        _G.fountainCount = particles.count(fountain)
    end
end
return Driver
)");
    std::string error;
    auto settings = GameSettings::load(dir.path(), &error);
    REQUIRE_MESSAGE(settings.has_value(), error);
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 10;
    Game game(config, *settings);
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
    CHECK(game.scripts().run("assert(_G.spawned == true)"));
    CHECK(game.scripts().run("assert(_G.afterSpawn >= 25)"));
    CHECK(game.scripts().run("assert(_G.fountainCount >= 5)"));
    CHECK(game.world().get<ParticleEmitter>(game.world().findByName("fountain"))->playing == false);
}
