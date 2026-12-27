// Particles simulated on the GPU: which effects go there, what the renderer is
// told, and that compute shaders do what the CPU simulation does.
#include "TestUtil.hpp"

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
#include <functional>
#include <limits>
#include <string>
#include <vector>

#ifdef _WIN32
#include "render/ShaderCompilerD3D.hpp"
#include "render/ShaderSource.hpp"
namespace {
#include "render/shaders/generated/particle_build_comp.inl"
#include "render/shaders/generated/particle_keys_comp.inl"
#include "render/shaders/generated/particle_sort_comp.inl"
#include "render/shaders/generated/particle_spawn_comp.inl"
#include "render/shaders/generated/particle_step_comp.inl"
} // namespace
#endif

using namespace splitter;

namespace {

constexpr float kStep = 1.0f / 60.0f;

View3D viewFrom(Vec3 eye, Vec3 target = {}) {
    View3D view;
    view.eye = eye;
    view.view = Mat4::lookAt(eye, target);
    view.projection = Mat4::perspective(degreesToRadians(60.0f), 1.0f, 0.1f, 100.0f);
    view.clearColor = {0.0f, 0.0f, 0.0f, 1.0f};
    view.post.bloom = 0.0f;
    view.post.ambientOcclusion = 0.0f;
    view.post.antialiasing = PostProcess3D::Antialiasing::None;
    view.post.tonemap = PostProcess3D::Tonemap::None;
    return view;
}

/// One emitter, stepped and drawn frame by frame.
struct Stage {
    Stage(const std::string& name, const std::string& effect, Renderer3D& output,
          std::optional<bool> gpu = std::nullopt)
        : dir(name), assets(dir.path()), renderer(output), renderAssets(output, assets),
          particles(assets) {
        registerParticleComponents(world.registry());
        dir.write("effect.json", effect);
        entity = world.create();
        world.add(entity, Transform3D{});
        ParticleEmitter emitter;
        emitter.effect = "effect.json";
        world.add(entity, emitter);
        particles.setGpuSupport(
            [this, gpu](bool) { return gpu ? *gpu : renderer.simulatesParticles(); });
    }
    ~Stage() { particles.releaseTextures(); }

    std::vector<Entity> step(float dt = kStep) { return particles.step(world, dt); }

    void draw() {
        renderer.beginFrame(view);
        if (scene) {
            scene(renderer);
        }
        particles.draw3D(renderer, renderAssets);
        renderer.endFrame();
        renderer.render();
    }
    void run(int frames) {
        for (int i = 0; i < frames; ++i) {
            step();
            draw();
        }
    }
    const ParticleSimulation* simulation() const {
        const auto& batches = renderer.frame().particles;
        return batches.size() == 1 && batches[0].simulation ? &*batches[0].simulation : nullptr;
    }
    /// The particles as last drawn, copied back from the GPU.
    std::vector<ParticleInstance> drawn() const {
        const ParticleSimulation* s = simulation();
        REQUIRE(s != nullptr);
        return renderer.readParticles(*s->storage);
    }

    test::TempDir dir;
    AssetManager assets;
    Renderer3D& renderer;
    RenderAssets3D renderAssets;
    ParticleSystem particles;
    World world;
    Entity entity;
    View3D view = viewFrom({0.0f, 2.0f, 12.0f});
    std::function<void(Renderer3D&)> scene;
};

/// `effect` with "simulation" set.
std::string on(const char* where, std::string effect) {
    return "{\"simulation\": \"" + std::string(where) + "\", " + effect.substr(1);
}

/// Runs `test` with a small GPU renderer, or reports that there is none.
void withGpu(const std::function<void(Renderer3D&)>& test) {
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    if (!SDL_Init(SDL_INIT_VIDEO)) {
        MESSAGE("skipped: no video subsystem");
        SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
        return;
    }
    {
        Renderer3D renderer;
        if (!renderer.initOffscreen(128, 128)) {
            MESSAGE("skipped: no GPU device");
        } else {
            REQUIRE(renderer.simulatesParticles());
            test(renderer);
        }
    }
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    SDL_ResetHint(SDL_HINT_VIDEO_DRIVER);
}

struct Spread {
    Vec3 mean;
    Vec3 deviation;
};

Spread spreadOf(const std::vector<ParticleInstance>& list) {
    Spread s;
    const auto n = static_cast<float>(list.size());
    for (const ParticleInstance& p : list) {
        s.mean = s.mean + p.position / n;
    }
    Vec3 v;
    for (const ParticleInstance& p : list) {
        const Vec3 d = p.position - s.mean;
        v = v + Vec3{d.x * d.x, d.y * d.y, d.z * d.z} / n;
    }
    s.deviation = {std::sqrt(v.x), std::sqrt(v.y), std::sqrt(v.z)};
    return s;
}

bool near(Vec3 a, Vec3 b, float tolerance) {
    return std::abs(a.x - b.x) <= tolerance && std::abs(a.y - b.y) <= tolerance &&
           std::abs(a.z - b.z) <= tolerance;
}

} // namespace

