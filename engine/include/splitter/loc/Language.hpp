#pragma once
// What the engine knows about each language: plural forms, how numbers are written, and which way
// text runs. The data is Unicode's CLDR (tools/make_language_data.py).
//
// Languages are named by BCP 47 codes: "fr", "pt-BR", "zh-Hant".

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter::loc {

/// The usual spelling of a language code: "PT_br" and "pt_BR.UTF-8" become "pt-BR".
std::string normalizeCode(std::string_view code);

/// The codes to try for a language, best first: "es-MX" gives "es-MX", "es-419", "es".
std::vector<std::string> fallbackCodes(std::string_view code);

/// The one of `available` that suits somebody who asked for `wanted`: the same language, or a
/// variant of it. nullopt if there is none.
std::optional<std::size_t> bestMatch(std::string_view wanted,
                                     const std::vector<std::string>& available);

/// True for languages written from right to left, such as Arabic and Hebrew.
bool rightToLeft(std::string_view code);

struct NumberStyle {
    int minDecimals = 0;
    int maxDecimals = 3;
    /// Separators between thousands (or whatever the language groups by).
    bool group = true;
    /// Shows 0.25 as 25%.
    bool percent = false;
};

/// A number as the language writes it: 1234.5 is "1,234.5" in English, "1.234,5" in German.
std::string formatNumber(std::string_view code, double value, const NumberStyle& style = {});

/// The plural form a number takes: "zero", "one", "two", "few", "many", or "other". It depends on
/// the decimals shown ("1 star", but "1.0 stars"), so it takes the number's style. `ordinal`
/// asks about 1st, 2nd, 3rd instead.
std::string_view pluralForm(std::string_view code, double value, const NumberStyle& style = {},
                            bool ordinal = false);

/// The plural forms that everyday whole numbers take in a language, and "other", which is last.
/// English has "one" and "other".
std::vector<std::string_view> pluralForms(std::string_view code, bool ordinal = false);

} // namespace splitter::loc
