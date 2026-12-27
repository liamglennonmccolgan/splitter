#include "splitter/loc/Localization.hpp"

#include "splitter/assets/AssetManager.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/platform/FileSystem.hpp"
#include "json/Json.hpp"

#include <algorithm>
#include <format>
#include <set>
#include <unordered_map>
#include <utility>

namespace splitter {

namespace {

struct KeyHash {
    using is_transparent = void;
    std::size_t operator()(std::string_view key) const {
        return std::hash<std::string_view>{}(key);
    }
};
using Texts = std::unordered_map<std::string, loc::Message, KeyHash, std::equal_to<>>;
using Replacements = std::map<std::string, std::string, std::less<>>;

struct Language {
    LanguageInfo info;
    std::string fallback;
    std::vector<std::string> fonts;
    Replacements assets;
    std::vector<std::string> files; ///< asset paths; the first may set more than texts
};

/// The language a file in the folder belongs to: "fr.json" and "fr/quests.json" are French.
std::optional<std::string> codeOf(std::string_view file) {
    if (!file.ends_with(".json")) {
        return std::nullopt;
    }
    const std::size_t slash = file.find('/');
    if (slash == std::string_view::npos) {
        return loc::normalizeCode(file.substr(0, file.size() - 5));
    }
    if (file.find('/', slash + 1) != std::string_view::npos) {
        return std::nullopt; // deeper folders are for the language's other assets
    }
    return loc::normalizeCode(file.substr(0, slash));
}

void addTexts(const json::Value& value, const std::string& prefix, const std::string& path,
              Texts& texts) {
    for (const auto& [name, child] : value.items()) {
        const std::string key = prefix + name;
        if (child.is_object()) {
            addTexts(child, key + ".", path, texts);
            continue;
        }
        if (!child.is_string()) {
            log::error("{}: '{}' must be text", path, key);
            continue;
        }
        std::string error;
        auto message = loc::Message::parse(child.get_ref<const std::string&>(), &error);
        if (!message) {
            log::error("{}: '{}': {}", path, key, error);
            continue;
        }
        if (!texts.emplace(key, std::move(*message)).second) {
            log::warn("{}: '{}' is there already, in this file or another of the language", path,
                      key);
        }
    }
}

/// Reads one file of a language: what it says about the language, its texts, or both. Mistakes
/// outside the texts are reported with the first. False if it cannot be used at all.
bool readFile(const AssetManager& assets, const std::string& path, Language* language,
              Texts* texts) {
    const auto text = assets.readText(path);
    std::string error;
    const auto root = text ? json::parse(*text, &error) : std::nullopt;
    if (!root || !root->is_object()) {
        if (text && language != nullptr) {
            log::error("{}: {}", path, root ? "expected {\"text\": {...}}" : error);
        }
        return false;
    }
    const auto wrong = [&](std::string_view key, std::string_view expected) {
        if (language != nullptr) {
            log::error("{}: \"{}\" must be {}", path, key, expected);
        }
        return false;
    };
    for (const auto& [key, value] : root->items()) {
        if (key == "text") {
            if (!value.is_object()) {
                return wrong(key, "an object of texts");
            }
            if (texts != nullptr) {
                addTexts(value, "", path, *texts);
            }
        } else if (key == "name" || key == "fallback" || key == "direction") {
            if (!value.is_string()) {
                return wrong(key, "text");
            }
            const std::string word = value.get<std::string>();
            if (key == "direction" && word != "ltr" && word != "rtl") {
                return wrong(key, "\"ltr\" or \"rtl\"");
            }
            if (language != nullptr && key == "name") {
                language->info.name = word;
            } else if (language != nullptr && key == "fallback") {
                language->fallback = loc::normalizeCode(word);
            } else if (language != nullptr) {
                language->info.rightToLeft = word == "rtl";
            }
        } else if (key == "fonts") {
            const auto isText = [](const json::Value& v) { return v.is_string(); };
            if (!value.is_array() || !std::all_of(value.begin(), value.end(), isText)) {
                return wrong(key, "a list of font files");
            }
            for (const json::Value& font : value) {
                if (language != nullptr) {
                    language->fonts.push_back(font.get<std::string>());
                }
            }
        } else if (key == "assets") {
            const auto isText = [](const json::Value& v) { return v.is_string(); };
            if (!value.is_object() || !std::all_of(value.begin(), value.end(), isText)) {
                return wrong(key, "an object of asset paths");
            }
            for (const auto& [from, to] : value.items()) {
                if (language != nullptr) {
                    language->assets[from] = to.get<std::string>();
                }
            }
        } else if (language != nullptr) {
            log::warn("{}: unknown setting \"{}\"; texts belong under \"text\"", path, key);
        }
    }
    return true;
}

} // namespace

struct Localization::Impl {
    /// A language whose texts are in use.
    struct Active {
        const Language* language = nullptr;
        std::shared_ptr<const Texts> texts;
    };
    using Stamp = std::vector<std::pair<std::string, std::int64_t>>;

