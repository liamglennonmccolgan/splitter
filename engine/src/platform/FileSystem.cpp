#include "splitter/platform/FileSystem.hpp"

#include "splitter/core/Log.hpp"

#include <SDL3/SDL.h>

#include <algorithm>

namespace splitter::fs {

std::optional<std::string> readFile(const std::string& path) {
    std::size_t size = 0;
    void* data = SDL_LoadFile(path.c_str(), &size);
    if (data == nullptr) {
        log::error("Cannot read '{}': {}", path, SDL_GetError());
        return std::nullopt;
    }
    std::string contents(static_cast<const char*>(data), size);
    SDL_free(data);
    return contents;
}

bool writeFile(const std::string& path, std::string_view contents) {
    if (!SDL_SaveFile(path.c_str(), contents.data(), contents.size())) {
        log::error("Cannot write '{}': {}", path, SDL_GetError());
        return false;
    }
    return true;
}

std::optional<std::int64_t> lastWriteTime(const std::string& path) {
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path.c_str(), &info) || info.type != SDL_PATHTYPE_FILE) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(info.modify_time);
}

std::vector<std::string> listFiles(const std::string& folder) {
    std::vector<std::string> files;
    if (SDL_GetPathInfo(folder.c_str(), nullptr)) {
        int count = 0;
        char** found = SDL_GlobDirectory(folder.c_str(), nullptr, 0, &count);
        for (int i = 0; found != nullptr && i < count; ++i) {
            SDL_PathInfo info;
            if (SDL_GetPathInfo((folder + "/" + found[i]).c_str(), &info) &&
                info.type == SDL_PATHTYPE_FILE) {
                files.emplace_back(found[i]);
            }
        }
        SDL_free(static_cast<void*>(found));
    }
#ifdef SDL_PLATFORM_WINDOWS
    // SDL separates folders with backslashes there. Elsewhere a backslash can be part of a name.
    for (std::string& file : files) {
        std::replace(file.begin(), file.end(), '\\', '/');
    }
#endif
    std::sort(files.begin(), files.end());
    return files;
}

} // namespace splitter::fs