TEST_CASE("large effects go to the GPU, and to a thinner version on the CPU without one") {
    std::string error;
    const auto parsed = parseParticleEffect(
        R"({"simulation": "gpu", "maxParticles": 1e9, "fallbackParticles": 200})", &error);
    REQUIRE_MESSAGE(parsed.has_value(), error);
    CHECK(parsed->simulation == ParticleEffect::Simulation::Gpu);
    CHECK(parsed->maxParticles == ParticleEffect::kMaxGpuParticles);
    CHECK(parsed->fallbackParticles == 200);
    CHECK_FALSE(parseParticleEffect(R"({"simulation": "fpga"})", &error).has_value());
    CHECK(error.find("simulation") != std::string::npos);

    const auto usesGpu = [](const std::string& effect, bool available) {
        Renderer3D headless;
        Stage stage("gpu-choice", effect, headless, available);
        stage.step();
        stage.draw();
        REQUIRE(headless.frame().particles.size() == 1);
        return stage.simulation() != nullptr;
    };
    const std::string small = R"("rate": 600, "maxParticles": 1000})";
    const std::string large = R"("rate": 600, "maxParticles": 20000})";
    const std::string world =
        R"("rate": 600, "maxParticles": 20000, "collision": {"mode": "world"}})";
    CHECK_FALSE(usesGpu("{" + small, true));
    CHECK(usesGpu("{" + large, true));
    CHECK_FALSE(usesGpu("{" + large, false));
    CHECK_FALSE(usesGpu("{" + world, true)); // it would hit other things there
    CHECK(usesGpu(on("gpu", "{" + world), true));
    CHECK(usesGpu(on("gpu", "{" + small), true));
    CHECK_FALSE(usesGpu(on("cpu", "{" + large), true));

    // Without a GPU: the rate drops so that about `fallbackParticles` live at once.
    const std::string rain =
        R"("rate": 20000, "lifetime": 1, "maxParticles": 50000, "fallbackParticles": 500})";
    Renderer3D headless;
    Stage thin("gpu-fallback", on("gpu", "{" + rain), headless, false);
    Stage full("gpu-no-fallback", on("cpu", "{" + rain), headless, false);
    for (int i = 0; i < 90; ++i) {
        thin.step();
        full.step();
    }
    CHECK(thin.particles.count(thin.entity) == doctest::Approx(500).epsilon(0.05));
    CHECK(full.particles.count(full.entity) == doctest::Approx(20000).epsilon(0.05));

    // With a slow one: a share of them all, and no room for more.
    Stage slow("gpu-share", on("gpu", "{" + rain), headless, true);
    slow.particles.setGpuShare(0.25f);
    for (int i = 0; i < 90; ++i) {
        slow.step();
    }
    slow.draw();
    CHECK(slow.particles.count(slow.entity) == doctest::Approx(5000).epsilon(0.05));
    REQUIRE(slow.simulation() != nullptr);
    CHECK(slow.simulation()->storage->capacity() == 12500);
}