    const AssetManager& assets;
    std::string folder;
    std::string wantedSource;
    std::string source;
    std::string current;
    bool pseudo = false;
    std::vector<Language> languages;
    std::vector<LanguageInfo> infos;
    /// Where to look for a text, in order.
    std::vector<Active> chain;
    std::vector<std::string> fonts;
    std::vector<std::string> otherFonts;
    Replacements replacements;
    Stamp stamp;
    std::uint64_t version = 0;
    mutable std::set<std::string, std::less<>> reported;

    explicit Impl(const AssetManager& a) : assets(a) {}

    /// The folder's files and when each was last written.
    [[nodiscard]] Stamp readStamp() const {
        Stamp now;
        for (std::string& file : fs::listFiles(assets.resolve(folder))) {
            if (codeOf(file)) {
                const auto time = fs::lastWriteTime(assets.resolve(folder + "/" + file));
                now.emplace_back(std::move(file), time.value_or(0));
            }
        }
        return now;
    }

    [[nodiscard]] const Language* language(std::string_view code) const {
        const auto it = std::find_if(languages.begin(), languages.end(),
                                     [&](const Language& l) { return l.info.code == code; });
        return it != languages.end() ? &*it : nullptr;
    }

    [[nodiscard]] std::shared_ptr<const Texts> readTexts(const Language& language) const {
        auto texts = std::make_shared<Texts>();
        for (const std::string& file : language.files) {
            readFile(assets, file, nullptr, texts.get());
        }
        return texts;
    }

    /// Reads what there is to know about each language, but no texts.
    void readLanguages() {
        std::map<std::string, Language> found;
        std::vector<std::string> broken;
        for (const auto& [file, time] : stamp) {
            const std::string code = *codeOf(file);
            Language& l = found[code];
            if (l.files.empty()) {
                l.info = {code, code, loc::rightToLeft(code)};
            }
            const std::string path = folder + "/" + file;
            if (readFile(assets, path, &l, nullptr)) {
                l.files.push_back(path);
            } else if (language(code) != nullptr) {
                broken.push_back(code);
            }
        }
        for (const std::string& code : broken) {
            found[code] = *language(code); // as it was, until the file is right again
        }
        std::vector<Language> next;
        for (auto& [code, l] : found) {
            if (!l.files.empty()) {
                next.push_back(std::move(l));
            }
        }
        languages = std::move(next);
        infos.clear();
        for (const Language& l : languages) {
            infos.push_back(l.info);
        }
        source.clear();
        if (!languages.empty()) {
            const auto match = loc::bestMatch(wantedSource, codes());
            source = languages[match.value_or(0)].info.code;
            if (!match) {
                log::warn("{}: no file for the source language '{}'; using '{}'", folder,
                          wantedSource, source);
            }
        }
    }

    [[nodiscard]] std::vector<std::string> codes() const {
        std::vector<std::string> out;
        for (const Language& l : languages) {
            out.push_back(l.info.code);
        }
        return out;
    }

