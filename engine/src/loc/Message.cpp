#include "splitter/loc/Message.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <set>

namespace splitter::loc {

namespace {

using Part = Message::Part;
using Kind = Part::Kind;

constexpr int kMaxDepth = 16;

bool isSpace(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

class Parser {
public:
    explicit Parser(std::string_view text) : m_text(text) {}

    std::string error;

    /// Reads text and {...} up to the end, or up to the brace that closes an option.
    bool parts(std::vector<Part>& out, bool inPlural, int depth) {
        if (depth > kMaxDepth) {
            return fail("too many levels of braces");
        }
        std::string words;
        const auto flush = [&] {
            if (!words.empty()) {
                Part part;
                part.text = std::move(words);
                out.push_back(std::move(part));
                words.clear();
            }
        };
        while (m_at < m_text.size()) {
            const char c = m_text[m_at];
            if (c == '\'') {
                quoted(words, inPlural);
            } else if (c == '{') {
                flush();
                ++m_at;
                Part part;
                if (!argument(part, depth)) {
                    return false;
                }
                out.push_back(std::move(part));
            } else if (c == '}') {
                if (depth == 0) {
                    return fail("a } with no { before it");
                }
                flush();
                return true;
            } else if (c == '#' && inPlural) {
                flush();
                ++m_at;
                Part part;
                part.kind = Kind::Count;
                out.push_back(std::move(part));
            } else {
                words += c;
                ++m_at;
            }
        }
        flush();
        return depth == 0 || fail("a { is never closed");
    }

private:
    bool fail(std::string_view what) {
        error = std::format("{} (at character {})", what, m_at + 1);
        return false;
    }

    void skipSpace() {
        while (m_at < m_text.size() && isSpace(m_text[m_at])) {
            ++m_at;
        }
    }

    bool accept(char c) {
        skipSpace();
        if (m_at < m_text.size() && m_text[m_at] == c) {
            ++m_at;
            return true;
        }
        return false;
    }

    /// An apostrophe: '' is one, '{...' is text up to the next one, and any other is itself.
    void quoted(std::string& words, bool inPlural) {
        const char next = m_at + 1 < m_text.size() ? m_text[m_at + 1] : '\0';
        if (next == '\'') {
            words += '\'';
            m_at += 2;
            return;
        }
        ++m_at;
        if (next != '{' && next != '}' && !(next == '#' && inPlural)) {
            words += '\'';
            return;
        }
        while (m_at < m_text.size()) {
            if (m_text[m_at] == '\'') {
                ++m_at;
                if (m_at >= m_text.size() || m_text[m_at] != '\'') {
                    return;
                }
            }
            words += m_text[m_at++];
        }
    }

    /// A word that ends at a space, comma, or brace.
    std::string word() {
        skipSpace();
        const std::size_t start = m_at;
        while (m_at < m_text.size() && !isSpace(m_text[m_at]) && m_text[m_at] != ',' &&
               m_text[m_at] != '{' && m_text[m_at] != '}') {
            ++m_at;
        }
        return std::string(m_text.substr(start, m_at - start));
    }

    /// After a {: "name}", "name, number, style}", or "name, plural, options}".
    bool argument(Part& part, int depth) {
        part.kind = Kind::Value;
        part.text = word();
        if (part.text.empty()) {
            return fail("expected a name after {");
        }
        if (accept('}')) {
            return true;
        }
        if (!accept(',')) {
            return fail("expected , or } after the name '" + part.text + "'");
        }
        const std::string type = word();
        if (type == "number") {
            return accept('}') || (accept(',') && numberStyle(part.style)) ||
                   (error.empty() && fail("expected , or } after 'number'"));
        }
        if (type == "plural") {
            part.kind = Kind::Plural;
        } else if (type == "selectordinal") {
            part.kind = Kind::Ordinal;
        } else if (type == "select") {
            part.kind = Kind::Select;
        } else {
            return fail("unknown type '" + type +
                        "': use number, plural, selectordinal, or select");
        }
        return accept(',') ? options(part, depth) : fail("expected , after '" + type + "'");
    }

    bool numberStyle(NumberStyle& style) {
        while (!accept('}')) {
            std::string token = word();
            if (token.starts_with("::")) {
                token.erase(0, 2);
            }
            if (token == "percent") {
                style.percent = true;
                style.maxDecimals = style.minDecimals;
            } else if (token == "integer") {
                style.minDecimals = style.maxDecimals = 0;
            } else if (token == "group-off") {
                style.group = false;
            } else if (token.starts_with('.') &&
                       token.find_first_not_of('#', token.find_first_not_of('0', 1)) ==
                           std::string::npos) {
                // .00 is always two decimals, .## at most two, .0# one or two.
                const auto zeros = std::count(token.begin(), token.end(), '0');
                style.minDecimals = static_cast<int>(zeros);
                style.maxDecimals = static_cast<int>(token.size()) - 1;
            } else {
                return fail("unknown number style '" + token +
                            "': use integer, percent, ::.00, or ::group-off");
            }
        }
        return true;
    }

    bool options(Part& part, int depth) {
        bool other = false;
        while (!accept('}')) {
            Part::Option option;
            option.name = word();
            if (part.kind != Kind::Select && option.name.starts_with("offset:")) {
                part.offset = std::strtod(option.name.c_str() + 7, nullptr);
                continue;
            }
            if (option.name.empty() || !accept('{')) {
                return fail("expected options such as other {...}");
            }
            if (part.kind != Kind::Select && !pluralName(option.name)) {
                return fail("'" + option.name +
                            "' is not a plural form: use zero, one, two, few, many, other, or =1");
            }
            const bool counts = part.kind != Kind::Select;
            if (!parts(option.parts, counts, depth + 1)) {
                return false;
            }
            ++m_at; // the } that ended it
            other = other || option.name == "other";
            part.options.push_back(std::move(option));
        }
        return other || fail("'" + part.text + "' needs an option named other");
    }

    static bool pluralName(std::string_view name) {
        if (name.starts_with('=')) {
            return name.size() > 1 &&
                   name.find_first_not_of("0123456789", 1) == std::string_view::npos;
        }
        return name == "zero" || name == "one" || name == "two" || name == "few" ||
               name == "many" || name == "other";
    }

    std::string_view m_text;
    std::size_t m_at = 0;
};

/// Accented look-alikes for letters, so untranslated text stands out but can still be read.
std::string disguise(std::string_view text) {
    static constexpr std::string_view from = "AaCcEeGgIiNnOoSsUuYyZz";
    static constexpr std::string_view to[] = {"Å", "å", "Ç", "ç", "É", "é", "Ĝ", "ĝ",
                                              "Î", "î", "Ñ", "ñ", "Ö", "ö", "Š", "š",
                                              "Û", "û", "Ý", "ý", "Ž", "ž"};
    std::string out;
    for (const char c : text) {
        const std::size_t at = from.find(c);
        if (at == std::string_view::npos) {
            out += c;
        } else {
            out += to[at];
        }
    }
    return out;
}

struct Formatter {
    std::string_view language;
    const Arguments& arguments;
    bool pseudo;

    [[nodiscard]] const Argument* find(std::string_view name) const {
        const auto it = std::find_if(arguments.begin(), arguments.end(),
                                     [&](const Argument& a) { return a.name == name; });
        return it != arguments.end() ? &*it : nullptr;
    }

    void write(std::string& out, const std::vector<Part>& parts, const std::string& count) const {
        for (const Part& part : parts) {
            if (part.kind == Kind::Text) {
                out += pseudo ? disguise(part.text) : part.text;
                continue;
            }
            if (part.kind == Kind::Count) {
                out += count;
                continue;
            }
            const Argument* argument = find(part.text);
            const double* number =
                argument != nullptr ? std::get_if<double>(&argument->value) : nullptr;
            const std::string* text =
                argument != nullptr ? std::get_if<std::string>(&argument->value) : nullptr;
            if (part.kind == Kind::Value) {
                if (number != nullptr) {
                    out += formatNumber(language, *number, part.style);
                } else {
                    out += text != nullptr ? *text : "{" + part.text + "}";
                }
            } else if (part.kind == Kind::Select) {
                const std::string choice = number != nullptr ? std::format("{}", *number)
                                           : text != nullptr ? *text
                                                             : std::string();
                write(out, option(part, choice).parts, count);
            } else if (number != nullptr) {
                const double rest = *number - part.offset;
                write(out, plural(part, *number, rest).parts, formatNumber(language, rest));
            } else {
                write(out, option(part, "other").parts,
                      text != nullptr ? *text : "{" + part.text + "}");
            }
        }
    }

    static const Part::Option& option(const Part& part, std::string_view name) {
        const Part::Option* other = nullptr;
        for (const Part::Option& o : part.options) {
            if (o.name == name) {
                return o;
            }
            if (o.name == "other") {
                other = &o;
            }
        }
        return *other; // the parser made sure there is one
    }

    [[nodiscard]] const Part::Option& plural(const Part& part, double number, double rest) const {
        for (const Part::Option& o : part.options) {
            if (o.name.starts_with('=') && std::strtod(o.name.c_str() + 1, nullptr) == number) {
                return o;
            }
        }
        return option(part, pluralForm(language, rest, {}, part.kind == Kind::Ordinal));
    }
};

template <typename F> void visit(const std::vector<Part>& parts, F&& f) {
    for (const Part& part : parts) {
        f(part);
        for (const Part::Option& option : part.options) {
            visit(option.parts, f);
        }
    }
}

} // namespace

std::optional<Message> Message::parse(std::string_view text, std::string* error) {
    Message message;
    Parser parser(text);
    if (!parser.parts(message.m_parts, false, 0)) {
        if (error != nullptr) {
            *error = parser.error;
        }
        return std::nullopt;
    }
    return message;
}

std::string Message::format(std::string_view language, const Arguments& arguments,
                            bool pseudo) const {
    std::string out;
    Formatter{language, arguments, pseudo}.write(out, m_parts, "#");
    if (pseudo) {
        // Translations often come out a third longer than English.
        out = "[" + out + std::string(1 + out.size() / 4, '~') + "]";
    }
    return out;
}

std::vector<std::string> Message::arguments() const {
    std::set<std::string> names;
    visit(m_parts, [&](const Part& part) {
        if (part.kind != Kind::Text && part.kind != Kind::Count) {
            names.insert(part.text);
        }
    });
    return {names.begin(), names.end()};
}

std::vector<std::string> Message::missingPlurals(std::string_view language) const {
    std::set<std::string> missing;
    visit(m_parts, [&](const Part& part) {
        if (part.kind != Kind::Plural && part.kind != Kind::Ordinal) {
            return;
        }
        for (const std::string_view form : pluralForms(language, part.kind == Kind::Ordinal)) {
            const bool there = std::any_of(part.options.begin(), part.options.end(),
                                           [&](const Part::Option& o) { return o.name == form; });
            if (!there) {
                missing.emplace(form);
            }
        }
    });
    return {missing.begin(), missing.end()};
}

} // namespace splitter::loc
