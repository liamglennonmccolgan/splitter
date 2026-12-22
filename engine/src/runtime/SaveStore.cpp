#include "splitter/runtime/SaveStore.hpp"

#include "splitter/core/Log.hpp"
#include "splitter/platform/FileSystem.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <filesystem>
#include <system_error>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace splitter {

namespace {

#ifdef __EMSCRIPTEN__
constexpr const char* kWebRoot = "/saves";

// Mounts browser storage (IndexedDB) at `root` and loads what earlier visits
// wrote. Loading is asynchronous: it finishes during the first frames.
// clang-format off
EM_JS(void, splitterMountSaves, (const char* root), {
    if (typeof IDBFS === 'undefined' || typeof indexedDB === 'undefined') {
        Module['splitterSavesReady'] = true;
        return; // Node (tests): plain files
    }
    var path = UTF8ToString(root);
    FS.mkdirTree(path);
    FS.mount(IDBFS, {}, path);
    FS.syncfs(true, function(err) {
        if (err) console.warn('Loading saves failed', err);
        Module['splitterSavesReady'] = true;
    });
});

EM_JS(int, splitterSavesReady, (), { return Module['splitterSavesReady'] ? 1 : 0; });

// Copies writes to browser storage so they survive a reload.
EM_JS(void, splitterFlushSaves, (), {
    if (typeof IDBFS === 'undefined' || typeof indexedDB === 'undefined') {
        return;
    }
    FS.syncfs(false, function(err) { if (err) console.warn('Saving failed', err); });
});
// clang-format on

void mountWebStorage() {
    static bool mounted = false;
    if (!mounted) {
        mounted = true;
        splitterMountSaves(kWebRoot);
    }
}

void flushWebStorage() {
    splitterFlushSaves();
}
#endif

} // namespace

SaveStore::SaveStore(std::string directory) : m_directory(std::move(directory)) {
#ifdef __EMSCRIPTEN__
    mountWebStorage();
#endif
    while (!m_directory.empty() && (m_directory.back() == '/' || m_directory.back() == '\\')) {
        m_directory.pop_back();
    }
}

bool SaveStore::ready() const {
#ifdef __EMSCRIPTEN__
    return splitterSavesReady() != 0;
#else
    return true;
#endif
}

std::string SaveStore::defaultDirectory(std::string_view gameTitle) {
    // Folder names from the title, kept to safe characters.
    std::string app;
    for (const char c : gameTitle) {
        const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          (c >= '0' && c <= '9') || c == ' ' || c == '-' || c == '_';
        app += safe ? c : '_';
    }
    if (app.empty()) {
        app = "Game";
    }
#ifdef __EMSCRIPTEN__
    return std::string(kWebRoot) + "/" + app;
#else
    char* pref = SDL_GetPrefPath("Splitter", app.c_str());
    if (pref == nullptr) {
        log::warn("No per-user data folder ({}); saving next to the game", SDL_GetError());
        return "saves";
    }
    std::string path = pref;
    SDL_free(pref);
    return path + "saves";
#endif
}

bool SaveStore::validSlot(std::string_view slot) {
    if (slot.empty() || slot.size() > 64) {
        return false;
    }
    return std::all_of(slot.begin(), slot.end(), [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '-' || c == '_';
    });
}

std::string SaveStore::pathOf(std::string_view slot) const {
    return m_directory + "/" + std::string(slot) + ".json";
}

bool SaveStore::write(std::string_view slot, std::string_view json) {
    if (!validSlot(slot)) {
        log::error("Invalid save slot name '{}'", slot);
        return false;
    }
    std::error_code ec;
    std::filesystem::create_directories(m_directory, ec);
    // Write a temporary file, then rename it, so a crash mid-save never
    // leaves a half-written slot behind.
    const std::string path = pathOf(slot);
    const std::string temp = path + ".tmp";
    if (!fs::writeFile(temp, json)) {
        return false;
    }
    std::filesystem::rename(temp, path, ec);
    if (ec) {
        log::error("Cannot save '{}': {}", path, ec.message());
        std::filesystem::remove(temp, ec);
        return false;
    }
#ifdef __EMSCRIPTEN__
    flushWebStorage();
#endif
    return true;
}

std::optional<std::string> SaveStore::read(std::string_view slot) const {
    if (!exists(slot)) {
        return std::nullopt;
    }
    return fs::readFile(pathOf(slot));
}

bool SaveStore::exists(std::string_view slot) const {
    std::error_code ec;
    return validSlot(slot) && std::filesystem::is_regular_file(pathOf(slot), ec);
}

bool SaveStore::remove(std::string_view slot) {
    if (!validSlot(slot)) {
        return false;
    }
    std::error_code ec;
    const bool removed = std::filesystem::remove(pathOf(slot), ec);
#ifdef __EMSCRIPTEN__
    flushWebStorage();
#endif
    return removed;
}

std::vector<std::string> SaveStore::list() const {
    std::vector<std::string> slots;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(m_directory, ec)) {
        const auto& path = entry.path();
        if (entry.is_regular_file(ec) && path.extension() == ".json") {
            const std::string name = path.stem().string();
            if (validSlot(name)) {
                slots.push_back(name);
            }
        }
    }
    std::sort(slots.begin(), slots.end());
    return slots;
}

} // namespace splitter
