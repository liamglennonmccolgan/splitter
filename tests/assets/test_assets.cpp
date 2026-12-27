#include "TestUtil.hpp"

#include <splitter/assets/AssetCache.hpp>

#include <doctest/doctest.h>

using namespace splitter;

namespace {
/// A trivial asset type: the file's text, or failure if it says "broken".
std::optional<std::string> loadText(AssetManager& assets, const std::string& path) {
    auto text = assets.readText(path);
    if (text && *text == "broken") {
        return std::nullopt;
    }
    return text;
}
} // namespace

TEST_CASE("asset caches share handles and hot-reload changed files") {
    test::TempDir dir("assets");
    dir.write("data/a.txt", "first");
    AssetManager assets(dir.path());
    AssetCache<std::string> cache(assets,
                                  [&](const std::string& p) { return loadText(assets, p); });

    const auto handle = cache.load("data/a.txt");
    CHECK(cache.load("data/a.txt") == handle);
    REQUIRE(cache.get(handle) != nullptr);
    CHECK(*cache.get(handle) == "first");
    CHECK(assets.pollChanges() == 0);

    dir.write("data/a.txt", "second");
    dir.touchLater("data/a.txt");
    CHECK(assets.pollChanges() == 1);
    CHECK(*cache.get(handle) == "second");
    CHECK(cache.version(handle) == 1);

    // A broken edit keeps the last good version.
    dir.write("data/a.txt", "broken");
    dir.touchLater("data/a.txt", 4);
    assets.pollChanges();
    CHECK(*cache.get(handle) == "second");
}

TEST_CASE("a missing asset loads once its file appears") {
    test::TempDir dir("assets-missing");
    AssetManager assets(dir.path());
    AssetCache<std::string> cache(assets,
                                  [&](const std::string& p) { return loadText(assets, p); });

    const auto handle = cache.load("later.txt");
    CHECK(handle.valid());
    CHECK(cache.get(handle) == nullptr);

    dir.write("later.txt", "here now");
    CHECK(assets.pollChanges() == 1);
    REQUIRE(cache.get(handle) != nullptr);
    CHECK(*cache.get(handle) == "here now");
}

TEST_CASE("asset paths resolve under the root, or as given with an empty root") {
    CHECK(AssetManager("game/assets/").resolve("scenes/a.json") == "game/assets/scenes/a.json");
    // An empty root leaves paths relative to the platform's asset location
    // (on Android, the APK's assets folder).
    CHECK(AssetManager("").resolve("scenes/a.json") == "scenes/a.json");
}