TEST_CASE("the renderer is told what is born and how much time passes on the GPU") {
    Renderer3D headless;
    Stage stage("gpu-steps", on("gpu", R"({"rate": 0, "maxParticles": 100, "lifetime": [0.5, 1],
        "bursts": [{"count": 60}], "loop": false, "duration": 0.1, "inheritVelocity": 0.5})"),
                headless, true);
    stage.world.get<ParticleEmitter>(stage.entity)->destroyWhenDone = true;
    stage.step();
    stage.step();
    stage.draw();
    const ParticleSimulation* s = stage.simulation();
    REQUIRE(s != nullptr);
    REQUIRE(s->steps.size() == 2);
    CHECK(s->steps[0].index == 1);
    CHECK(s->steps[0].spawn == 60);
    CHECK(s->steps[0].bound == 60);
    CHECK(s->steps[0].dt == doctest::Approx(kStep));
    CHECK(s->steps[1].spawn == 0);
    CHECK(s->steps[1].index == 2);
    CHECK(headless.stats().particles == 60);

    // Never more than fit; what a script adds arrives with the next frame.
    stage.world.get<Transform3D>(stage.entity)->position = {6.0f, 0.0f, 0.0f};
    stage.step();
    stage.particles.burst(stage.world, stage.entity, 1000);
    CHECK(stage.particles.count(stage.entity) == 100);
    stage.draw();
    s = stage.simulation();
    REQUIRE(s != nullptr);
    REQUIRE(s->steps.size() == 2);
    CHECK(s->steps[1].spawn == 40);
    CHECK(s->steps[1].firstSerial == 60);
    CHECK(s->steps[1].dt == 0.0f);
    CHECK(s->steps[1].velocity.x == doctest::Approx(6.0f / kStep * 0.5f));

    // Nothing drawn for a while: fewer, longer steps that still add up.
    std::vector<Entity> done;
    for (int i = 0; i < 40; ++i) {
        done = stage.step();
    }
    CHECK(done.empty());
    const std::size_t left = stage.particles.count(stage.entity);
    CHECK(left > 20); // lifetimes are spread over 0.5 to 1 s, and it is at 0.7 s
    CHECK(left < 80);
    stage.draw();
    s = stage.simulation();
    REQUIRE(s != nullptr);
    CHECK(s->steps.size() < 40);
    float total = 0.0f;
    for (std::size_t i = 0; i < s->steps.size(); ++i) {
        total += s->steps[i].dt;
        CHECK((i == 0 || s->steps[i].index > s->steps[i - 1].index));
    }
    CHECK(total == doctest::Approx(40.0f * kStep));

    // The one-shot ends once nothing can be alive.
    for (int i = 0; i < 30 && done.empty(); ++i) {
        done = stage.step();
        stage.draw();
    }
    CHECK(stage.particles.count() == 0);
    REQUIRE(done.size() == 1);
    CHECK(done[0] == stage.entity);

    // Clearing starts over with fresh storage.
    stage.particles.burst(stage.world, stage.entity, 5);
    stage.draw();
    const std::uint64_t before = stage.simulation()->storage->id();
    stage.particles.clear(stage.entity);
    CHECK(stage.particles.count(stage.entity) == 0);
    stage.particles.burst(stage.world, stage.entity, 5);
    stage.draw();
    CHECK(stage.simulation()->storage->id() != before);
}

TEST_CASE("GPU particles move and look as they do on the CPU (skipped without a GPU)") {
    withGpu([](Renderer3D& renderer) {
        // No randomness: every particle must match.
        const std::string exact[] = {
            R"({"bursts": [{"count": 3}], "lifetime": 2, "speed": 3, "size": 0.4,
                "shape": {"type": "line"}, "gravity": {"x": 1, "y": -4, "z": 0.5}, "drag": 0.7,
                "rotation": 30, "spin": 90, "speedOverLife": [1, {"t": 0.4, "value": 0.5}, 2],
                "sizeOverLife": [1, 3, 0.5], "color": ["#ff0000", "#00ff0080", "#0000ff00"],
                "tint": {"r": 0.5, "g": 1, "b": 1, "a": 1}, "columns": 4, "rows": 2})",
            R"({"bursts": [{"count": 2}], "lifetime": 2, "speed": -4, "align": "velocity",
                "stretch": 0.2, "shape": {"type": "cone", "angle": 0}, "localSpace": true})",
            // Falls onto a plane and bounces.
            R"({"bursts": [{"count": 2}], "lifetime": 3, "speed": 1, "shape": {"type": "line"},
                "gravity": {"x": 2, "y": -9.8, "z": 0}, "columns": 8, "frameRate": 10,
                "collision": {"mode": "plane", "height": -0.5, "bounce": 0.6, "friction": 0.3}})",
        };
        for (const std::string& effect : exact) {
            CAPTURE(effect);
            Stage gpu("gpu-exact", on("gpu", effect), renderer);
            Stage cpu("cpu-exact", on("cpu", effect), renderer);
            Transform3D at;
            at.position = {1.0f, 2.0f, -3.0f};
            at.rotation = Quat::axisAngle({0.0f, 0.0f, 1.0f}, 0.4f);
            at.scale = {2.0f, 2.0f, 2.0f};
            *gpu.world.get<Transform3D>(gpu.entity) = at;
            *cpu.world.get<Transform3D>(cpu.entity) = at;
            for (int i = 0; i < 50; ++i) {
                cpu.step();
            }
            const auto want = cpu.particles.instances(cpu.entity);
            // Some frames bring several steps.
            for (int i = 0; i < 10; ++i) {
                gpu.step();
                gpu.draw();
                gpu.step();
                gpu.step();
                gpu.step();
                gpu.step();
                gpu.draw();
            }
            const auto got = gpu.drawn();
            REQUIRE(gpu.simulation() != nullptr);
            REQUIRE(got.size() == want.size());
            for (const ParticleInstance& p : got) {
                CHECK(near(p.position, want[0].position, 2e-3f));
                CHECK(near(p.stretch, want[0].stretch, 2e-3f));
                CHECK(p.size == doctest::Approx(want[0].size).epsilon(1e-3));
                CHECK(p.rotation == doctest::Approx(want[0].rotation).epsilon(1e-3));
                CHECK(p.color.r == doctest::Approx(want[0].color.r).epsilon(2e-3));
                CHECK(p.color.g == doctest::Approx(want[0].color.g).epsilon(2e-3));
                CHECK(p.color.a == doctest::Approx(want[0].color.a).epsilon(2e-3));
                CHECK(p.frame.x == doctest::Approx(want[0].frame.x));
                CHECK(p.frame.y == doctest::Approx(want[0].frame.y));
                CHECK(p.frame.z == doctest::Approx(want[0].frame.z));
            }
        }
    });
}

