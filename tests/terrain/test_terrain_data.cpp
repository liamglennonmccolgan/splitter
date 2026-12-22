// Heights and masks: storage, questions, brushes, and files.
#include <splitter/terrain/TerrainBrush.hpp>
#include <splitter/terrain/TerrainData.hpp>
#include <splitter/terrain/TerrainFile.hpp>

#include <doctest/doctest.h>

#include <cmath>
#include <map>

using namespace splitter;

namespace {

/// Files kept in memory.
struct Files {
    std::map<std::string, std::string> all;
    void save(const TerrainData& data, const std::string& path) {
        for (auto& file : saveTerrain(data, path)) {
            all[file.assetPath] = std::move(file.bytes);
        }
    }
    std::optional<TerrainData> load(const std::string& path, std::string* error = nullptr) const {
        return loadTerrain(
            path,
            [this](std::string_view p) -> std::optional<std::string> {
                const auto it = all.find(std::string(p));
                return it != all.end() ? std::optional(it->second) : std::nullopt;
            },
            error);
    }
};

TerrainData hilly(int cells = 40) {
    TerrainData data(cells, cells, 0.5f);
    terrain::roughen(data, {{0.0f, 0.0f}, 100.0f, 1.0f}, 3.0f, 8.0f);
    return data;
}

} // namespace

TEST_CASE("terrain is flat ground centered on its origin until it is changed") {
    TerrainData data(40, 20, 0.5f);
    CHECK(data.size().x == doctest::Approx(20.0f));
    CHECK(data.position(0, 0) == Vec3{-10.0f, 0.0f, -5.0f});
    CHECK(data.position(40, 20) == Vec3{10.0f, 0.0f, 5.0f});
    CHECK(data.tilesX() == 2);
    CHECK(data.tilesZ() == 1);
    CHECK(data.covers(9.9f, -4.9f));
    CHECK_FALSE(data.covers(0.0f, 5.1f));
    data.setHeight(20, 10, 2.0f);
    data.setHeight(-1, 0, 50.0f); // off the grid: nothing
    CHECK(data.heightAt(0.0f, 0.0f) == doctest::Approx(2.0f));
    CHECK(data.heightAt(0.25f, 0.0f) == doctest::Approx(1.0f));
    CHECK(data.height(0, 0) == 0.0f);
    CHECK(data.normalAt(-1.0f, -3.0f).y == doctest::Approx(1.0f));
    CHECK(data.normal(19, 10).x < -0.5f); // the slope left of the peak faces left
}

TEST_CASE("copies of a terrain share what is the same, and ids tell what changed") {
    TerrainData data = hilly(96);
    const TerrainData before = data;
    CHECK(before.version() == data.version());
    data.setHeight(10, 10, 9.0f);
    CHECK(data.version() != before.version());
    CHECK(before.height(10, 10) != 9.0f);
    CHECK(data.surfaceId(0, 0) != before.surfaceId(0, 0));
    CHECK(data.surfaceId(2, 2) == before.surfaceId(2, 2));
    // A tile's far edge is in the next tile's storage, and lighting looks one further.
    const TerrainData next = data;
    data.setHeight(32, 40, 9.0f);
    CHECK(data.surfaceId(0, 1) != next.surfaceId(0, 1));
    CHECK(data.surfaceId(1, 1) != next.surfaceId(1, 1));
    CHECK(data.surfaceId(2, 1) == next.surfaceId(2, 1));
    // Every tile whose mesh differs has another id, wherever a sample changes.
    for (int at = 28; at < 37; ++at) {
        for (int other = 28; other < 37; ++other) {
            TerrainData changed = before;
            changed.setHeight(at, other, 9.0f);
            for (int tile = 0; tile < 4; ++tile) {
                const TerrainData::Cells c = before.tileCells(tile % 2, tile / 2);
                bool differs = false;
                for (int z = c.z0; z <= c.z1; ++z) {
                    for (int x = c.x0; x <= c.x1; ++x) {
                        differs = differs || changed.height(x, z) != before.height(x, z) ||
                                  changed.normal(x, z) != before.normal(x, z);
                    }
                }
                const bool told =
                    changed.surfaceId(tile % 2, tile / 2) != before.surfaceId(tile % 2, tile / 2);
                CHECK((told || !differs));
            }
        }
    }

    // Setting things back makes the ids match again once compared.
    TerrainData again = before;
    again.setHeight(10, 10, 9.0f);
    again.setHeight(10, 10, before.height(10, 10));
    CHECK(again.sameAs(before));
    again.shareWith(before);
    CHECK(again.surfaceId(0, 0) == before.surfaceId(0, 0));
}

