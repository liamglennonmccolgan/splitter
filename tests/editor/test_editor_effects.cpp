// Particle effects in the editor: files with undo, the preview, and the panel's
// curves with the mouse.
#include "editor/EditorTestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/render/Particles.hpp>

#include <doctest/doctest.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <fstream>
#include <sstream>

using namespace splitter;

namespace {

constexpr const char* kFire = "effects/fire.particles.json";
constexpr const char* kFireText = "{\n  \"rate\": 50, // embers\n  \"lifetime\": [1, 2]\n}\n";

struct Fixture {
    test::TempDir dir;
    std::optional<GameSettings> settings;
    explicit Fixture(const std::string& name, bool use3D = true) : dir("editor-effect-" + name) {
        dir.write("game.json", use3D ? R"({"startScene": "scenes/main.json", "graphics": "3d"})"
                                     : R"({"startScene": "scenes/main.json", "graphics": "2d"})");
        dir.write("scenes/main.json", use3D ? R"({"entities": [
            {"name": "camera", "Transform3D": {"position": {"x": 0, "y": 5, "z": 10}}, "Camera3D": {}},
            {"name": "fire", "Transform3D": {}, "ParticleEmitter": {"effect": "effects/fire.particles.json"}}]})"
                                            : R"({"entities": [
            {"name": "camera", "Transform2D": {}, "Camera2D": {}},
            {"name": "fire", "Transform2D": {}, "ParticleEmitter": {"effect": "effects/fire.particles.json"}}]})");
        dir.write(kFire, kFireText);
        settings = GameSettings::load(dir.path());
        REQUIRE(settings.has_value());
    }
    [[nodiscard]] std::string read(const std::string& path) const {
        std::ifstream in(dir.path() + "/" + path, std::ios::binary);
        std::stringstream text;
        text << in.rdbuf();
        return text.str();
    }
    void run(std::map<int, test::FrameScript::Step> steps, int frames = 12,
             EditorOptions options = {}) {
        Game game(test::headlessConfig(*settings, frames), *settings);
        test::runWithEditor(game, std::move(steps), std::move(options));
    }
};

void setRate(EditorState& ed, float rate) {
    CHECK(ed.editEffect(kFire, [&](ParticleEffect& e) { e.rate = rate; }));
    ed.commit();
}

} // namespace

TEST_CASE("effects changed in the editor are undone and saved with the scene") {
    Fixture f("undo");
    bool checked = false;
    f.run({{3, [&](Game& g, EditorState& ed) {
                const Entity fire = g.world().findByName("fire");
                g.world().get<Transform3D>(fire)->position.x = 1.0f;
                ed.commit();
                setRate(ed, 80.0f);
                setRate(ed, 90.0f);
                CHECK(ed.dirty());
                CHECK(ed.effectDirty(kFire));
                CHECK(f.read(kFire) == kFireText);

                // Undoing an effect does not load the scene again, which would wipe particles.
                g.particles().burst(g.world(), fire, 20);
                CHECK(ed.undo());
                CHECK(g.particles().count(fire) >= 20);
                CHECK(ed.effect(kFire)->rate == 80.0f);
                CHECK(ed.undo());
                CHECK(ed.effect(kFire)->rate == 50.0f);
                CHECK_FALSE(ed.effectDirty(kFire));
                CHECK(ed.undo()); // to before the effect was touched at all
                CHECK_FALSE(ed.canUndo());
                CHECK_FALSE(ed.dirty());
                CHECK(ed.redo());
                CHECK(ed.redo());
                CHECK(ed.effect(kFire)->rate == 80.0f);
                CHECK(ed.redo());

                std::string error;
                REQUIRE_MESSAGE(ed.save(&error), error);
                CHECK_FALSE(ed.dirty());
                CHECK(f.read(kFire) == "{\"rate\": 90, \"lifetime\": [1, 2]}\n");
                ed.commit();
                CHECK_FALSE(ed.dirty());

                // Undoing past the save, and committing, adds no steps of its own.
                CHECK(ed.undo());
                ed.commit();
                CHECK(ed.canRedo());
                CHECK(ed.dirty());
                CHECK(ed.redo());
                CHECK_FALSE(ed.dirty());

                // Opening a scene drops what was not saved.
                setRate(ed, 7.0f);
                CHECK_FALSE(ed.open("scenes/none.json"));
                CHECK(ed.effect(kFire)->rate == 7.0f);
                g.assets().pollChanges();
                CHECK(ed.effect(kFire)->rate == 7.0f);
                CHECK(ed.open("scenes/main.json"));
                CHECK(ed.effect(kFire)->rate == 90.0f);
                CHECK_FALSE(ed.dirty());
                CHECK_FALSE(ed.editEffect("effects/none.particles.json", [](ParticleEffect&) {}));
                checked = true;
            }}});
    CHECK(checked);
}

