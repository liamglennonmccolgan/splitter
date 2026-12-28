#pragma once

#include "splitter/assets/AssetManager.hpp"
#include "splitter/core/Log.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

/// A stable reference to a loaded asset. Stays valid across hot reloads: the
/// cache swaps the contents, the handle keeps pointing at the same slot.
template <typename T> struct AssetHandle {
    std::uint32_t id = 0xFFFFFFFFu;
    [[nodiscard]] bool valid() const { return id != 0xFFFFFFFFu; }
    friend bool operator==(AssetHandle, AssetHandle) = default;
};

/// Loads assets of one type through a loader function, caches them by path,
/// and reloads them when their files change.
///
///     AssetCache<Texture> textures(assets, [&](const std::string& path) {
///         return renderer.loadTexture(assets, path);
///     });
///     auto hero = textures.load("sprites/hero.png");
///     if (const Texture* t = textures.get(hero)) { ... }
///
/// A failed load still returns a handle; get() returns nullptr until a later
/// reload succeeds. A failed reload keeps the previous version.
template <typename T> class AssetCache {
public:
    using Loader = std::function<std::optional<T>(const std::string& assetPath)>;

    /// The file an asset comes from, when its name says more than that ("truck.glb#wheel").
    using FileOf = std::function<std::string(std::string_view assetPath)>;

    AssetCache(AssetManager& assets, Loader loader, FileOf fileOf = nullptr)
        : m_assets(assets), m_loader(std::move(loader)), m_fileOf(std::move(fileOf)) {}
    ~AssetCache() {
        for (const auto& slot : m_slots) {
            m_assets.unwatch(slot->watch);
        }
    }
    AssetCache(const AssetCache&) = delete;
    AssetCache& operator=(const AssetCache&) = delete;

    /// Returns the cached handle for `assetPath`, loading it on first use.
    AssetHandle<T> load(std::string_view assetPath) {
        if (const auto it = m_byPath.find(assetPath); it != m_byPath.end()) {
            return it->second;
        }
        const AssetHandle<T> handle{static_cast<std::uint32_t>(m_slots.size())};
        auto slot = std::make_unique<Slot>();
        slot->path = std::string(assetPath);
        slot->value = m_loader(slot->path);
        slot->watch = m_assets.watch(m_fileOf ? m_fileOf(assetPath) : slot->path,
                                     [this, handle] { reload(handle); });
        m_slots.push_back(std::move(slot));
        m_byPath.emplace(std::string(assetPath), handle);
        return handle;
    }

    /// The asset, or nullptr if the handle is invalid or the load failed.
    [[nodiscard]] T* get(AssetHandle<T> handle) {
        if (handle.id >= m_slots.size() || !m_slots[handle.id]->value) {
            return nullptr;
        }
        return &*m_slots[handle.id]->value;
    }

    /// Shorthand for get(load(path)).
    [[nodiscard]] T* get(std::string_view assetPath) { return get(load(assetPath)); }

    [[nodiscard]] const std::string& path(AssetHandle<T> handle) const {
        return m_slots.at(handle.id)->path;
    }

    /// Re-runs the loader. Called automatically when the file changes.
    bool reload(AssetHandle<T> handle) {
        if (handle.id >= m_slots.size()) {
            return false;
        }
        Slot& slot = *m_slots[handle.id];
        auto fresh = m_loader(slot.path);
        if (!fresh) {
            log::warn("Reload of '{}' failed; keeping the previous version", slot.path);
            return false;
        }
        slot.value = std::move(fresh);
        ++slot.version;
        log::info("Reloaded '{}'", slot.path);
        return true;
    }

    /// Re-runs the loader for everything loaded so far.
    void reloadAll() {
        for (std::uint32_t id = 0; id < m_slots.size(); ++id) {
            reload(AssetHandle<T>{id});
        }
    }

    /// Increments every time the asset is successfully reloaded.
    [[nodiscard]] std::uint32_t version(AssetHandle<T> handle) const {
        return handle.id < m_slots.size() ? m_slots[handle.id]->version : 0;
    }

    [[nodiscard]] std::size_t size() const { return m_slots.size(); }

private:
    struct Slot {
        std::string path;
        std::optional<T> value;
        AssetManager::WatchId watch = 0;
        std::uint32_t version = 0;
    };

    AssetManager& m_assets;
    Loader m_loader;
    FileOf m_fileOf;
    std::vector<std::unique_ptr<Slot>> m_slots;
    std::map<std::string, AssetHandle<T>, std::less<>> m_byPath;
};

} // namespace splitter