TEST_CASE("rays hit the surface that is drawn, and pass through holes") {
    TerrainData data = hilly();
    const int holes = data.addMask("holes");
    for (float x = -9.7f; x < 9.8f; x += 1.3f) {
        const auto down = data.raycast({{x, 50.0f, 0.3f}, {0.0f, -1.0f, 0.0f}}, 100.0f, holes);
        REQUIRE(down.has_value());
        CHECK(50.0f - *down == doctest::Approx(data.heightAt(x, 0.3f)).epsilon(0.001));
        // A slanted ray ends on the surface, too, and not before it.
        const Ray slanted{{x, 12.0f, -9.0f}, normalize(Vec3{-x * 0.05f, -1.0f, 0.8f})};
        const auto hit = data.raycast(slanted, 100.0f, holes);
        REQUIRE(hit.has_value());
        const Vec3 at = slanted.origin + slanted.direction * *hit;
        CHECK(at.y == doctest::Approx(data.heightAt(at.x, at.z)).epsilon(0.01));
        for (float t = 0.0f; t < *hit - 0.02f; t += 0.05f) {
            const Vec3 p = slanted.origin + slanted.direction * t;
            CHECK(p.y > data.heightAt(p.x, p.z) - 1e-3f);
        }
    }
    CHECK_FALSE(data.raycast({{50.0f, 9.0f, 0.0f}, {0.0f, -1.0f, 0.0f}}, 100.0f).has_value());
    CHECK_FALSE(data.raycast({{0.0f, 50.0f, 0.0f}, {0.0f, -1.0f, 0.0f}}, 10.0f).has_value());
    terrain::paint(data, "holes", {{0.0f, 0.0f}, 2.0f, 1.0f}, 1.0f, 1.0f);
    CHECK_FALSE(
        data.raycast({{0.1f, 50.0f, 0.1f}, {0.0f, -1.0f, 0.0f}}, 100.0f, holes).has_value());
    CHECK(data.raycast({{5.0f, 50.0f, 0.1f}, {0.0f, -1.0f, 0.0f}}, 100.0f, holes).has_value());
}

TEST_CASE("brushes raise, level, smooth, and paint within their radius") {
    TerrainData data(64, 64, 1.0f);
    const TerrainBrush brush{{0.0f, 0.0f}, 8.0f, 0.5f};
    CHECK(brush.weight(3.0f, 0.0f) == doctest::Approx(1.0f));
    CHECK(brush.weight(6.0f, 0.0f) > 0.0f);
    CHECK(brush.weight(6.0f, 0.0f) < 1.0f);
    CHECK(brush.weight(8.0f, 0.0f) == doctest::Approx(0.0f));
    terrain::raise(data, brush, 5.0f);
    CHECK(data.heightAt(0.0f, 0.0f) == doctest::Approx(5.0f));
    CHECK(data.heightAt(9.0f, 0.0f) == doctest::Approx(0.0f));
    terrain::level(data, brush, 1.0f, 0.5f);
    CHECK(data.heightAt(0.0f, 0.0f) == doctest::Approx(3.0f));

    data.setHeight(32, 32, 20.0f);
    terrain::smooth(data, brush, 1.0f);
    CHECK(data.heightAt(0.0f, 0.0f) < 12.0f);

    terrain::paint(data, "rock", brush, 1.0f, 1.0f);
    const int rock = data.maskIndex("rock");
    REQUIRE(rock == 0);
    CHECK(data.maskAt(rock, 0.0f, 0.0f) == doctest::Approx(1.0f));
    CHECK(data.maskAt(rock, 9.0f, 0.0f) == doctest::Approx(0.0f));
    CHECK(data.maskAt(-1, 0.0f, 0.0f) == 0.0f);

    // Rough ground is the same wherever the strokes that made it were.
    TerrainData left(64, 64, 1.0f);
    terrain::roughen(left, {{-10.0f, 0.0f}, 20.0f, 1.0f}, 2.0f, 5.0f);
    TerrainData right(64, 64, 1.0f);
    terrain::roughen(right, {{10.0f, 0.0f}, 20.0f, 1.0f}, 2.0f, 5.0f);
    CHECK(left.height(32, 32) != 0.0f);
    CHECK(left.height(32, 32) == right.height(32, 32));
}

