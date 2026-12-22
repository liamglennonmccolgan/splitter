#pragma once
// Terrain files: a small JSON file that names grayscale images.
//
//     {
//       "cells": {"x": 128, "z": 128},
//       "cellSize": 1,
//       "heights": {"image": "hills.heights.png", "black": -3, "white": 21.5},
//       "masks": {"rock": "hills.rock.png"}
//     }
//
// Images are next to the JSON file, seen from above with -Z (forward) up. Any
// PNG or JPEG works, 8 or 16 bits deep, so height maps from other tools and
// masks from paint programs load as they are. An image of another size is
// stretched to fit; without "cells" the terrain takes its size from the height
// image (one cell between two pixels).

#include "splitter/terrain/TerrainData.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

/// Reads a file by asset path.
using TerrainReader = std::function<std::optional<std::string>(std::string_view assetPath)>;

/// Loads a terrain. On failure returns nullopt and fills `error`. `files`, if
/// given, receives the asset path of every file read, whether or not it loads.
[[nodiscard]] std::optional<TerrainData> loadTerrain(std::string_view assetPath,
                                                     const TerrainReader& read,
                                                     std::string* error = nullptr,
                                                     std::vector<std::string>* files = nullptr);

struct TerrainFileOutput {
    std::string assetPath;
    std::string bytes;
};
/// The files to write for a terrain at `assetPath` (which should end in
/// ".terrain.json"). Heights are rounded to 1/65535 of their whole range (a
/// millimeter for 65 m); loading and saving again changes nothing more.
[[nodiscard]] std::vector<TerrainFileOutput> saveTerrain(const TerrainData& data,
                                                         std::string_view assetPath);

/// What changed from `before` to `after`, as JSON for saved games. "" if nothing did.
[[nodiscard]] std::string saveTerrainChanges(const TerrainData& before, const TerrainData& after);
/// Applies saveTerrainChanges to a terrain like the one it was made from. False
/// if the text is damaged or for a terrain of another size.
bool applyTerrainChanges(TerrainData& data, std::string_view changes);

} // namespace splitter
