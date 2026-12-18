// License notices of linked code: generated from each dependency's license
// file, and written as text for a game's own credits.
#include "TestUtil.hpp"

#include <splitter/core/Licenses.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/runtime/Game.hpp>

#include <doctest/doctest.h>

#include <algorithm>

using namespace splitter;

namespace {
const LicenseNotice* findNotice(const std::vector<LicenseNotice>& notices, std::string_view name) {
    const auto it = std::find_if(notices.begin(), notices.end(),
                                 [&](const LicenseNotice& n) { return n.name == name; });
    return it == notices.end() ? nullptr : &*it;
}
} // namespace

TEST_CASE("every library linked into the engine has its license notice") {
    const auto notices = linkedLicenses();
    REQUIRE_FALSE(notices.empty());
    CHECK(notices.front().name == "Splitter");
    for (const char* name :
         {"SDL3", "SDL_ttf", "FreeType", "HarfBuzz", "plutosvg", "plutovg", "RmlUi", "Lua", "cgltf",
          "Jolt Physics", "Box2D", "Recast & Detour", "Inter font"}) {
        CAPTURE(name);
        const LicenseNotice* n = findNotice(notices, name);
        REQUIRE(n != nullptr);
        CHECK(n->part == "engine");
    }
    CHECK(findNotice(notices, "doctest") == nullptr); // tests only, never in a game
    for (const LicenseNotice& n : notices) {
        CAPTURE(n.name);
        CHECK_FALSE(n.license.empty());
        CHECK_FALSE(n.url.empty());
        CHECK(n.text.size() > 100);
    }
    // The FreeType License's requested credit, with the real year filled in.
    const LicenseNotice* freetype = findNotice(notices, "FreeType");
    REQUIRE(freetype != nullptr);
    CHECK(freetype->credit.starts_with("Portions of this software are copyright © 20"));
    CHECK(freetype->credit.find("The FreeType Project (www.freetype.org)") !=
          std::string_view::npos);
    // Lua's license is cut from the end of lua.h.
    const LicenseNotice* lua = findNotice(notices, "Lua");
    REQUIRE(lua != nullptr);
    CHECK(lua->text.starts_with("Copyright (C) 1994-"));
    CHECK(lua->text.find("THE SOFTWARE IS PROVIDED") != std::string_view::npos);
    CHECK(lua->text.find("* ") == std::string_view::npos);
}

TEST_CASE("notices become plain text: short credit lines and full texts") {
    const std::vector<LicenseNotice> notices{
        {"Lib A", "1.0", "MIT", "https://a.example", "", "MIT text", "engine"},
        {"Lib B", "", "FTL", "https://b.example", "Portions by B.", "FTL text", "engine"}};
    CHECK(licenseCreditLines(notices) == "Lib A (MIT)\nLib B (FTL)\n\nPortions by B.\n");
    const std::string full = licenseNoticesText(notices);
    CHECK(full.find("Lib A\n1.0\nMIT\nhttps://a.example\n\nMIT text\n") != std::string::npos);
    CHECK(full.find("Lib B\nFTL\nhttps://b.example\n\nPortions by B.\n\nFTL text\n") !=
          std::string::npos);
}

TEST_CASE("--write-licenses writes the notices of what the game links, then quits") {
    test::TempDir dir("write-licenses");
    dir.write("game.json", R"({"title": "Notices"})");
    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 100;
    config.licensesPath = dir.path() + "/THIRD_PARTY_NOTICES.txt";
    auto game = std::make_unique<Game>(config, *settings);
    CHECK(game->run() == 0);
    CHECK(game->frameCount() < 100);
    const auto text = fs::readFile(config.licensesPath);
    REQUIRE(text.has_value());
    CHECK(text->find("Portions of this software are copyright") != std::string::npos);
    CHECK(text->find("Jolt Physics") != std::string::npos);
}
