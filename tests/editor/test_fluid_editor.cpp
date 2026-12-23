// Creating, outlining, and picking liquids in the editor.
#include "editor/EditorTestUtil.hpp"

#include <splitter/ecs/Transform.hpp>
#include <splitter/editor/Picking.hpp>
#include <splitter/fluid/FluidSystem.hpp>

#include <doctest/doctest.h>

using namespace splitter;

TEST_CASE("liquids made in the editor can be seen, picked, and previewed") {
    for (const bool twoD : {false, true}) {
        CAPTURE(twoD);
        test::TempDir dir(twoD ? "fluid-editor-2d" : "fluid-editor-3d");
        dir.write("game.json", twoD ? R"({"startScene": "main.json"})"
                                    : R"({"graphics": "3d", "startScene": "main.json"})");
        dir.write("main.json", R"({"entities": []})");
        auto settings = GameSettings::load(dir.path());
        REQUIRE(settings.has_value());
        Game game(test::headlessConfig(*settings, 12), *settings);
        bool checked = false;
        test::runWithEditor(
            game, {{2,
                    [&](Game& g, EditorState& ed) {
                        World& w = g.world();
                        const Entity pool = ed.createEntity("pool", {0, 0, 0});
                        CHECK(ed.addComponent(pool, "Water"));
                        CHECK(w.has<LiquidSurface>(pool));
                        w.get<Water>(pool)->size = {6, 4};
                        w.get<Water>(pool)->depth = 2.0f;
                        const Entity goo = ed.createEntity("goo", {0, 3, 0});
                        CHECK(ed.addComponent(goo, "Fluid"));
                        CHECK(w.has<LiquidSurface>(goo));
                        CHECK(w.get<Fluid>(goo)->size == Vec3{1, 1, 1});
                        const Entity stone = ed.createEntity("stone", {1, -1, 0});
                        if (twoD) {
                            const auto box = bounds2D(w, pool, 0.5f);
                            REQUIRE(box.has_value());
                            CHECK(box->y == doctest::Approx(-2.0f));
                            CHECK(box->h == doctest::Approx(2.0f));
                            CHECK(pick2D(w, {-2, -1}, 0.5f) == pool);
                            CHECK(pick2D(w, {1, -1}, 0.5f) == stone);
                            CHECK(pick2D(w, {0.3f, 3.3f}, 0.5f) == goo);
                        } else {
                            const ModelBounds none = [](Entity) { return std::optional<Aabb>{}; };
                            const auto box = bounds3D(w, pool, none, 0.5f);
                            REQUIRE(box.has_value());
                            CHECK(box->min.y == doctest::Approx(-2.0f));
                            CHECK(box->max.x == doctest::Approx(3.0f));
                            CHECK(pick3D(w, {{-2, 5, 0}, {0, -1, 0}}, none, 0.5f) == pool);
                            // From the side, what lies in the water comes first.
                            CHECK(pick3D(w, {{1, -1, 9}, {0, 0, -1}}, none, 0.5f) == stone);
                            CHECK(pick3D(w, {{0.3f, 3.3f, 9}, {0, 0, -1}}, none, 0.5f) == goo);
                        }
                    }},
                   {4,
                    [&](Game& g, EditorState& ed) {
                        // Full, and standing still while the game is not played.
                        const Entity pool = g.world().findByName("pool");
                        const Entity goo = g.world().findByName("goo");
                        CHECK(g.fluids().volume(pool) ==
                              doctest::Approx(twoD ? 12.0 : 48.0).epsilon(0.05));
                        const auto* drops = g.fluids().particles(goo);
                        REQUIRE(drops != nullptr);
                        CHECK(drops->size() > 0);
                        // Changing it changes what is seen.
                        g.world().get<Water>(pool)->depth = 1.0f;
                        ed.commit();
                    }},
                   {6, [&](Game& g, EditorState&) {
                        CHECK(g.fluids().volume(g.world().findByName("pool")) ==
                              doctest::Approx(twoD ? 6.0 : 24.0).epsilon(0.05));
                        checked = true;
                    }}});
        CHECK(checked);
    }
}
