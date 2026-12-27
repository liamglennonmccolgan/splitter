// Languages in a running game: components, documents, scripts, fonts, saving, and the platformer.
#include "PlatformerGame.hpp"
#include "TestUtil.hpp"

#include <splitter/ecs/World.hpp>
#include <splitter/loc/Localization.hpp>
#include <splitter/platform/FileSystem.hpp>
#include <splitter/render/Components.hpp>
#include <splitter/render/Text.hpp>
#include <splitter/runtime/Game.hpp>
#include <splitter/ui/Ui.hpp>

#include <doctest/doctest.h>

#include <functional>
#include <string>
#include <utility>

using namespace splitter;

namespace {

template <typename Base> class Scripted final : public Base {
public:
    using Base::Base;
    std::function<void(Scripted&, int)> step;

protected:
    void onSimulate(float dt) override {
        if (step) {
            step(*this, ++m_frame);
        }
        Base::onSimulate(dt);
    }

private:
    int m_frame = 0;
};

template <typename Base>
void play(const std::string& assets, const std::string& saves, int frames,
          std::function<void(Scripted<Base>&, int)> step, const std::string& language = {}) {
    auto settings = GameSettings::load(assets);
    REQUIRE(settings.has_value());
    settings->saveDirectory = saves;
    AppConfig config = settings->appConfig();
    config.headless = true;
    config.maxFrames = static_cast<std::uint64_t>(frames);
    config.language = language;
    Scripted<Base> game(config, *settings);
    game.step = std::move(step);
    CHECK(game.run() == 0);
    CHECK(game.scripts().errorCount() == 0);
}

void writeGame(const test::TempDir& dir) {
    dir.write("game.json", R"({"startScene": "scene.json"})");
    dir.write("locales/en.json", R"({"name": "English", "text": {
        "play": "Play & win", "hint": "Your name", "easy": "Easy", "hard": "Hard",
        "coins": "{n, plural, one {# coin} other {# coins}}"}})");
    dir.write("locales/de.json", R"({"name": "Deutsch", "text": {
        "play": "Los <geht's>", "hint": "Dein Name", "easy": "Leicht", "hard": "Schwer",
        "coins": "{n, plural, one {# Münze} other {# Münzen}}"}})");
    dir.write("locales/he.json", R"({"name": "עברית", "text": {"play": "שחק"}})");
    dir.write("menu.rml", R"(<rml><head><style>
        body { font-family: Inter; width: 100%; height: 100%; }
        body[lang="de"] #score { width: 77px; }
        #score { display: block; width: 33px; }
    </style></head><body>
        <button id="play" loc="play">?</button>
        <button id="lost" loc="nowhere">Still here</button>
        <input id="name" type="text" loc-placeholder="hint"/>
        <select id="level"><option value="1" loc="easy">?</option>
            <option value="2" loc="hard">?</option></select>
        <p id="score"></p><div id="rows"></div>
    </body></rml>)");
    dir.write("menu.lua", R"(
        local Menu = {}
        function Menu:start()
            heard = nil
            ui.setRml(self.entity, "rows", '<b id="row" loc="easy"></b>')
            self:show()
        end
        function Menu:show()
            ui.setText(self.entity, "score", loc.text("coins", {n = 2000}))
        end
        function Menu:onLanguage(language)
            heard = language
            self:show()
        end
        return Menu)");
    dir.write("scene.json", R"({"entities": [
        {"name": "menu", "UiDocument": {"path": "menu.rml"}, "Script": {"path": "menu.lua"}},
        {"name": "sign", "ScreenText": {"text": "?", "key": "play"}}]})");
}

} // namespace

