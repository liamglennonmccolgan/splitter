// The credits screen: license notices for everything linked, game.json
// credits, the built-in document, and --write-licenses.
#include "TestUtil.hpp"

#include <splitter/core/Licenses.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/runtime/Credits.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/ui/Ui.hpp>

#include <SDL3/SDL.h>
#include <doctest/doctest.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <string>

using namespace splitter;

namespace {

const LicenseNotice* findNotice(const std::vector<LicenseNotice>& notices, std::string_view name) {
    const auto it = std::find_if(notices.begin(), notices.end(),
                                 [&](const LicenseNotice& n) { return n.name == name; });
    return it == notices.end() ? nullptr : &*it;
}

/// Runs `each(game, frame)` once per frame, after the game has started.
class FrameTool final : public GameTool {
public:
    explicit FrameTool(std::function<void(Game&, int)> each) : m_each(std::move(each)) {}
    void onFrame(Game& game, double /*delta*/) override { m_each(game, m_frame++); }

private:
    std::function<void(Game&, int)> m_each;
    int m_frame = 0;
};

std::unique_ptr<Game> makeGame(const test::TempDir& dir, int frames) {
    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = static_cast<std::uint64_t>(frames);
    return std::make_unique<Game>(config, *settings);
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
        CHECK(findNotice(notices, name) != nullptr);
    }
    CHECK(findNotice(notices, "doctest") == nullptr); // tests only, never in a game
    for (const LicenseNotice& n : notices) {
        CAPTURE(n.name);
        CHECK_FALSE(n.license.empty());
        CHECK_FALSE(n.url.empty());
        CHECK(n.text.size() > 100);
    }
    // The FreeType License's required credit, with the real year filled in.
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

TEST_CASE("the credits document and text list the game's credits, then every notice") {
    GameCredits credits;
    credits.sections.push_back({"Art & sound", {"Ada <Lovelace>"}});
    credits.licenses.push_back(
        {"Pixel Font", "2.0", "OFL 1.1", "https://example.com", "", "Font license\ntext"});
    const auto notices = creditNotices(credits);
    REQUIRE(notices.size() == linkedLicenses().size() + 1);
    CHECK(notices.front().name == "Pixel Font"); // the game's own come first

    const std::string rml = creditsRml("Tom & Jerry", credits, notices);
    CHECK(rml.find("Tom &amp; Jerry") != std::string::npos);
    CHECK(rml.find("Ada &lt;Lovelace&gt;") != std::string::npos);
    CHECK(rml.find("Font license<br/>text") != std::string::npos);
    CHECK(rml.find("id=\"credits-close\"") != std::string::npos);
    CHECK(rml.find("The FreeType Project (www.freetype.org)") != std::string::npos);

    const std::string text = creditsText("Tom & Jerry", credits, notices);
    CHECK(text.starts_with("Tom & Jerry\n"));
    CHECK(text.find("Art & sound\n  Ada <Lovelace>\n") != std::string::npos);
    CHECK(text.find("Pixel Font\n2.0\nOFL 1.1\nhttps://example.com\n") != std::string::npos);
    CHECK(text.find("The FreeType Project (www.freetype.org)") != std::string::npos);
    CHECK(text.find("Permission is hereby granted") != std::string::npos);
}

TEST_CASE("game.json declares credits and license notices for bundled assets") {
    test::TempDir dir("credits-settings");
    dir.write("game.json", R"({
      "title": "Credits Test",
      "credits": [{"heading": "Code", "lines": ["Ada", "Grace"]}, {"heading": "Thanks"}],
      "licenses": [{"name": "Some Font", "license": "OFL 1.1", "url": "https://example.com",
                    "file": "fonts/LICENSE.txt"},
                   {"name": "Some Music", "license": "CC BY 4.0", "credit": "Music by Someone"}]
    })");
    dir.write("fonts/LICENSE.txt", "Copyright Someone\n");
    const auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    const GameCredits& credits = settings->credits;
    REQUIRE(credits.sections.size() == 2);
    CHECK(credits.sections[0].lines == std::vector<std::string>{"Ada", "Grace"});
    CHECK(credits.sections[1].lines.empty());
    REQUIRE(credits.licenses.size() == 2);
    CHECK(credits.licenses[0].text == "Copyright Someone\n");
    CHECK(credits.licenses[1].credit == "Music by Someone");