TEST_CASE("GPU emitters have the same shapes as on the CPU (skipped without a GPU)") {
    withGpu([](Renderer3D& renderer) {
        const char* shapes[] = {
            R"({"type": "point"})",
            R"({"type": "sphere", "radius": 2})",
            R"({"type": "sphere", "radius": 2, "surface": true})",
            R"({"type": "hemisphere", "radius": 2})",
            R"({"type": "cone", "radius": 1, "angle": 40})",
            R"({"type": "box", "size": {"x": 6, "y": 2, "z": 4}})",
            R"({"type": "box", "size": {"x": 6, "y": 2, "z": 4}, "surface": true})",
            R"({"type": "circle", "radius": 3})",
            R"({"type": "line", "radius": 3})",
        };
        for (const char* shape : shapes) {
            CAPTURE(shape);
            const std::string effect =
                std::string(R"({"bursts": [{"count": 8000}], "maxParticles": 8000,
                "lifetime": 5, "speed": [1, 3], "randomDirection": 0.2, "size": [0.1, 0.3],
                "blend": "additive", "shape": )") +
                shape + "}";
            Stage gpu("gpu-shape", on("gpu", effect), renderer);
            Stage cpu("cpu-shape", on("cpu", effect), renderer);
            gpu.step(0.5f);
            cpu.step(0.5f);
            gpu.draw();
            const auto got = gpu.drawn();
            const auto want = cpu.particles.instances(cpu.entity);
            REQUIRE(got.size() == 8000);
            REQUIRE(want.size() == 8000);
            const Spread a = spreadOf(got);
            const Spread b = spreadOf(want);
            CHECK(near(a.mean, b.mean, 0.08f));
            CHECK(near(a.deviation, b.deviation, 0.08f));
            const auto [small, large] =
                std::minmax_element(got.begin(), got.end(),
                                    [](const auto& p, const auto& q) { return p.size < q.size; });
            CHECK(small->size == doctest::Approx(0.1f).epsilon(0.02));
            CHECK(large->size == doctest::Approx(0.3f).epsilon(0.02));
        }
    });
}

