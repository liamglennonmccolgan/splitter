#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace splitter {

/// Finds asset files under one root folder and watches them for changes.
///
/// Assets are named by their path relative to the root, with forward slashes
/// ("sprites/hero.png"). That path is the asset's identity in data files.
class AssetManager {
public:
    using WatchId = std::uint32_t;

    explicit AssetManager(std::string root = ".");

    [[nodiscard]] const std::string& root() const { return m_root; }
    /// Full path for an asset path ("sprites/hero.png" -> "<root>/sprites/hero.png").
    [[nodiscard]] std::string resolve(std::string_view assetPath) const;

    /// Reads an asset as text or bytes. Logs and returns nullopt on failure.
    [[nodiscard]] std::optional<std::string> readText(std::string_view assetPath) const;

    /// Reads an image's bytes. If the file is not there but its compressed
    /// version is ("<assetPath>.ktx2", written by splitter_cook), reads that,
    /// so data files keep naming the source image. The source wins when both
    /// exist, so an edited image is never hidden by an old build output.
    [[nodiscard]] std::optional<std::string> readImage(std::string_view assetPath) const;

    /// Calls `onChanged` from pollChanges() whenever the file's modification
    /// time changes. Watching a file that does not exist yet is allowed; the
    /// callback fires once it appears.
    WatchId watch(std::string assetPath, std::function<void()> onChanged);
    void unwatch(WatchId id);

    /// Checks every watched file and runs callbacks for those that changed.
    /// Returns how many callbacks ran. Cheap enough to call a few times a second.
    int pollChanges();

private:
    struct Watch {
        std::string assetPath;
        std::optional<std::int64_t> lastWrite;
        std::function<void()> onChanged;
    };

    std::string m_root;
    std::map<WatchId, Watch> m_watches;
    WatchId m_nextWatch = 1;
};

} // namespace splitter
