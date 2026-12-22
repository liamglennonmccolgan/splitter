#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

/// Named save slots: one JSON file per slot in a per-user folder (the
/// platform's app-data folder on desktop and mobile, browser storage on the web).
///
/// Slot names are 1 to 64 letters, digits, `-` or `_`, so a name can never
/// reach outside the folder.
class SaveStore {
public:
    /// Uses `directory`, creating it when first written to.
    explicit SaveStore(std::string directory);

    /// The platform's per-user data folder for a game with this title.
    static std::string defaultDirectory(std::string_view gameTitle);
    [[nodiscard]] static bool validSlot(std::string_view slot);

    /// False on the web until saves from earlier visits have loaded (during
    /// the first frames). Always true elsewhere.
    [[nodiscard]] bool ready() const;

    bool write(std::string_view slot, std::string_view json);
    [[nodiscard]] std::optional<std::string> read(std::string_view slot) const;
    [[nodiscard]] bool exists(std::string_view slot) const;
    bool remove(std::string_view slot);
    /// Slot names present, sorted.
    [[nodiscard]] std::vector<std::string> list() const;

    [[nodiscard]] const std::string& directory() const { return m_directory; }

private:
    [[nodiscard]] std::string pathOf(std::string_view slot) const;

    std::string m_directory;
};

} // namespace splitter
