#pragma once

#include "splitter/loc/Language.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace splitter::loc {

/// A value to put into a message: a number, which is written as the language writes numbers, or
/// text, which is put in as it is.
struct Argument {
    std::string name;
    std::variant<double, std::string> value;
};
using Arguments = std::vector<Argument>;

/// A translated text with places for values, in ICU MessageFormat, the format that translators
/// and their tools know:
///
///     Welcome back, {name}!
///     {count, plural, =0 {No coins} one {# coin} other {# coins}}
///     {place, selectordinal, one {#st} two {#nd} few {#rd} other {#th}}
///     {who, select, king {His Majesty} queen {Her Majesty} other {My friend}}
///     {ratio, number, percent}   {price, number, ::.00}   {year, number, ::group-off}
///
/// Which plural forms there are depends on the language (see pluralForms). `#` is the number
/// itself. An apostrophe before a brace makes the brace ordinary text, up to the next apostrophe:
/// '{'. Elsewhere apostrophes need no care.
class Message {
public:
    /// nullopt, with `error` saying what is wrong and where, if the text cannot be read.
    static std::optional<Message> parse(std::string_view text, std::string* error = nullptr);

    /// Fills in the values. One that was not given shows as its name in braces. `pseudo` disguises
    /// the text itself (see Localization::kPseudoLanguage).
    [[nodiscard]] std::string format(std::string_view language, const Arguments& arguments = {},
                                     bool pseudo = false) const;

    /// The names of the values it takes, sorted.
    [[nodiscard]] std::vector<std::string> arguments() const;

    /// The plural forms of `language` that some plural in the message leaves to "other".
    [[nodiscard]] std::vector<std::string> missingPlurals(std::string_view language) const;

    struct Part {
        enum class Kind { Text, Value, Count, Plural, Ordinal, Select };
        struct Option {
            std::string name; ///< "one", "=0", "queen"
            std::vector<Part> parts;
        };
        Kind kind = Kind::Text;
        /// The words of a Text, or the name of the value.
        std::string text;
        NumberStyle style;
        double offset = 0.0; ///< taken off the number of a plural, except for "=1" options
        std::vector<Option> options;
    };

private:
    std::vector<Part> m_parts;
};

} // namespace splitter::loc