TEST_CASE("GPU particles are packed, sorted, and die on time (skipped without a GPU)") {
    withGpu([](Renderer3D& renderer) {
        // Blended particles are drawn far to near, whatever their number.
        for (const int count : {1, 500, 513, 5000}) {
            CAPTURE(count);
            Stage stage(
                "gpu-sort",
                on("gpu",
                   R"({"bursts": [{"count": )" + std::to_string(count) +
                       R"(}], "color": ["#ff0000", "#0000ff"], "maxParticles": 6000, "lifetime": 5, "speed": [1, 4],
                "shape": {"type": "sphere", "radius": 3}})"),
                renderer);
            stage.run(3);
            const auto list = stage.drawn();
            REQUIRE(list.size() == static_cast<std::size_t>(count));
            float last = std::numeric_limits<float>::infinity();
            float sum = 0.0f;
            bool sorted = true;
            for (const ParticleInstance& p : list) {
                const float d = lengthSquared(p.position - stage.view.eye);
                sorted = sorted && d <= last * 1.00001f;
                last = d;
                sum += p.position.x * 31.0f + p.position.y;
            }
            CHECK(sorted);
            // The same frame again changes nothing, and neither does a pause.
            renderer.render();
            stage.step(0.0f);
            stage.draw();
            const auto again = stage.drawn();
            float sumAgain = 0.0f;
            for (const ParticleInstance& p : again) {
                sumAgain += p.position.x * 31.0f + p.position.y;
            }
            CHECK(again.size() == list.size());
            CHECK(sumAgain == doctest::Approx(sum).epsilon(1e-3));
        }

        // A steady stream: the estimate follows what is really there, and stops at the limit.
        Stage steady("gpu-steady", on("gpu", R"({"rate": 3000, "maxParticles": 6000,
            "lifetime": [0.2, 0.8], "blend": "additive"})"),
                     renderer);
        steady.run(90);
        const auto alive = static_cast<double>(steady.drawn().size());
        CHECK(alive == doctest::Approx(1500).epsilon(0.1));
        CHECK(static_cast<double>(steady.particles.count(steady.entity)) ==
              doctest::Approx(alive).epsilon(0.08));
        steady.particles.burst(steady.world, steady.entity, 100000);
        steady.draw();
        CHECK(steady.drawn().size() <= 6000);
        CHECK(steady.drawn().size() > 5500);
        // Stopped: everything dies.
        steady.world.get<ParticleEmitter>(steady.entity)->playing = false;
        steady.run(52);
        CHECK(steady.simulation() == nullptr); // nothing left to draw
        CHECK(steady.particles.count(steady.entity) == 0);

        // Changing the file keeps the particles and applies the new rules.
        Stage edited("gpu-reload", on("gpu", R"({"bursts": [{"count": 50}], "lifetime": 9,
            "duration": 9, "size": 1})"),
                     renderer);
        edited.run(2);
        edited.dir.write("effect.json", on("gpu", R"({"bursts": [{"count": 50}], "lifetime": 9,
            "duration": 9, "size": 1, "sizeOverLife": 3})"));
        edited.dir.touchLater("effect.json");
        edited.assets.pollChanges();
        edited.run(2);
        const auto kept = edited.drawn();
        REQUIRE(kept.size() == 50);
        CHECK(kept[0].size == doctest::Approx(3.0f));
    });
}

TEST_CASE("GPU particles collide with what the camera sees (skipped without a GPU)") {
    withGpu([](Renderer3D& renderer) {
        const Mesh floor = renderer.createMesh(primitives::box({10.0f, 1.0f, 10.0f}));
        const auto drawFloor = [&floor](Renderer3D& r) {
            r.draw(floor, Mat4::translation({0.0f, -0.5f, 0.0f})); // its top is at y = 0
        };
        const auto fall = [&](const char* collision, Vec3 eye, int frames) {
            const std::string effect =
                std::string(R"({"bursts": [{"count": 400}], "loop": false, "duration": 9,
                "lifetime": 9, "speed": 0, "shape": {"type": "box", "size": {"x": 4, "y": 1,
                "z": 4}}, "gravity": {"x": 0, "y": -9.8, "z": 0}, "collision": )") +
                collision + "}";
            Stage stage("gpu-depth", on("gpu", effect), renderer);
            stage.world.get<Transform3D>(stage.entity)->position = {0.0f, 2.0f, 0.0f};
            stage.view = viewFrom(eye);
            stage.scene = drawFloor;
            stage.draw(); // so there is a frame to collide with
            stage.run(frames);
            return stage.drawn();
        };
        // They land on the floor and stay there, from above and from the side.
        for (const Vec3 eye : {Vec3{0.0f, 9.0f, 0.1f}, Vec3{0.0f, 4.0f, 9.0f}}) {
            CAPTURE(eye.y);
            const auto landed = fall(R"({"mode": "world", "bounce": 0, "friction": 1})", eye, 90);
            REQUIRE(landed.size() == 400);
            const auto resting =
                std::count_if(landed.begin(), landed.end(), [](const ParticleInstance& p) {
                    return std::abs(p.position.y) < 0.1f;
                });
            CHECK(resting >= 396);
        }
        // They bounce back up.
        const auto bounced =
            fall(R"({"mode": "world", "bounce": 0.8, "friction": 0})", {0.0f, 5.0f, 9.0f}, 50);
        CHECK(spreadOf(bounced).mean.y > 0.3f);
        // Or end there.
        CHECK(fall(R"({"mode": "world", "die": true})", {0.0f, 4.0f, 9.0f}, 90).size() <= 4);
        // Out of sight there is nothing to hit.
        const auto unseen = fall(R"({"mode": "world", "die": true})", {0.0f, 50.0f, 300.0f}, 60);
        CHECK(unseen.size() == 400);
    });
}

