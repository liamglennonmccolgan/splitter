// Prepares a game's assets for release: copies the folder with its 3D textures
// compressed, so they take a quarter (or an eighth) of the GPU memory.
//
//   splitter_cook ASSETS OUTPUT
//
// Then ship OUTPUT in place of ASSETS; try it with `splitter_fps --assets OUTPUT`.
// Run it again after changes and only those are redone. An optional cook.json
// in ASSETS picks the quality and what to compress (see splitter/cook/Cook.hpp).
#include <splitter/cook/Cook.hpp>

#include <cstdio>
#include <string>

int main(int argc, char** argv) {
    if (argc != 3) {
        std::fprintf(stderr, "Usage: splitter_cook ASSETS OUTPUT\n");
        return 2;
    }
    std::string error;
    const auto report = splitter::cook::cookAssets(argv[1], argv[2], &error);
    if (!report) {
        std::fprintf(stderr, "Cannot cook the assets: %s\n", error.c_str());
        return 1;
    }
    for (const auto& texture : report->textures) {
        std::printf("%s: %.1f KB -> %.1f KB\n", texture.path.c_str(),
                    static_cast<double>(texture.sourceBytes) / 1024.0,
                    static_cast<double>(texture.cookedBytes) / 1024.0);
    }
    std::printf("%zu textures compressed, %zu files copied, %zu unchanged, %zu removed\n",
                report->textures.size(), report->copied, report->unchanged, report->removed);
    return 0;
}
