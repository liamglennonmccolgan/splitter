#include "TestUtil.hpp"

#include <splitter/assets/AssetManager.hpp>
#include <splitter/loc/Localization.hpp>

#include <doctest/doctest.h>

#include <algorithm>
#include <string>

using namespace splitter;

namespace {

void writeLanguages(const test::TempDir& dir) {
    dir.write("locales/en.json", R"({"name": "English", "text": {
        "menu": {"play": "Play", "quit": "Quit"}, "color": "Color",
        "coins": "{n, plural, one {# coin} other {# coins}}"}})");
    dir.write("locales/ru.json", R"({"name": "Русский", "fonts": ["fonts/ru.ttf"],
        "assets": {"sign.txt": "sign.ru.txt"}, "text": {
        "menu.play": "Играть",
        "coins": "{n, plural, one {# монета} few {# монеты} many {# монет} other {# монеты}}"}})");
    dir.write("locales/ru/quests.json", R"({"text": {"quest": {"find": "Найди {who}"}}})");
    dir.write("locales/ru/voices/deep.json", R"({"not": "a language file"})");
    dir.write("locales/en-GB.json", R"({"name": "British", "text": {"color": "Colour"}})");
}

bool has(const std::vector<TranslationProblem>& problems, std::string_view language,
         std::string_view key, std::string_view what) {
    return std::any_of(problems.begin(), problems.end(), [&](const TranslationProblem& p) {
        return p.language == language && p.key == key && p.what.find(what) != std::string::npos;
    });
}

} // namespace

TEST_CASE("texts come from the language, then wider ones, then the source") {
    const test::TempDir dir("loc-texts");
    writeLanguages(dir);
    const AssetManager assets(dir.path());
    Localization loc(assets);
    REQUIRE(loc.load("locales", "en"));
    REQUIRE(loc.languages().size() == 3);
    CHECK(loc.languages()[2].code == "ru");
    CHECK(loc.languages()[2].name == "Русский");
    CHECK(loc.language() == "en");
    CHECK(loc.text("menu.play") == "Play");
    CHECK(loc.fonts().empty());
    CHECK(loc.otherFonts() == std::vector<std::string>{"fonts/ru.ttf"});

    const auto before = loc.version();
    REQUIRE(loc.setLanguage("ru-RU"));
    CHECK(loc.version() > before);
    CHECK(loc.language() == "ru");
    CHECK(loc.text("menu.play") == "Играть");
    CHECK(loc.text("menu.quit") == "Quit");
    CHECK(loc.text("quest.find", {{"who", "Аду"}}) == "Найди Аду");
    CHECK(loc.text("coins", {{"n", 3.0}}) == "3 монеты");
    CHECK(loc.text("no.such.key") == "no.such.key");
    CHECK_FALSE(loc.find("no.such.key").has_value());
    CHECK(loc.fonts() == std::vector<std::string>{"fonts/ru.ttf"});
    CHECK(loc.assets().at("sign.txt") == "sign.ru.txt");

    CHECK_FALSE(loc.setLanguage("ja"));
    CHECK(loc.language() == "ru");
    REQUIRE(loc.setLanguage("en-GB"));
    CHECK(loc.text("color") == "Colour");
    CHECK(loc.text("menu.play") == "Play");
    CHECK(loc.assets().empty());

    REQUIRE(loc.setLanguage(Localization::kPseudoLanguage));
    const std::string stretched = loc.text("coins", {{"n", 2.0}});
    CHECK(stretched.starts_with("[2 çö"));
    CHECK(stretched.size() > std::string("2 coins").size() + 4);
}

TEST_CASE("checking translations finds what is missing, extra, or does not fit") {
    const test::TempDir dir("loc-check");
    writeLanguages(dir);
    dir.write("locales/pl.json", R"({"text": {"menu": {"play": "Graj {x}", "quit": "Wyjdź"},
        "color": "Kolor", "coins": "{n, plural, one {# moneta} other {# monety}}"}})");
    const AssetManager assets(dir.path());
    Localization loc(assets);
    REQUIRE(loc.load("locales", "en"));
    const auto problems = loc.check();
    CHECK(has(problems, "ru", "menu.quit", "not translated"));
    CHECK(has(problems, "ru", "quest.find", "not in the source"));
    CHECK(has(problems, "pl", "menu.play", "takes x"));
    CHECK(has(problems, "pl", "coins", "few, many"));
    // A regional variant need not repeat what it shares, except for the source language's own.
    CHECK_FALSE(has(problems, "en-GB", "menu.play", ""));
    CHECK_FALSE(has(problems, "en", "", ""));
}

TEST_CASE("language files reload, and one with a mistake changes nothing") {
    const test::TempDir dir("loc-reload");
    writeLanguages(dir);
    const AssetManager assets(dir.path());
    Localization loc(assets);
    REQUIRE(loc.load("locales", "en"));
    REQUIRE(loc.setLanguage("en-GB"));
    CHECK_FALSE(loc.reloadChanged());

    dir.write("locales/en-GB.json", R"({"text": {"color": "Hue"}})");
    dir.touchLater("locales/en-GB.json");
    CHECK(loc.reloadChanged());
    CHECK(loc.language() == "en-GB");
    CHECK(loc.text("color") == "Hue");

    dir.write("locales/en-GB.json", "{oops");
    dir.touchLater("locales/en-GB.json", 4);
    CHECK(loc.reloadChanged());
    CHECK(loc.text("color") == "Hue");

    dir.write("locales/fr.json", R"({"name": "Français", "text": {"color": "Couleur"}})");
    CHECK(loc.reloadChanged());
    CHECK(loc.languages().size() == 4);
    CHECK(loc.setLanguage("fr"));
    CHECK(loc.text("color") == "Couleur");
}

TEST_CASE("replaced assets are read in place of the original and reported") {
    const test::TempDir dir("loc-assets");
    dir.write("sign.txt", "Exit");
    dir.write("sign.fr.txt", "Sortie");
    dir.write("other.txt", "Same");
    AssetManager assets(dir.path());
    int signs = 0;
    int others = 0;
    assets.watch("sign.txt", [&] { ++signs; });
    assets.watch("other.txt", [&] { ++others; });
    assets.setReplacements({{"sign.txt", "sign.fr.txt"}});
    CHECK(assets.readText("sign.txt") == "Sortie");
    CHECK(signs == 1);
    CHECK(assets.pollChanges() == 0);
    dir.touchLater("sign.fr.txt");
    CHECK(assets.pollChanges() == 1);
    assets.setReplacements({});
    CHECK(assets.readText("sign.txt") == "Exit");
    CHECK(signs == 3);
    CHECK(others == 0);
}
