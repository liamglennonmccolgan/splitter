#pragma once

#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

/// The license notice of one third-party component compiled into the program.
/// The engine's notices are generated at build time from each dependency's own
/// license file (cmake/Licenses.cmake), so they always match what is linked.
struct LicenseNotice {
    std::string_view name;
    std::string_view version;
    /// Short license name, e.g. "MIT" or "zlib".
    std::string_view license;
    std::string_view url;
    /// A credit line the license asks every product to show (FreeType's), or empty.
    std::string_view credit;
    /// The full license text, as the component distributes it.
    std::string_view text;
    /// "engine" (in every game) or "editor" (only in programs that link the editor).
    std::string_view part;
};

/// Every notice for code linked into this program: the engine's (Splitter
/// itself first), then those that optional libraries registered (the editor's,
/// when it is linked). Nothing is ever shown to players automatically; a game
/// puts these in its own credits or ships them as a text file.
[[nodiscard]] std::vector<LicenseNotice> linkedLicenses();

/// Lets an optional library add its notices when it is linked. The views must
/// point to static data. Returns true, so it can initialize a static variable.
bool registerLicenses(std::span<const LicenseNotice> notices);

/// Every notice in full (name, version, license, URL, credit line, license
/// text), as plain text for a file shipped beside a game.
[[nodiscard]] std::string licenseNoticesText(std::span<const LicenseNotice> notices);

/// One short line per component ("SDL3 (zlib)"), then any credit lines the
/// licenses require, for a game's on-screen credits. The full texts must still
/// ship with the game, for example licenseNoticesText in a file beside it.
[[nodiscard]] std::string licenseCreditLines(std::span<const LicenseNotice> notices);

} // namespace splitter