TEST_CASE("changing the language changes documents and texts and tells scripts") {
    const test::TempDir dir("loc-game");
    writeGame(dir);
    const auto step = [](Scripted<Game>& game, int frame) {
        const Entity menu = game.world().findByName("menu");
        const UiSystem& ui = *game.ui();
        if (frame == 2) {
            CHECK(game.localization().language() == "en");
            CHECK(ui.rml(menu, "play") == "Play &amp; win");
            CHECK(ui.rml(menu, "lost") == "Still here");
            CHECK(ui.rml(menu, "score") == "2,000 coins");
            CHECK(ui.rml(menu, "row") == "Easy");
            CHECK(game.scripts().run(R"(
                assert(heard == nil)
                assert(loc.language() == "en" and #loc.languages() == 3)
                assert(loc.languages()[1].name == "Deutsch")
                assert(loc.languages()[3].rightToLeft)
                assert(loc.has("play") and not loc.has("nowhere"))
                assert(loc.number(0.5, {percent = true}) == "50%")
                assert(loc.number(3, {decimals = 1}) == "3.0")
                assert(not pcall(loc.text, "coins", {n = {}}))
                assert(not loc.setLanguage("ja"))
                assert(loc.setLanguage("de-AT"))
                assert(loc.text("coins", {n = 1}) == "1 Münze")
            )"));
        }
        if (frame == 4) {
            CHECK(ui.rml(menu, "play") == "Los &lt;geht's&gt;");
            CHECK(ui.rml(menu, "lost") == "Still here");
            CHECK(ui.rml(menu, "score") == "2.000 Münzen");
            CHECK(ui.rml(menu, "row") == "Leicht");
            CHECK(game.scripts().run("assert(heard == 'de')"));
        }
    };
    play<Game>(dir.path(), "", 5, step);
}

TEST_CASE("the player's language is kept, and the command line wins over it") {
    const test::TempDir dir("loc-saved");
    writeGame(dir);
    const std::string saves = dir.path() + "/saves";
    play<Game>(dir.path(), saves, 2, [](Scripted<Game>& game, int frame) {
        if (frame == 1) {
            CHECK(game.scripts().run(
                "assert(loc.setLanguage('de') and loc.saveLanguage() and #save.list() == 0)"));
        }
    });
    const auto expect = [](const char* language) {
        return [language](Scripted<Game>& game, int) {
            CHECK(game.localization().language() == language);
        };
    };
    play<Game>(dir.path(), saves, 2, expect("de"));
    play<Game>(dir.path(), saves, 2, expect("en"), "en-US");
    play<Game>(dir.path(), "", 2, expect("en")); // tests start in the source language
}

TEST_CASE("a game saved in another language has its texts made again") {
    const test::TempDir dir("loc-savegame");
    writeGame(dir);
    play<Game>(dir.path(), dir.path() + "/saves", 8, [](Scripted<Game>& game, int frame) {
        if (frame == 2) {
            CHECK(game.saveGame("one"));
            CHECK(game.setLanguage("de"));
        } else if (frame == 4) {
            CHECK(game.scripts().run("heard = nil; save.loadGame('one')"));
        } else if (frame == 7) {
            CHECK(game.scripts().run("assert(heard == 'de')"));
        }
    });
}

TEST_CASE("fallback fonts supply the letters a font lacks") {
    const test::TempDir dir("loc-fonts");
    // Any font will do for the test: the built-in one, which has no Hebrew, stands in twice.
    const auto inter = fs::readFile(test::sourceDir() + "/engine/assets/fonts/Inter-Regular.otf");
    REQUIRE(inter.has_value());
    dir.write("fonts/a.otf", *inter);
    AssetManager assets(dir.path());
    Renderer2D renderer;
    TextRenderer text(assets, renderer);
    TextStyle style;
    const Vec2 plain = text.measure("Hello", style);
    CHECK(plain.x > 0.0f);
    text.setFallbackFonts({"fonts/a.otf", "fonts/missing.otf"}, "he");
    CHECK(text.cachedCount() == 0);
    CHECK(text.measure("Hello", style).x == plain.x);
    CHECK(text.measure("Hello שלום", style).x > plain.x);
    style.font = "fonts/a.otf"; // a font that is its own fallback
    CHECK(text.measure("Hello שלום", style).x > plain.x);
}

TEST_CASE("the platformer plays in every language it has") {
    const std::string assets = test::sourceDir() + "/apps/platformer/assets";
    play<sample::PlatformerGame>(assets, "", 40, [](auto& game, int frame) {
        const Entity menu = game.world().findByName("menu");
        const Entity hud = game.world().findByName("hud");
        if (frame == 1) {
            CHECK(game.localization().check().empty());
            CHECK(game.localization().languages().size() >= 4);
        } else if (frame % 4 == 2) {
            game.ui()->click(menu, "language");
        } else if (frame % 4 == 1) {
            const Localization& loc = game.localization();
            CHECK(game.ui()->rml(menu, "resume") == loc.text("menu.resume"));
            CHECK(game.ui()->rml(game.world().findByName("controls"), "hint") ==
                  loc.text("controls.hint"));
            if (hud.valid()) {
                const std::string start = loc.text("hud.coins").substr(0, 4);
                CHECK(game.world().template get<ScreenText>(hud)->text.starts_with(start));
            }
        }
    });
}