    /// The languages to look for a text in, starting with `code`.
    [[nodiscard]] std::vector<const Language*> chainOf(const std::string& code) const {
        std::vector<const Language*> out;
        const auto add = [&](std::string_view c) {
            const Language* l = language(c);
            const bool fresh = l != nullptr && std::find(out.begin(), out.end(), l) == out.end();
            if (fresh) {
                out.push_back(l);
            }
            return fresh;
        };
        for (const Language* l = add(code) ? out.back() : nullptr;
             l != nullptr && !l->fallback.empty();) {
            l = add(l->fallback) ? out.back() : nullptr;
        }
        for (const std::string& c : loc::fallbackCodes(code)) {
            add(c);
        }
        add(source);
        return out;
    }

    /// Goes to `current`, with its texts, fonts, and assets.
    void activate(bool reread) {
        std::vector<Active> next;
        for (const Language* l : chainOf(current)) {
            const auto had = std::find_if(chain.begin(), chain.end(), [&](const Active& a) {
                return a.language != nullptr && a.language->info.code == l->info.code;
            });
            next.push_back({l, !reread && had != chain.end() ? had->texts : readTexts(*l)});
        }
        chain = std::move(next);
        const auto addNew = [](std::vector<std::string>& to, const std::vector<std::string>& more,
                               const std::vector<std::string>& except) {
            for (const std::string& f : more) {
                if (std::find(to.begin(), to.end(), f) == to.end() &&
                    std::find(except.begin(), except.end(), f) == except.end()) {
                    to.push_back(f);
                }
            }
        };
        fonts.clear();
        otherFonts.clear();
        replacements.clear();
        for (const Active& a : chain) {
            addNew(fonts, a.language->fonts, {});
            replacements.insert(a.language->assets.begin(), a.language->assets.end());
        }
        for (const Language& l : languages) {
            addNew(otherFonts, l.fonts, fonts);
        }
        reported.clear();
        ++version;
    }
};

Localization::Localization(const AssetManager& assets) : m_impl(std::make_unique<Impl>(assets)) {}

Localization::~Localization() = default;

bool Localization::load(std::string_view folder, std::string_view source) {
    Impl& s = *m_impl;
    s.folder = folder;
    s.wantedSource = loc::normalizeCode(source);
    s.languages.clear();
    s.chain.clear();
    s.pseudo = false;
    s.stamp = s.readStamp();
    s.readLanguages();
    s.current = s.source;
    s.activate(true);
    return !s.languages.empty();
}

bool Localization::reloadChanged() {
    Impl& s = *m_impl;
    if (s.folder.empty()) {
        return false;
    }
    auto now = s.readStamp();
    if (now == s.stamp) {
        return false;
    }
    s.stamp = std::move(now);
    // The active languages point into the list that is about to be replaced.
    std::vector<std::pair<std::string, std::shared_ptr<const Texts>>> before;
    for (const Impl::Active& a : s.chain) {
        before.emplace_back(a.language->info.code, a.texts);
    }
    s.chain.clear();
    s.readLanguages();
    if (s.language(s.current) == nullptr) {
        s.current = s.source;
    }
    s.activate(true);
    for (Impl::Active& a : s.chain) {
        const auto had = std::find_if(before.begin(), before.end(), [&](const auto& b) {
            return b.first == a.language->info.code;
        });
        if (a.texts->empty() && had != before.end()) {
            a.texts = had->second; // the file has a mistake in it, or is half written
        }
    }
    log::info("Reloaded the translations in '{}'", s.folder);
    return true;
}

const std::vector<LanguageInfo>& Localization::languages() const {
    return m_impl->infos;
}

bool Localization::setLanguage(std::string_view code) {
    Impl& s = *m_impl;
    if (s.languages.empty()) {
        return false;
    }
    const bool pseudo = loc::normalizeCode(code) == loc::normalizeCode(kPseudoLanguage);
    std::string next = s.source;
    if (!pseudo) {
        const auto match = loc::bestMatch(code, s.codes());
        if (!match) {
            return false;
        }
        next = s.languages[*match].info.code;
    }
    if (next != s.current || pseudo != s.pseudo) {
        s.current = std::move(next);
        s.pseudo = pseudo;
        s.activate(false);
    }
    return true;
}

const std::string& Localization::language() const {
    static const std::string pseudo(kPseudoLanguage);
    return m_impl->pseudo ? pseudo : m_impl->current;
}

const std::string& Localization::sourceLanguage() const {
    return m_impl->source;
}

bool Localization::rightToLeft() const {
    return !m_impl->chain.empty() && m_impl->chain.front().language->info.rightToLeft;
}

std::optional<std::string> Localization::find(std::string_view key,
                                              const loc::Arguments& arguments) const {
    for (const Impl::Active& a : m_impl->chain) {
        if (const auto it = a.texts->find(key); it != a.texts->end()) {
            return it->second.format(a.language->info.code, arguments, m_impl->pseudo);
        }
    }
    return std::nullopt;
}

std::string Localization::text(std::string_view key, const loc::Arguments& arguments) const {
    if (auto found = find(key, arguments)) {
        return std::move(*found);
    }
    if (m_impl->reported.emplace(key).second) {
        log::warn("No text for '{}' (playing in '{}')", key, language());
    }
    return std::string(key);
}

std::string Localization::number(double value, const loc::NumberStyle& style) const {
    return loc::formatNumber(m_impl->current, value, style);
}

std::uint64_t Localization::version() const {
    return m_impl->version;
}

const std::vector<std::string>& Localization::fonts() const {
    return m_impl->fonts;
}

const std::vector<std::string>& Localization::otherFonts() const {
    return m_impl->otherFonts;
}

const Replacements& Localization::assets() const {
    return m_impl->replacements;
}

std::vector<TranslationProblem> Localization::check() const {
    const Impl& s = *m_impl;
    std::vector<TranslationProblem> problems;
    const Language* source = s.language(s.source);
    if (source == nullptr) {
        return problems;
    }
    const auto sourceTexts = s.readTexts(*source);
    const auto sorted = [](const Texts& texts) {
        std::set<std::string> keys;
        for (const auto& [key, message] : texts) {
            keys.insert(key);
        }
        return keys;
    };
    const auto list = [](const std::vector<std::string>& names) {
        std::string out;
        for (const std::string& name : names) {
            out += (out.empty() ? "" : ", ") + name;
        }
        return out.empty() ? std::string("none") : out;
    };
    for (const Language& language : s.languages) {
        const std::string& code = language.info.code;
        const auto texts = &language == source ? sourceTexts : s.readTexts(language);
        // A regional variant, or one with a fallback, need only hold what differs.
        const std::vector<std::string> forms = loc::fallbackCodes(code);
        const bool ofSource = std::find(forms.begin(), forms.end(), s.source) != forms.end();
        std::vector<std::shared_ptr<const Texts>> wider;
        for (const Language* l : s.chainOf(code)) {
            if (l != &language && l != source) {
                wider.push_back(s.readTexts(*l));
            }
        }
        for (const std::string& key : sorted(*sourceTexts)) {
            const bool there = ofSource || texts->contains(key) ||
                               std::any_of(wider.begin(), wider.end(),
                                           [&](const auto& w) { return w->contains(key); });
            if (!there) {
                problems.push_back({code, key, "not translated"});
            }
        }
        for (const std::string& key : sorted(*texts)) {
            const loc::Message& message = texts->find(key)->second;
            const auto original = sourceTexts->find(key);
            if (original == sourceTexts->end()) {
                problems.push_back({code, key, "not in the source language"});
            } else if (message.arguments() != original->second.arguments()) {
                problems.push_back(
                    {code, key,
                     std::format("takes {}, but the source takes {}", list(message.arguments()),
                                 list(original->second.arguments()))});
            }
            if (const auto missing = message.missingPlurals(code); !missing.empty()) {
                problems.push_back({code, key, "has no plural form for " + list(missing)});
            }
        }
    }
    return problems;
}

std::size_t Localization::logProblems() const {
    const std::vector<TranslationProblem> problems = check();
    for (const TranslationProblem& p : problems) {
        log::warn("{} '{}': {}", p.language, p.key, p.what);
    }
    log::info("{} problems in the texts of {} languages", problems.size(), languages().size());
    return problems.size();
}

} // namespace splitter
