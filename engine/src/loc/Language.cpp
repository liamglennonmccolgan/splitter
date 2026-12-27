#include "splitter/loc/Language.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <iterator>
#include <span>

namespace splitter::loc {

namespace {

struct PluralRow {
    std::string_view code;
    /// CLDR's rules, "form: condition; form: condition". Whatever fits none is "other".
    std::string_view rules;
};

struct NumberRow {
    std::string_view code;
    std::string_view decimal;
    std::string_view group;
    std::string_view minus;
    std::string_view beforePercent;
    std::string_view afterPercent;
    int firstGroup;       ///< digits in the group next to the decimals
    int otherGroups;      ///< digits in the others (2 in Hindi: 12,34,567)
    int minGroupedDigits; ///< digits there must be before the first separator to write any
    char32_t zero;
};

#include "loc/generated/LanguageData.inl"

/// The row for a language, or for the nearest one that has a row, or nullptr.
template <typename Row> const Row* find(std::span<const Row> rows, std::string_view code) {
    const auto exact = [&](std::string_view c) -> const Row* {
        const auto it =
            std::lower_bound(rows.begin(), rows.end(), c,
                             [](const Row& row, std::string_view v) { return row.code < v; });
        return it != rows.end() && it->code == c ? &*it : nullptr;
    };
    if (const Row* row = exact(code)) {
        return row;
    }
    for (const std::string& c : fallbackCodes(code)) {
        if (const Row* row = exact(c)) {
            return row;
        }
    }
    return nullptr;
}

const NumberRow& numberRow(std::string_view code) {
    static constexpr NumberRow plain{"", ".", ",", "-", "", "%", 3, 3, 1, U'0'};
    const NumberRow* row = find(std::span<const NumberRow>(kNumberFormats), code);
    return row != nullptr ? *row : plain;
}

std::string_view trim(std::string_view s) {
    while (!s.empty() && s.front() == ' ') {
        s.remove_prefix(1);
    }
    while (!s.empty() && s.back() == ' ') {
        s.remove_suffix(1);
    }
    return s;
}

/// Takes the text up to the next `separator` off the front of `rest`.
std::string_view take(std::string_view& rest, std::string_view separator) {
    const std::size_t at = rest.find(separator);
    const std::string_view head = rest.substr(0, at);
    rest = at == std::string_view::npos ? std::string_view{} : rest.substr(at + separator.size());
    return trim(head);
}

double toNumber(std::string_view digits) {
    double value = 0.0;
    for (const char c : digits) {
        if (c >= '0' && c <= '9') {
            value = value * 10.0 + (c - '0');
        }
    }
    return value;
}

/// The digits of |value| in the style, with '.' for the decimals: "1234.50".
std::string plainDigits(double value, const NumberStyle& style) {
    const int most = std::clamp(std::max(style.maxDecimals, style.minDecimals), 0, 15);
    const int least = std::clamp(style.minDecimals, 0, most);
    std::string digits = std::format("{:.{}f}", std::abs(value), most);
    for (int extra = most - least; extra > 0 && digits.back() == '0'; --extra) {
        digits.pop_back();
    }
    if (digits.back() == '.') {
        digits.pop_back();
    }
    return digits;
}

/// The values CLDR's rules are written with, named by the letters they use.
struct Operands {
    double n = 0.0; ///< the number
    double i = 0.0; ///< its whole part
    double v = 0.0; ///< how many decimals are shown
    double w = 0.0; ///< and without trailing zeros
    double f = 0.0; ///< the decimals shown, as a number
    double t = 0.0; ///< and without trailing zeros

    explicit Operands(std::string_view digits) {
        const std::string_view whole = take(digits, ".");
        i = toNumber(whole);
        f = toNumber(digits);
        v = static_cast<double>(digits.size());
        n = i + f / std::pow(10.0, v);
        while (!digits.empty() && digits.back() == '0') {
            digits.remove_suffix(1);
        }
        t = toNumber(digits);
        w = static_cast<double>(digits.size());
    }