TEST_CASE("GPU particles show up on the screen (skipped without a GPU)") {
    withGpu([](Renderer3D& renderer) {
        const auto brightness = [&](const char* blend) {
            Stage stage("gpu-pixels",
                        on("gpu", std::string(R"({"bursts": [{"count": 200}], "lifetime": 5,
                "speed": 0, "size": 1, "color": "#00ff00", "blend": ")") +
                                      blend + "\"}"),
                        renderer);
            stage.view = viewFrom({0.0f, 0.0f, 5.0f});
            stage.run(2);
            const ImageData image = *renderer.readPixels();
            const auto green = [&](std::size_t x, std::size_t y) {
                return static_cast<int>(image.rgba[(y * 128 + x) * 4 + 1]);
            };
            CHECK(green(4, 4) < 10);
            return green(64, 64);
        };
        CHECK(brightness("alpha") > 200);
        CHECK(brightness("additive") > 200);
    });
}

TEST_CASE("2D games can ask for GPU particles") {
    // Headless, so this one falls back to the CPU.
    test::TempDir dir("gpu-particles-2d");
    dir.write("game.json", R"({"startScene": "main.json", "gpu": true})");
    dir.write("fx.json", R"({"simulation": "gpu", "bursts": [{"count": 40}], "lifetime": 5})");
    dir.write("main.json", R"({"entities": [{"name": "camera", "Transform2D": {}, "Camera2D": {}},
        {"name": "fx", "Transform2D": {}, "ParticleEmitter": {"effect": "fx.json"}}]})");
    std::string error;
    const auto settings = GameSettings::load(dir.path(), &error);
    REQUIRE_MESSAGE(settings.has_value(), error);
    CHECK(settings->useGpu);
    CHECK_FALSE(settings->use3D);
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 5;
    Game game(config, *settings);
    CHECK(game.run() == 0);
    CHECK(game.particles().count() == 0); // the scene is gone after shutdown

    // What Renderer2D is given.
    test::TempDir files("gpu-particles-2d-batch");
    files.write("fx.json", R"({"simulation": "gpu", "bursts": [{"count": 40}], "lifetime": 5})");
    AssetManager assets(files.path());
    World world;
    registerParticleComponents(world.registry());
    const Entity e = world.create();
    world.add(e, Transform2D{});
    ParticleEmitter emitter;
    emitter.effect = "fx.json";
    emitter.layer = 7;
    world.add(e, emitter);
    ParticleSystem particles(assets);
    particles.setGpuSupport([](bool twoD) { return twoD; });
    particles.step(world, kStep);
    Renderer2D renderer;
    AssetCache<Texture> textures(
        assets, [](const std::string&) -> std::optional<Texture> { return std::nullopt; });
    renderer.beginFrame(CameraView{});
    particles.draw2D(renderer, textures);
    renderer.endFrame();
    REQUIRE(renderer.commands().size() == 1);
    CHECK(renderer.commands()[0].particles == 0);
    CHECK(renderer.commands()[0].layer == 7);
    CHECK(particles.count(e) == 40);
    particles.releaseTextures();
}

#ifdef _WIN32
TEST_CASE("Windows compiles the particle shaders for Direct3D 12") {
    // Needs no GPU, so it runs where the tests above are skipped.
    for (const detail::ShaderSource& source :
         {SPLITTER_SHADER(kParticleSpawnComp), SPLITTER_SHADER(kParticleStepComp),
          SPLITTER_SHADER(kParticleKeysComp), SPLITTER_SHADER(kParticleSortComp),
          SPLITTER_SHADER(kParticleBuildComp)}) {
        CHECK(detail::compileHlslToDxbc(
                  {reinterpret_cast<const char*>(source.hlsl), source.hlslSize}, "cs_5_1")
                  .has_value());
    }
}
#endif