TEST_CASE("changing an effect back by hand leaves its file as it was") {
    Fixture f("back");
    bool checked = false;
    f.run({{3, [&](Game&, EditorState& ed) {
                setRate(ed, 80.0f);
                setRate(ed, 50.0f);
                CHECK_FALSE(ed.dirty());
                CHECK(ed.save());
                CHECK(f.read(kFire) == kFireText);
                checked = true;
            }}});
    CHECK(checked);
}

TEST_CASE("effects changed in play mode stay changed after Stop, as one undo step") {
    Fixture f("play");
    bool checked = false;
    f.run({{3,
            [&](Game& g, EditorState& ed) {
                ed.play();
                g.world().get<Transform3D>(g.world().findByName("fire"))->position.x = 5.0f;
                setRate(ed, 60.0f);
                setRate(ed, 70.0f);
                CHECK_FALSE(ed.canUndo());
            }},
           {6, [&](Game& g, EditorState& ed) {
                ed.stop();
                CHECK(ed.effect(kFire)->rate == 70.0f);
                CHECK(g.world().get<Transform3D>(g.world().findByName("fire"))->position.x == 0.0f);
                CHECK(ed.dirty());
                CHECK(ed.undo());
                CHECK(ed.effect(kFire)->rate == 50.0f);
                CHECK_FALSE(ed.canUndo());
                ed.play();
                setRate(ed, 65.0f);
                CHECK(ed.saveEffects()); // the scene cannot be saved now, effects can
                CHECK(f.read(kFire).find("65") != std::string::npos);
                ed.stop();
                CHECK_FALSE(ed.dirty());
                checked = true;
            }}});
    CHECK(checked);
}

TEST_CASE("another program's change to an edited effect becomes an undo step") {
    Fixture f("outside");
    bool checked = false;
    f.run({{3, [&](Game& g, EditorState& ed) {
                setRate(ed, 80.0f);
                f.dir.write(kFire, R"({"rate": 5, "lifetime": 3, "drag": 0.5})");
                std::filesystem::last_write_time(f.dir.path() + "/" + kFire,
                                                 std::filesystem::file_time_type::clock::now() +
                                                     std::chrono::seconds(5));
                g.assets().pollChanges();
                CHECK(ed.effect(kFire)->rate == 5.0f);
                CHECK(ed.effect(kFire)->drag == 0.5f);
                CHECK_FALSE(ed.dirty());
                CHECK(ed.undo());
                CHECK(ed.effect(kFire)->rate == 80.0f);
                CHECK(ed.dirty());
                checked = true;
            }}});
    CHECK(checked);
}

TEST_CASE("the editor makes effect files and emitters") {
    Fixture f("create");
    bool checked = false;
    f.run({{3, [&](Game& g, EditorState& ed) {
                REQUIRE(particleEffectPresets().size() == 9); // all of them parse
                std::string error;
                const ParticleEffect& smoke = particleEffectPresets()[2].effect;
                CHECK_FALSE(ed.createEffect(kFire, smoke, &error));
                CHECK(error.find("already") != std::string::npos);
                CHECK_FALSE(ed.createEffect("effects/smoke.json", smoke, &error));
                const std::string path = "effects/new/smoke.particles.json";
                REQUIRE_MESSAGE(ed.createEffect(path, smoke, &error), error);
                REQUIRE(ed.effect(path));
                CHECK(writeParticleEffect(*ed.effect(path)) == writeParticleEffect(smoke));

                const Entity e = ed.createEmitter(path, {1.0f, 2.0f, 3.0f});
                CHECK(g.world().nameOf(e) == "smoke");
                CHECK(g.world().get<ParticleEmitter>(e)->effect == path);
                CHECK(ed.selected() == e);
                CHECK(ed.undo()); // in one step
                CHECK_FALSE(ed.canUndo());
                checked = true;
            }}});
    CHECK(checked);
}

TEST_CASE("the effect panel plays a copy of an effect the scene does not have") {
    for (const bool use3D : {true, false}) {
        CAPTURE(use3D);
        Fixture f(use3D ? "copy3d" : "copy2d", use3D);
        f.dir.write(
            "effects/pop.particles.json",
            R"({"loop": false, "duration": 0.02, "bursts": [{"count": 8}], "lifetime": 0.03})");
        EditorOptions options;
        options.effect = "effects/pop.particles.json";
        std::size_t most = 0;
        int starts = 0;
        std::size_t last = 0;
        std::map<int, test::FrameScript::Step> steps;
        for (int frame = 2; frame < 40; ++frame) {
            steps[frame] = [&, frame](Game& g, EditorState& ed) {
                if (frame == 3) {
                    const ImGuiWindow* panel = ImGui::FindWindowByName("Effect");
                    REQUIRE(panel != nullptr);
                    CHECK(panel->Active);
                }
                const std::size_t now = g.particles().previewCount();
                most = std::max(most, now);
                starts += now > last ? 1 : 0;
                last = now;
                if (frame == 36) {
                    CHECK_FALSE(ed.dirty()); // the copy is not in the scene
                    CHECK(g.particles().preview()->twoD == !use3D);
                    ed.play(); // and not in the game
                } else if (frame == 39) {
                    CHECK_FALSE(g.particles().preview().has_value());
                }
            };
        }
        f.run(std::move(steps), 42, options);
        CHECK(most == 8);
        CHECK(starts > 1); // a one-shot goes again
    }
}

