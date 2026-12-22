#include "splitter/assets/AssetManager.hpp"

#include "splitter/platform/FileSystem.hpp"

#include <utility>
#include <vector>

namespace splitter {

AssetManager::AssetManager(std::string root) : m_root(std::move(root)) {
    while (m_root.size() > 1 && (m_root.back() == '/' || m_root.back() == '\\')) {
        m_root.pop_back();
    }
}

std::string AssetManager::resolve(std::string_view assetPath) const {
    return m_root + "/" + std::string(assetPath);
}

std::optional<std::string> AssetManager::readText(std::string_view assetPath) const {
    return fs::readFile(resolve(assetPath));
}

std::optional<std::string> AssetManager::readImage(std::string_view assetPath) const {
    const std::string source = resolve(assetPath);
    if (!fs::lastWriteTime(source) && fs::lastWriteTime(source + ".ktx2")) {
        return fs::readFile(source + ".ktx2");
    }
    return fs::readFile(source);
}

AssetManager::WatchId AssetManager::watch(std::string assetPath, std::function<void()> onChanged) {
    const WatchId id = m_nextWatch++;
    const auto lastWrite = fs::lastWriteTime(resolve(assetPath));
    m_watches.emplace(id, Watch{std::move(assetPath), lastWrite, std::move(onChanged)});
    return id;
}

void AssetManager::unwatch(WatchId id) {
    m_watches.erase(id);
}

int AssetManager::pollChanges() {
    // Collect first: a callback may add or remove watches.
    std::vector<WatchId> changed;
    for (auto& [id, w] : m_watches) {
        const auto now = fs::lastWriteTime(resolve(w.assetPath));
        if (now && now != w.lastWrite) {
            changed.push_back(id);
        }
        w.lastWrite = now;
    }
    int fired = 0;
    for (const WatchId id : changed) {
        if (const auto it = m_watches.find(id); it != m_watches.end()) {
            auto callback = it->second.onChanged; // copy: the callback may unwatch itself
            callback();
            ++fired;
        }
    }
    return fired;
}

} // namespace splitter
