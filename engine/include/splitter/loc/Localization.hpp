#pragma once

#include "splitter/loc/Message.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class AssetManager;

/// A language a game can be played in.
struct LanguageInfo {
    std::string code; ///< "pt-BR": the name of its file
    std::string name; ///< what its speakers call it, for a menu: "Português (Brasil)"
    bool rightToLeft = false;
};

/// Something a translator still has to look at (see Localization::check).
struct TranslationProblem {
    std::string language;
    std::string key;
    std::string what;
};

/// A game's texts in every language it has, one file each, `locales/<code>.json`:
///
///     {
///       "name": "Français",
///       "fonts": ["fonts/extra.ttf"],                       for letters the usual fonts lack
///       "assets": {"textures/sign.png": "textures/sign.fr.png"},   used in place of the first
///       "text": {
///         "menu": {"resume": "Reprendre", "quit": "Quitter"},
///         "coins": "{count, plural, one {# pièce} other {# pièces}}"
///       }
///     }
///
/// Texts are found by key, with a dot for each level: "menu.resume". They are messages (see
/// loc::Message). A large game can split a language over more files, `locales/<code>/*.json`,
/// whose texts are added to these. "name", "fonts", "assets", "direction" ("ltr" or "rtl", known
/// for most languages), and "fallback" (another language to look in for texts that this one lacks)
/// are optional.
///
/// A text that a language lacks comes from its fallback, then a wider form of the language ("pt"
/// for "pt-BR"), then the source language, the one the game is written in. Only the languages in
/// use keep their texts in memory.
class Localization {
public:
    /// A language that is always there, for testing: the source language with accents, and a third
    /// longer. Plain text on screen is text nobody can translate; cut-off text needs more room.
    static constexpr std::string_view kPseudoLanguage = "en-XA";

    explicit Localization(const AssetManager& assets);
    ~Localization();
    Localization(const Localization&) = delete;
    Localization& operator=(const Localization&) = delete;

    /// Reads the languages in a folder of the game's assets and starts in the source language
    /// (the first by code if there is no such file). False if the folder has none.
    bool load(std::string_view folder, std::string_view source);
    /// Reads files again that changed on disk since, and finds new ones. A file with a mistake is
    /// reported, and the language stays as it was. True if anything changed.
    bool reloadChanged();

    /// The languages there are, in order of code. The pseudo language is not listed.
    [[nodiscard]] const std::vector<LanguageInfo>& languages() const;
    /// Changes the language to `code` or the nearest to it ("fr" for "fr-CA"). False, and no
    /// change, if there is nothing near.
    bool setLanguage(std::string_view code);
    /// The language in use. Empty if the game has none.
    [[nodiscard]] const std::string& language() const;
    [[nodiscard]] const std::string& sourceLanguage() const;
    [[nodiscard]] bool rightToLeft() const;

    /// The text for a key, with its values filled in, or nullopt if no language in use has it.
    [[nodiscard]] std::optional<std::string> find(std::string_view key,
                                                  const loc::Arguments& arguments = {}) const;
    /// The same, but the key itself for a text that is missing (which is logged, once).
    [[nodiscard]] std::string text(std::string_view key,
                                   const loc::Arguments& arguments = {}) const;
    /// A number as the language in use writes it.
    [[nodiscard]] std::string number(double value, const loc::NumberStyle& style = {}) const;

    /// Goes up whenever texts, fonts, or replaced assets may have changed.
    [[nodiscard]] std::uint64_t version() const;
    /// Fonts for letters that a text's own font lacks, best first: those of the language in use.
    [[nodiscard]] const std::vector<std::string>& fonts() const;
    /// Those of the other languages, which a list of languages to choose from needs.
    [[nodiscard]] const std::vector<std::string>& otherFonts() const;
    /// Assets to use in place of others in this language (see AssetManager::setReplacements).
    [[nodiscard]] const std::map<std::string, std::string, std::less<>>& assets() const;

    /// Compares every language with the source: texts missing or left over, values that differ,
    /// and plural forms that the language needs but a text lacks.
    [[nodiscard]] std::vector<TranslationProblem> check() const;
    /// Logs what check() finds, and returns how much it is.
    std::size_t logProblems() const;

private:
    struct Impl;
    std::unique_ptr<Impl> m_impl;
};

} // namespace splitter