    [[nodiscard]] double operator[](char name) const {
        switch (name) {
        case 'n':
            return n;
        case 'i':
            return i;
        case 'v':
            return v;
        case 'w':
            return w;
        case 'f':
            return f;
        case 't':
            return t;
        default:
            return 0.0; // c and e: the exponent of "1.2 million", which nothing here writes
        }
    }
};

/// One comparison: "i % 100 != 12..14", "n = 1,3".
bool relationHolds(std::string_view relation, const Operands& operands) {
    const bool negated = relation.find("!=") != std::string_view::npos;
    std::string_view ranges = relation;
    std::string_view left = take(ranges, negated ? "!=" : "=");
    double value = operands[take(left, "%").front()];
    if (!left.empty()) {
        value = std::fmod(value, toNumber(left));
    }
    bool found = false;
    while (!ranges.empty() && !found) {
        std::string_view range = take(ranges, ",");
        const double low = toNumber(take(range, ".."));
        const double high = range.empty() ? low : toNumber(range);
        found = value >= low && value <= high && value == std::floor(value);
    }
    return found != negated;
}

bool conditionHolds(std::string_view condition, const Operands& operands) {
    while (!condition.empty()) {
        std::string_view all = take(condition, " or ");
        bool holds = true;
        while (!all.empty() && holds) {
            holds = relationHolds(take(all, " and "), operands);
        }
        if (holds) {
            return true;
        }
    }
    return false;
}

std::string_view pluralRules(std::string_view code, bool ordinal) {
    const PluralRow* row = find(ordinal ? std::span<const PluralRow>(kOrdinalRules)
                                        : std::span<const PluralRow>(kCardinalRules),
                                code);
    return row != nullptr ? row->rules : std::string_view{};
}

void appendUtf8(std::string& out, char32_t c) {
    if (c < 0x80) {
        out += static_cast<char>(c);
        return;
    }
    const auto tail = [&](int shift) { out += static_cast<char>(0x80 | ((c >> shift) & 0x3F)); };
    if (c < 0x800) {
        out += static_cast<char>(0xC0 | (c >> 6));
    } else if (c < 0x10000) {
        out += static_cast<char>(0xE0 | (c >> 12));
        tail(6);
    } else {
        out += static_cast<char>(0xF0 | (c >> 18));
        tail(12);
        tail(6);
    }
    tail(0);
}

char lower(char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

char upper(char c) {
    return c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
}

std::string_view languageOf(std::string_view code) {
    return code.substr(0, code.find('-'));
}

/// The writing system a code names ("Hant"), or nothing.
std::string_view scriptOf(std::string_view code) {
    const std::size_t dash = code.find('-');
    if (dash == std::string_view::npos) {
        return {};
    }
    const std::string_view next = languageOf(code.substr(dash + 1));
    return next.size() == 4 ? next : std::string_view{};
}

} // namespace

std::string normalizeCode(std::string_view code) {
    code = code.substr(0, code.find_first_of(".@")); // "fr_FR.UTF-8"
    std::string out;
    std::size_t part = 0;
    while (!code.empty()) {
        const std::size_t end = std::min(code.find_first_of("-_"), code.size());
        std::string piece(code.substr(0, end));
        code.remove_prefix(std::min(end + 1, code.size()));
        std::transform(piece.begin(), piece.end(), piece.begin(), lower);
        if (part > 0 && piece.size() == 2) {
            std::transform(piece.begin(), piece.end(), piece.begin(), upper); // a region
        } else if (part > 0 && piece.size() == 4) {
            piece[0] = upper(piece[0]); // a writing system
        }
        out += (part++ > 0 ? "-" : "") + piece;
    }
    return out;
}

std::vector<std::string> fallbackCodes(std::string_view code) {
    std::vector<std::string> out;
    const auto add = [&out](std::string c) {
        if (!c.empty() && std::find(out.begin(), out.end(), c) == out.end()) {
            out.push_back(std::move(c));
        }
    };
    std::string c = normalizeCode(code);
    const std::string language(languageOf(c));
    const std::string region = c.size() > language.size() ? c.substr(c.rfind('-') + 1) : "";
    const bool regional = region.size() == 2;
    add(c);
    while (c.rfind('-') != std::string::npos && c.rfind('-') > language.size()) {
        c.resize(c.rfind('-'));
        add(c);
    }
    if (language == "zh" && scriptOf(code).empty() && regional) {
        const bool traditional = region == "TW" || region == "HK" || region == "MO";
        add(traditional ? "zh-Hant" : "zh-Hans");
    }
    if (language == "es" && regional && region != "ES" && region != "GQ" && region != "PH") {
        add("es-419"); // Latin American Spanish
    }
    add(language);
    // Codes that changed, or that stand for the same thing.
    static constexpr std::string_view same[][2] = {{"nb", "no"}, {"no", "nb"}, {"nn", "no"},
                                                   {"iw", "he"}, {"in", "id"}, {"tl", "fil"}};
    for (const auto& [from, to] : same) {
        if (language == from) {
            add(std::string(to));
        }
    }
    return out;
}

std::optional<std::size_t> bestMatch(std::string_view wanted,
                                     const std::vector<std::string>& available) {
    const std::vector<std::string> codes = fallbackCodes(wanted);
    for (const std::string& code : codes) {
        const auto it = std::find(available.begin(), available.end(), code);
        if (it != available.end()) {
            return static_cast<std::size_t>(it - available.begin());
        }
    }
    // Any variant is closer than another language: Brazilian Portuguese for a Portuguese player.
    for (const std::string& code : codes) {
        for (std::size_t i = 0; i < available.size(); ++i) {
            if (languageOf(available[i]) == languageOf(code)) {
                return i;
            }
        }
    }
    return std::nullopt;
}

bool rightToLeft(std::string_view code) {
    const std::string normal = normalizeCode(code);
    if (const std::string_view script = scriptOf(normal); !script.empty()) {
        return std::find(std::begin(kRightToLeftScripts), std::end(kRightToLeftScripts), script) !=
               std::end(kRightToLeftScripts);
    }
    return std::find(std::begin(kRightToLeftLanguages), std::end(kRightToLeftLanguages),
                     languageOf(normal)) != std::end(kRightToLeftLanguages);
}

std::string formatNumber(std::string_view code, double value, const NumberStyle& style) {
    if (std::isnan(value)) {
        return "NaN";
    }
    const NumberRow& row = numberRow(code);
    if (std::isinf(value)) {
        return (value < 0.0 ? std::string(row.minus) : std::string()) + "\u221E";
    }
    const std::string digits = plainDigits(style.percent ? value * 100.0 : value, style);
    const std::size_t whole = std::min(digits.find('.'), digits.size());
    const bool negative = value < 0.0 && digits.find_first_not_of("0.") != std::string::npos;
    const bool grouped = style.group && row.firstGroup > 0 &&
                         whole >= static_cast<std::size_t>(row.firstGroup + row.minGroupedDigits);
    std::string out;
    if (negative) {
        out += row.minus;
    }
    if (style.percent) {
        out += row.beforePercent;
    }
    for (std::size_t i = 0; i < digits.size(); ++i) {
        if (i == whole) {
            out += row.decimal;
            continue;
        }
        if (grouped && i > 0 && i < whole) {
            const auto left = static_cast<int>(whole - i); // digits still to come
            if (left >= row.firstGroup && (left - row.firstGroup) % row.otherGroups == 0) {
                out += row.group;
            }
        }
        appendUtf8(out, row.zero + static_cast<char32_t>(digits[i] - '0'));
    }
    if (style.percent) {
        out += row.afterPercent;
    }
    return out;
}

std::string_view pluralForm(std::string_view code, double value, const NumberStyle& style,
                            bool ordinal) {
    std::string_view rules = pluralRules(code, ordinal);
    if (rules.empty() || !std::isfinite(value)) {
        return "other";
    }
    const Operands operands(plainDigits(style.percent ? value * 100.0 : value, style));
    while (!rules.empty()) {
        std::string_view condition = take(rules, ";");
        const std::string_view form = take(condition, ":");
        if (conditionHolds(condition, operands)) {
            return form;
        }
    }
    return "other";
}

std::vector<std::string_view> pluralForms(std::string_view code, bool ordinal) {
    // Asking about real numbers leaves out forms for things like exact millions.
    std::vector<std::string_view> forms;
    for (int n = 0; n <= 200; ++n) {
        const std::string_view form = pluralForm(code, n, {}, ordinal);
        if (form != "other" && std::find(forms.begin(), forms.end(), form) == forms.end()) {
            forms.push_back(form);
        }
    }
    forms.emplace_back("other");
    return forms;
}

} // namespace splitter::loc
