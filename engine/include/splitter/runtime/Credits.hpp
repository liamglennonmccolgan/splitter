#pragma once

#include "splitter/core/Licenses.hpp"

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

/// A heading and its lines on the credits screen ("Design" / "Ada", "Grace").
struct CreditSection {
    std::string heading;
    std::vector<std::string> lines;
};

/// A license notice for something the game itself bundles (a font, art, music),
/// declared in game.json. Same fields as LicenseNotice, but owning.
struct CreditLicense {
    std::string name;
    std::string version;
    std::string license;
    std::string url;
    std::string credit;
    std::string text;

    [[nodiscard]] LicenseNotice view() const { return {name, version, license, url, credit, text}; }
};

/// What a game adds to its credits, from the "credits" and "licenses" keys of game.json.
struct GameCredits {
    std::vector<CreditSection> sections;
    std::vector<CreditLicense> licenses;
};

/// The asset path that Game serves the generated credits document at. A
/// UiDocument with this path shows the same screen inside a game's own scene.
inline constexpr std::string_view kCreditsDocument = "splitter/credits.rml";
/// Id of the credits screen's Back button.
inline constexpr std::string_view kCreditsCloseId = "credits-close";

/// The game's own notices, then every notice linked into the program.
[[nodiscard]] std::vector<LicenseNotice> creditNotices(const GameCredits& credits);

/// The credits screen as an RML document: the game's sections, then every
/// notice with its credit line and full license text, and a Back button.
[[nodiscard]] std::string creditsRml(std::string_view title, const GameCredits& credits,
                                     std::span<const LicenseNotice> notices);

/// The same as plain text, for a notices file shipped beside the game
/// (`--write-licenses FILE`) or a store page.
[[nodiscard]] std::string creditsText(std::string_view title, const GameCredits& credits,
                                      std::span<const LicenseNotice> notices);

} // namespace splitter
