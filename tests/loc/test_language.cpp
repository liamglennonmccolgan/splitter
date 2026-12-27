#include <splitter/loc/Language.hpp>
#include <splitter/loc/Message.hpp>

#include <doctest/doctest.h>

#include <string>
#include <vector>

using namespace splitter;
using namespace splitter::loc;

namespace {

std::string say(std::string_view language, std::string_view text, const Arguments& arguments) {
    std::string error;
    const auto message = Message::parse(text, &error);
    CHECK_MESSAGE(message.has_value(), error);
    return message ? message->format(language, arguments) : std::string();
}

std::string errorOf(std::string_view text) {
    std::string error;
    CHECK_FALSE(Message::parse(text, &error).has_value());
    return error;
}

} // namespace

TEST_CASE("language codes are tidied and matched to what a game has") {
    CHECK(normalizeCode("PT_br") == "pt-BR");
    CHECK(normalizeCode("fr_FR.UTF-8") == "fr-FR");
    CHECK(normalizeCode("ZH-hant-tw") == "zh-Hant-TW");
    CHECK(fallbackCodes("es-MX") == std::vector<std::string>{"es-MX", "es-419", "es"});
    CHECK(fallbackCodes("zh-TW") == std::vector<std::string>{"zh-TW", "zh-Hant", "zh"});

    const std::vector<std::string> has{"en", "es", "es-419", "pt-BR", "zh-Hans", "zh-Hant"};
    CHECK(bestMatch("en-GB", has) == 0u);
    CHECK(bestMatch("es-ES", has) == 1u);
    CHECK(bestMatch("es-AR", has) == 2u);
    CHECK(bestMatch("pt-PT", has) == 3u);
    CHECK(bestMatch("zh-HK", has) == 5u);
    CHECK(bestMatch("zh-CN", has) == 4u);
    CHECK_FALSE(bestMatch("de", has).has_value());
}

TEST_CASE("every language's plural forms follow its own rules") {
    CHECK(pluralForm("en", 1) == "one");
    CHECK(pluralForm("en", 0) == "other");
    CHECK(pluralForm("en", 1, {.minDecimals = 1}) == "other"); // "1.0 stars"
    CHECK(pluralForm("fr", 0) == "one");
    CHECK(pluralForm("fr", 1.5) == "one");
    CHECK(pluralForm("ja", 1) == "other");
    CHECK(pluralForm("nope", 1) == "other");
    const std::pair<int, std::string_view> russian[] = {
        {1, "one"}, {2, "few"}, {5, "many"}, {11, "many"}, {12, "many"}, {21, "one"}, {104, "few"}};
    for (const auto& [n, form] : russian) {
        CHECK_MESSAGE(pluralForm("ru-RU", n) == form, n);
    }
    CHECK(pluralForm("ar", 0) == "zero");
    CHECK(pluralForm("ar", 2) == "two");
    CHECK(pluralForm("ar", 103) == "few");
    CHECK(pluralForm("ar", 111) == "many");
    CHECK(pluralForm("en", 22, {}, true) == "two");
    CHECK(pluralForm("en", 12, {}, true) == "other");
    CHECK(pluralForms("en") == std::vector<std::string_view>{"one", "other"});
    CHECK(pluralForms("ja") == std::vector<std::string_view>{"other"});
    CHECK(pluralForms("pl").size() == 4);
    CHECK(pluralForms("fr").size() == 2); // not the one for exact millions
}