    dir.write("game.json", R"({"licenses": [{"name": "X", "file": "missing.txt"}]})");
    std::string error;
    CHECK_FALSE(GameSettings::load(dir.path(), &error).has_value());
    CHECK(error.find("missing.txt") != std::string::npos);
}

TEST_CASE("Game shows the credits screen over any scene, and Back or Escape closes it") {
    test::TempDir dir("credits-game");
    dir.write("game.json", R"({"title": "Credits Game", "startScene": "scenes/a.json",
                              "credits": [{"heading": "Made by", "lines": ["Someone"]}]})");
    dir.write("scenes/a.json", R"({"entities": [{"name": "a"}]})");
    dir.write("scenes/b.json", R"({"entities": [{"name": "b"}]})");
    auto game = makeGame(dir, 12);
    bool checked = false;
    game->addTool(std::make_unique<FrameTool>([&](Game& g, int frame) {
        UiSystem* ui = g.ui();
        REQUIRE(ui != nullptr);
        if (frame == 0) {
            CHECK_FALSE(g.creditsVisible());
            g.showCredits();
            CHECK(g.creditsVisible());
            const Entity overlay = ui->showOverlay(kCreditsDocument);
            const auto page = ui->rml(overlay, "credits-page");
            REQUIRE(page.has_value());
            CHECK(page->find("Credits Game") != std::string::npos);
            CHECK(page->find("Someone") != std::string::npos);
            CHECK(page->find("FreeType") != std::string::npos);
            CHECK(g.loadScene("scenes/b.json"));
        } else if (frame == 1) {
            CHECK(g.creditsVisible()); // a new scene does not close it
            CHECK(ui->click(ui->showOverlay(kCreditsDocument), kCreditsCloseId));
        } else if (frame == 4) {
            CHECK_FALSE(g.creditsVisible()); // Back, handled at the next step
            g.showCredits();
            SDL_Event escape{};
            escape.type = SDL_EVENT_KEY_DOWN;
            escape.key.key = SDLK_ESCAPE;
            SDL_PushEvent(&escape); // delivered before the next frame
        } else if (frame == 5) {
            CHECK_FALSE(g.creditsVisible());
            checked = true;
        }
    }));
    CHECK(game->run() == 0);
    CHECK(checked);
}

TEST_CASE("scripts open the credits, and --write-licenses writes a notices file") {
    test::TempDir dir("credits-lua");
    dir.write("game.json", R"({"title": "Notices", "startScene": "scenes/main.json"})");
    dir.write("scenes/main.json",
              R"({"entities": [{"name": "director", "Script": {"path": "director.lua"}}]})");
    dir.write("director.lua", R"(
local M = {}
function M:start()
    assert(not game.creditsVisible())
    game.showCredits()
    assert(game.creditsVisible())
    game.showCredits(false)
    assert(not game.creditsVisible())
    world.spawn("passed")
end
return M
)");
    auto settings = GameSettings::load(dir.path());
    REQUIRE(settings.has_value());
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = 100;
    config.licensesPath = dir.path() + "/THIRD_PARTY_NOTICES.txt";
    auto game = std::make_unique<Game>(config, *settings);
    CHECK(game->run() == 0);
    CHECK(game->world().findByName("passed").valid());
    const auto text = fs::readFile(config.licensesPath);
    REQUIRE(text.has_value());
    CHECK(text->starts_with("Notices\n"));
    CHECK(text->find("Portions of this software are copyright") != std::string::npos);
    CHECK(text->find("Jolt Physics") != std::string::npos);
}
