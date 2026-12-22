#include "splitter/terrain/TerrainFile.hpp"

#include "json/Json.hpp"
#include "terrain/GrayPng.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>

namespace splitter {

namespace {

constexpr std::string_view kExtension = ".terrain.json";

std::string folderOf(std::string_view path) {
    const auto slash = path.find_last_of('/');
    return slash == std::string_view::npos ? std::string() : std::string(path.substr(0, slash + 1));
}

/// Pixel value, 0 to 65535, at a place 0 to 1 across the image.
double sample(const detail::GrayImage& image, double u, double v) {
    const double x = u * (image.width - 1);
    const double y = v * (image.height - 1);
    const int x0 = static_cast<int>(x);
    const int y0 = static_cast<int>(y);
    const auto at = [&](int px, int py) {
        px = std::min(px, image.width - 1);
        py = std::min(py, image.height - 1);
        return static_cast<double>(
            image.pixels[static_cast<std::size_t>(py) * static_cast<std::size_t>(image.width) +
                         static_cast<std::size_t>(px)]);
    };
    const double fx = x - x0;
    const double fy = y - y0;
    const double top = at(x0, y0) + (at(x0 + 1, y0) - at(x0, y0)) * fx;
    const double bottom = at(x0, y0 + 1) + (at(x0 + 1, y0 + 1) - at(x0, y0 + 1)) * fx;
    return top + (bottom - top) * fy;
}

/// Calls fn(x, z, value) for every sample of `data` with its place in `image`.
template <typename Fn>
void forSamples(const TerrainData& data, const detail::GrayImage& image, Fn fn) {
    for (int z = 0; z <= data.cellsZ(); ++z) {
        for (int x = 0; x <= data.cellsX(); ++x) {
            fn(x, z, sample(image, static_cast<double>(x) / data.cellsX(),
                            static_cast<double>(z) / data.cellsZ()));
        }
    }
}

template <typename Fn> detail::GrayImage makeImage(const TerrainData& data, Fn value) {
    detail::GrayImage image;
    image.width = data.cellsX() + 1;
    image.height = data.cellsZ() + 1;
    image.pixels.reserve(static_cast<std::size_t>(image.width) *
                         static_cast<std::size_t>(image.height));
    for (int z = 0; z <= data.cellsZ(); ++z) {
        for (int x = 0; x <= data.cellsX(); ++x) {
            image.pixels.push_back(value(x, z));
        }
    }
    return image;
}

/// "Rocky cliffs" -> "rocky-cliffs", unlike any name used so far.
std::string fileNameFor(std::string_view mask, std::set<std::string>& used) {
    std::string name;
    for (const char c : mask) {
        const auto u = static_cast<unsigned char>(c);
        const bool plain = u < 128 && (std::isalnum(u) != 0 || c == '_' || c == '-');
        name.push_back(plain ? static_cast<char>(std::tolower(u)) : '-');
    }
    std::string unique = name.empty() ? "mask" : name;
    for (int i = 2; !used.insert(unique).second; ++i) {
        unique = name + "-" + std::to_string(i);
    }
    return unique;
}

} // namespace

std::optional<TerrainData> loadTerrain(std::string_view assetPath, const TerrainReader& read,
                                       std::string* error, std::vector<std::string>* files) {
    const auto fail = [&](std::string message) {
        if (error != nullptr) {
            *error = std::move(message);
        }
        return std::nullopt;
    };
    const auto open = [&](std::string path) {
        if (files != nullptr) {
            files->push_back(path);
        }
        return read(path);
    };
    const auto text = open(std::string(assetPath));
    if (!text) {
        return fail("cannot read the file");
    }
    std::string parseError;
    const auto doc = json::parse(*text, &parseError);
    if (!doc || !doc->is_object()) {
        return fail(doc ? "expected a JSON object" : parseError);
    }
    const auto numberIn = [](const json::Value& object, const char* key, double fallback) {
        const auto it = object.find(key);
        return it != object.end() && it->is_number() ? it->get<double>() : fallback;
    };
    const std::string folder = folderOf(assetPath);
    const auto image = [&](const std::string& name) {
        const auto bytes = open(folder + name);
        return bytes ? detail::readGray(*bytes) : std::nullopt;
    };

    std::optional<detail::GrayImage> heights;
    double black = 0.0;
    double white = 1.0;
    if (const auto h = doc->find("heights"); h != doc->end()) {
        const auto name = h->is_object() ? h->find("image") : h->end();
        if (name == h->end() || !name->is_string()) {
            return fail("\"heights\" must be an object with an \"image\"");
        }
        heights = image(name->get<std::string>());
        if (!heights) {
            return fail("cannot read the height image '" + name->get<std::string>() +
                        "' (a PNG or JPEG next to this file)");
        }
        black = numberIn(*h, "black", black);
        white = numberIn(*h, "white", white);
    }
    double cellsX = heights ? heights->width - 1 : 0;
    double cellsZ = heights ? heights->height - 1 : 0;
    if (const auto cells = doc->find("cells"); cells != doc->end() && cells->is_object()) {
        cellsX = numberIn(*cells, "x", cellsX);
        cellsZ = numberIn(*cells, "z", cellsZ);
    }
    const double cellSize = numberIn(*doc, "cellSize", 1.0);
    if (!(cellsX >= 1 && cellsZ >= 1 && cellsX <= TerrainData::kMaxCells &&
          cellsZ <= TerrainData::kMaxCells)) {
        return fail("\"cells\" must be 1 to " + std::to_string(TerrainData::kMaxCells) +
                    " along x and z");
    }
    if (!(cellSize > 0.0)) {
        return fail("\"cellSize\" must be above 0");
    }
    TerrainData data(static_cast<int>(cellsX), static_cast<int>(cellsZ),
                     static_cast<float>(cellSize));
    if (heights) {
        forSamples(data, *heights, [&](int x, int z, double v) {
            data.setHeight(x, z, static_cast<float>(black + v / 65535.0 * (white - black)));
        });
    }
    if (const auto masks = doc->find("masks"); masks != doc->end()) {
        if (!masks->is_object()) {
            return fail("\"masks\" must be an object of names and images");
        }
        for (const auto& [name, file] : masks->items()) {
            const auto pixels =
                file.is_string() ? image(file.get<std::string>()) : std::optional<detail::GrayImage>();
            if (!pixels) {
                return fail("cannot read the image of mask '" + name + "'");
            }
            const int mask = data.addMask(name);
            forSamples(data, *pixels, [&](int x, int z, double v) {
                data.setMask(mask, x, z, static_cast<float>(v / 65535.0));
            });
        }
    }
    return data;
}

std::vector<TerrainFileOutput> saveTerrain(const TerrainData& data, std::string_view assetPath) {
    const std::string folder = folderOf(assetPath);
    std::string_view stem = assetPath.substr(folder.size());
    if (stem.ends_with(kExtension)) {
        stem.remove_suffix(kExtension.size());
    } else if (const auto dot = stem.find_last_of('.'); dot != std::string_view::npos && dot > 0) {
        stem = stem.substr(0, dot);
    }
    double low = data.height(0, 0);
    double high = low;
    for (int z = 0; z <= data.cellsZ(); ++z) {
        for (int x = 0; x <= data.cellsX(); ++x) {
            low = std::min(low, static_cast<double>(data.height(x, z)));
            high = std::max(high, static_cast<double>(data.height(x, z)));
        }
    }
    json::Value doc;
    doc["cells"] = {{"x", data.cellsX()}, {"z", data.cellsZ()}};
    doc["cellSize"] = json::cleanFloat(data.cellSize());
    const std::string heightName = std::string(stem) + ".heights.png";
    doc["heights"] = {{"image", heightName},
                      {"black", json::cleanFloat(static_cast<float>(low))},
                      {"white", json::cleanFloat(static_cast<float>(high))}};
    std::vector<TerrainFileOutput> files;
    files.push_back({std::string(assetPath), {}});
    const double range = high - low;
    files.push_back({folder + heightName,
                     detail::writeGray(makeImage(data,
                                                 [&](int x, int z) {
                                                     const double t =
                                                         range > 0.0
                                                             ? (data.height(x, z) - low) / range
                                                             : 0.0;
                                                     return static_cast<std::uint16_t>(
                                                         std::lround(t * 65535.0));
                                                 }),
                                       16)});
    if (!data.masks().empty()) {
        std::set<std::string> used{"heights"};
        json::Value masks = json::Value::object();
        for (std::size_t i = 0; i < data.masks().size(); ++i) {
            const std::string name =
                std::string(stem) + "." + fileNameFor(data.masks()[i], used) + ".png";
            masks[data.masks()[i]] = name;
            files.push_back({folder + name,
                             detail::writeGray(
                                 makeImage(data,
                                           [&](int x, int z) {
                                               return static_cast<std::uint16_t>(
                                                   std::lround(data.mask(static_cast<int>(i), x, z) *
                                                               255.0f) *
                                                   257);
                                           }),
                                 8)});
        }
        doc["masks"] = std::move(masks);
    }
    files.front().bytes = json::write(doc);
    return files;
}

// --- Saved games -------------------------------------------------------------------------

namespace {

/// The changed samples of one layer in runs along x: [z, x, value, value, ...].
template <typename Read> json::Value changedRuns(const TerrainData& data, Read read) {
    json::Value runs = json::Value::array();
    for (int z = 0; z <= data.cellsZ(); ++z) {
        json::Value run;
        for (int x = 0; x <= data.cellsX() + 1; ++x) {
            const std::optional<double> value =
                x <= data.cellsX() ? read(x, z) : std::optional<double>();
            if (value) {
                if (run.is_null()) {
                    run = {z, x};
                }
                run.push_back(*value);
            } else if (!run.is_null()) {
                runs.push_back(std::move(run));
                run = nullptr;
            }
        }
    }
    return runs;
}

template <typename Write> bool applyRuns(const json::Value& runs, Write write) {
    if (!runs.is_array()) {
        return false;
    }
    for (const json::Value& run : runs) {
        if (!run.is_array() || run.size() < 3 ||
            !std::ranges::all_of(run, [](const json::Value& v) { return v.is_number(); })) {
            return false;
        }
        const int z = run[0].template get<int>();
        const int x = run[1].template get<int>();
        for (std::size_t i = 2; i < run.size(); ++i) {
            write(x + static_cast<int>(i) - 2, z, run[i].template get<float>());
        }
    }
    return true;
}

} // namespace

std::string saveTerrainChanges(const TerrainData& before, const TerrainData& after) {
    if (before.sameAs(after)) {
        return {};
    }
    json::Value doc;
    doc["cells"] = {after.cellsX(), after.cellsZ()};
    doc["heights"] = changedRuns(after, [&](int x, int z) -> std::optional<double> {
        const float now = after.height(x, z);
        return now != before.height(x, z) ? std::optional(json::cleanFloat(now)) : std::nullopt;
    });
    json::Value masks = json::Value::object();
    for (std::size_t i = 0; i < after.masks().size(); ++i) {
        const int mask = static_cast<int>(i);
        const int old = before.maskIndex(after.masks()[i]);
        masks[after.masks()[i]] =
            changedRuns(after, [&](int x, int z) -> std::optional<double> {
                const float now = after.mask(mask, x, z);
                return now != before.mask(old, x, z) ? std::optional(json::cleanFloat(now))
                                                     : std::nullopt;
            });
    }
    doc["masks"] = std::move(masks);
    return doc.dump();
}

bool applyTerrainChanges(TerrainData& data, std::string_view changes) {
    const auto doc = json::parse(changes);
    if (!doc || !doc->is_object() || !doc->contains("cells") || !doc->contains("heights") ||
        !doc->contains("masks") || !(*doc)["masks"].is_object() ||
        (*doc)["cells"] != json::Value{data.cellsX(), data.cellsZ()}) {
        return false;
    }
    TerrainData next = data;
    if (!applyRuns((*doc)["heights"], [&](int x, int z, float v) { next.setHeight(x, z, v); })) {
        return false;
    }
    for (const auto& [name, runs] : (*doc)["masks"].items()) {
        const int mask = next.addMask(name);
        if (!applyRuns(runs, [&](int x, int z, float v) { next.setMask(mask, x, z, v); })) {
            return false;
        }
    }
    data = std::move(next);
    return true;
}

} // namespace splitter