TEST_CASE("particles bounce off the scene's colliders while it is being edited") {
    Fixture f("collide");
    f.dir.write(kFire, R"({"rate": 200, "lifetime": 5, "speed": 0, "gravity": {"y": -40},
                           "collision": {"mode": "world", "bounce": 0}})");
    f.dir.write("scenes/main.json", R"({"entities": [
        {"name": "camera", "Transform3D": {"position": {"x": 0, "y": 5, "z": 10}}, "Camera3D": {}},
        {"name": "floor", "Transform3D": {}, "Collider": {"size": {"x": 20, "y": 1, "z": 20}}},
        {"name": "fire", "Transform3D": {"position": {"x": 0, "y": 1, "z": 0}},
         "ParticleEmitter": {"effect": "effects/fire.particles.json"}}]})");
    float lowest = 100.0f;
    f.run({{58,
            [&](Game& g, EditorState& ed) {
                CHECK_FALSE(ed.playing());
                for (const auto& p : g.particles().instances(g.world().findByName("fire"))) {
                    lowest = std::min(lowest, p.position.y);
                }
            }}},
          60);
    CHECK(lowest == doctest::Approx(0.5f).epsilon(0.02));
}

namespace {

/// What a person does with the mouse, one move or button a frame.
struct Mouse {
    void operator()(ImVec2 at) const { ImGui::GetIO().AddMousePosEvent(at.x, at.y); }
    void button(bool down, ImGuiMouseButton which = ImGuiMouseButton_Left) const {
        ImGui::GetIO().AddMouseButtonEvent(which, down);
    }
};

} // namespace

TEST_CASE("clicking and dragging on a curve in the effect panel changes the effect") {
    Fixture f("curve");
    EditorOptions options;
    options.effect = kFire;
    options.select = "fire";
    const Mouse mouse;
    ImGuiID canvas = 0;
    float y = 0.0f;
    ImVec2 at;
    bool found = false;
    int done = 0;
    std::map<int, test::FrameScript::Step> steps;
    // Looks down the panel for the size curve, then uses it.
    for (int frame = 4; frame < 200; ++frame) {
        steps[frame] = [&](Game&, EditorState& ed) {
            ImGuiContext& g = *ImGui::GetCurrentContext();
            if (!found) {
                ImGuiWindow* settings = nullptr;
                for (ImGuiWindow* w : g.Windows) {
                    if (std::string_view(w->Name).find("/settings_") != std::string_view::npos) {
                        settings = w;
                    }
                }
                REQUIRE(settings != nullptr);
                if (canvas == 0) {
                    canvas = ImHashStr("canvas", 0, ImHashStr("size", 0, settings->ID));
                    settings->ScrollTarget.y = 250.0f;
                    settings->ScrollTargetCenterRatio.y = 0.0f;
                    y = settings->Pos.y;
                }
                if (g.HoveredId == canvas) {
                    found = true;
                } else {
                    y += 10.0f;
                    REQUIRE(y < settings->Pos.y + settings->Size.y);
                    at = {settings->Pos.x + settings->Size.x * 0.5f, y};
                    mouse(at);
                    return;
                }
            }
            switch (++done) {
            case 1:
                mouse.button(true);
                break;
            case 3: {
                // Two ends that change nothing, and the key that was added.
                const auto& keys = ed.effect(kFire)->sizeScale.keys;
                REQUIRE(keys.size() == 3);
                CHECK(keys[1].t == doctest::Approx(0.5f).epsilon(0.1));
                CHECK_FALSE(ed.canUndo()); // not until the button goes up
                mouse({at.x + 20.0f, at.y + 45.0f});
                break;
            }
            case 5:
                mouse.button(false);
                break;
            case 7: {
                const auto& keys = ed.effect(kFire)->sizeScale.keys;
                REQUIRE(keys.size() == 3);
                CHECK(keys[1].t > 0.51f);
                CHECK(keys[1].value < 1.0f);
                CHECK(keys[0].value == 1.0f);
                CHECK(ed.canUndo());
                mouse.button(true, ImGuiMouseButton_Right);
                break;
            }
            case 9:
                mouse.button(false, ImGuiMouseButton_Right);
                CHECK(ed.effect(kFire)->sizeScale.keys.size() == 2);
                CHECK(ed.undo()); // the removal
                CHECK(ed.effect(kFire)->sizeScale.keys.size() == 3);
                CHECK(ed.undo()); // the click and drag
                CHECK(ed.effect(kFire)->sizeScale.keys.empty());
                CHECK_FALSE(ed.canUndo());
                break;
            default:
                break;
            }
        };
    }
    f.run(std::move(steps), 200, options);
    CHECK(done > 9);
}