TEST_CASE("numbers are written as each language writes them") {
    CHECK(formatNumber("en", 1234567.891) == "1,234,567.891");
    CHECK(formatNumber("de", 1234.5) == "1.234,5");
    CHECK(formatNumber("fr", 1234) == "1\u202F234");
    CHECK(formatNumber("es", 1234) == "1234"); // Spanish starts at five digits
    CHECK(formatNumber("es", 12345) == "12.345");
    CHECK(formatNumber("es-MX", 1234.5) == "1,234.5");
    CHECK(formatNumber("hi", 1234567) == "12,34,567");
    CHECK(formatNumber("fa", 12) == "\u06F1\u06F2");
    CHECK(formatNumber("en", -5) == "-5");
    CHECK(formatNumber("en", -0.0001) == "0");
    CHECK(formatNumber("en", 2, {.minDecimals = 2, .maxDecimals = 2}) == "2.00");
    CHECK(formatNumber("en", 2026, {.group = false}) == "2026");
    CHECK(formatNumber("en", 0.256, {.maxDecimals = 0, .percent = true}) == "26%");
    CHECK(formatNumber("fr", 0.5, {.percent = true}) == "50\u00A0%");
    CHECK(rightToLeft("ar-EG"));
    CHECK(rightToLeft("he"));
    CHECK_FALSE(rightToLeft("ru"));
    CHECK(rightToLeft("uz-Arab"));
    CHECK_FALSE(rightToLeft("uz"));
}

TEST_CASE("messages fill in values, plurals, choices, and number styles") {
    CHECK(say("en", "Hello, {name}!", {{"name", "Ada"}}) == "Hello, Ada!");
    CHECK(say("en", "Hello, {name}!", {}) == "Hello, {name}!");
    const char* coins = "{n, plural, =0 {No coins} one {# coin} other {# coins}} left";
    CHECK(say("en", coins, {{"n", 0.0}}) == "No coins left");
    CHECK(say("en", coins, {{"n", 1.0}}) == "1 coin left");
    CHECK(say("en", coins, {{"n", 1200.0}}) == "1,200 coins left");
    const char* place = "{n, selectordinal, one {#st} two {#nd} few {#rd} other {#th}}";
    CHECK(say("en", place, {{"n", 3.0}}) == "3rd");
    CHECK(say("en", place, {{"n", 11.0}}) == "11th");
    const char* who = "{who, select, queen {Her {n, plural, one {crown} other {# crowns}}} "
                      "other {Nothing}}";
    CHECK(say("en", who, {{"who", "queen"}, {"n", 2.0}}) == "Her 2 crowns");
    CHECK(say("en", who, {{"who", "cook"}, {"n", 2.0}}) == "Nothing");
    const char* party = "{n, plural, offset:1 =1 {{who}} one {{who} and # other} "
                        "other {{who} and # others}}";
    CHECK(say("en", party, {{"n", 1.0}, {"who", "Ada"}}) == "Ada");
    CHECK(say("en", party, {{"n", 2.0}, {"who", "Ada"}}) == "Ada and 1 other");
    CHECK(say("en", party, {{"n", 4.0}, {"who", "Ada"}}) == "Ada and 3 others");
    CHECK(say("de", "{p, number, ::.00} / {y, number, ::group-off} / {q, number, percent}",
              {{"p", 1234.5}, {"y", 2026.0}, {"q", 0.75}}) == "1.234,50 / 2026 / 75\u00A0%");
    // Apostrophes only matter before a brace.
    CHECK(say("fr", "l'eau, aujourd''hui, '{x}' #", {}) == "l'eau, aujourd'hui, {x} #");
}

TEST_CASE("a message with a mistake says what it is") {
    CHECK(errorOf("Hello {name").find("name") != std::string::npos);
    CHECK(errorOf("Hello }").find("no {") != std::string::npos);
    CHECK(errorOf("{n, plural, one {x}}").find("other") != std::string::npos);
    CHECK(errorOf("{n, plural, single {x} other {y}}").find("single") != std::string::npos);
    CHECK(errorOf("{n, date}").find("date") != std::string::npos);
    CHECK(errorOf("{n, number, money}").find("money") != std::string::npos);
    CHECK(errorOf("{n, plural, other {x}").find("{") != std::string::npos);
    CHECK_FALSE(errorOf("{}").empty());
    std::string deep;
    for (int i = 0; i < 200; ++i) {
        deep += "{n, select, other {";
    }
    CHECK(errorOf(deep).find("levels") != std::string::npos);
}
