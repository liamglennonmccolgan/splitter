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
    const auto replaced = m_replacements.find(assetPath);
    std::string path = replaced != m_replacements.end() ? replaced->second : std::string(assetPath);
    // An empty root is the platform's own place for assets (an Android APK's).
    return m_root.empty() ? path : m_root + "/" + path;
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

void AssetManager::setReplacements(std::map<std::string, std::string, std::less<>> replacements) {
    if (replacements == m_replacements) {
        return;
    }
    std::map<WatchId, std::string> before;
    for (const auto& [id, w] : m_watches) {
        before.emplace(id, resolve(w.assetPath));
    }
    m_replacements = std::move(replacements);
    std::vector<WatchId> changed;
    for (auto& [id, w] : m_watches) {
        const std::string now = resolve(w.assetPath);
        if (now != before[id]) {
            w.lastWrite = fs::lastWriteTime(now);
            changed.push_back(id);
        }
    }
    fire(changed);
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
    return fire(changed);
}

int AssetManager::fire(const std::vector<WatchId>& changed) {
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