TEST_CASE("terrain files keep heights and masks, and saving again changes nothing") {
    TerrainData data = hilly();
    terrain::paint(data, "Rocky cliffs", {{2.0f, 1.0f}, 3.0f, 0.2f}, 1.0f, 1.0f);
    Files files;
    files.save(data, "terrain/hills.terrain.json");
    CHECK(files.all.size() == 3);
    CHECK(files.all.contains("terrain/hills.heights.png"));
    CHECK(files.all.contains("terrain/hills.rocky-cliffs.png"));
    std::string error;
    const auto loaded = files.load("terrain/hills.terrain.json", &error);
    REQUIRE_MESSAGE(loaded.has_value(), error);
    CHECK(loaded->cellsX() == 40);
    CHECK(loaded->cellSize() == 0.5f);
    float worst = 0.0f;
    for (int z = 0; z <= 40; ++z) {
        for (int x = 0; x <= 40; ++x) {
            worst = std::max(worst, std::abs(loaded->height(x, z) - data.height(x, z)));
            CHECK(loaded->mask(0, x, z) == data.mask(0, x, z));
        }
    }
    CHECK(worst < 0.0002f);
    Files again;
    again.save(*loaded, "terrain/hills.terrain.json");
    CHECK(again.all == files.all);
}

TEST_CASE("terrain takes any height image, and says what is wrong with a file") {
    Files files;
    TerrainData small(4, 4, 1.0f);
    small.setHeight(4, 0, 10.0f);
    files.save(small, "a.terrain.json");
    // Only an image: the size comes from it.
    files.all["b.terrain.json"] =
        R"({"heights": {"image": "a.heights.png", "black": 0, "white": 20}})";
    auto b = files.load("b.terrain.json");
    REQUIRE(b.has_value());
    CHECK(b->cellsX() == 4);
    CHECK(b->height(4, 0) == doctest::Approx(20.0f));
    // Stretched over more cells.
    files.all["c.terrain.json"] =
        R"({"cells": {"x": 8, "z": 8}, "heights": {"image": "a.heights.png", "white": 20}})";
    const auto c = files.load("c.terrain.json");
    REQUIRE(c.has_value());
    CHECK(c->height(8, 0) == doctest::Approx(20.0f));
    CHECK(c->height(7, 0) == doctest::Approx(10.0f));

    std::string error;
    CHECK_FALSE(files.load("none.terrain.json", &error).has_value());
    files.all["d.terrain.json"] = R"({"cells": {"x": 0, "z": 8}})";
    CHECK_FALSE(files.load("d.terrain.json", &error).has_value());
    CHECK(error.find("cells") != std::string::npos);
    files.all["e.terrain.json"] = R"({"cells": {"x": 8, "z": 8}, "masks": {"rock": "no.png"}})";
    CHECK_FALSE(files.load("e.terrain.json", &error).has_value());
    CHECK(error.find("rock") != std::string::npos);
    files.all["f.terrain.json"] = R"({"heights": {"image": "f.terrain.json"}})";
    CHECK_FALSE(files.load("f.terrain.json", &error).has_value());
}

TEST_CASE("saved games keep only what changed on a terrain") {
    const TerrainData before = hilly();
    CHECK(saveTerrainChanges(before, before).empty());
    TerrainData after = before;
    terrain::raise(after, {{0.0f, 0.0f}, 1.5f, 0.0f}, -2.0f);
    terrain::paint(after, "burnt", {{3.0f, 0.0f}, 1.0f, 1.0f}, 1.0f, 1.0f);
    const std::string changes = saveTerrainChanges(before, after);
    CHECK(changes.size() < 2000);
    TerrainData restored = before;
    REQUIRE(applyTerrainChanges(restored, changes));
    CHECK(restored.sameAs(after));
    TerrainData other(10, 10, 1.0f);
    CHECK_FALSE(applyTerrainChanges(other, changes));
    CHECK_FALSE(applyTerrainChanges(restored, "nonsense"));
}
