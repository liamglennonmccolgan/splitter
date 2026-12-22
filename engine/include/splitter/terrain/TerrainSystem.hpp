#pragma once
// Loads the files of Terrain components, and shapes the ground to the splines
// on it (SplineTerrain).

#include "splitter/ecs/Entity.hpp"
#include "splitter/terrain/Terrain.hpp"
#include "splitter/terrain/TerrainData.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace splitter {

class AssetManager;
class SplineCurve;
class World;

class TerrainSystem {
public:
    /// With `watch`, terrains reload when their files change.
    explicit TerrainSystem(AssetManager& assets, bool watch = false);
    ~TerrainSystem();
    TerrainSystem(const TerrainSystem&) = delete;
    TerrainSystem& operator=(const TerrainSystem&) = delete;

    /// Gives every Terrain its TerrainGround, up to date with its file, with
    /// changes made through edit(), and with the splines on it. Cheap when
    /// nothing changed. Call before anything reads the ground.
    void update(World& world);

    /// Changes one terrain in the running world only: craters, tracks, cut
    /// grass. Lasts until the scene loads again; the file is not touched. Takes
    /// effect at the next update(). False if the entity has no loaded terrain.
    bool edit(World& world, Entity terrain, const std::function<void(TerrainData&)>& change);

    // --- The files' contents, for editors. Every Terrain with the file shows them. ---

    /// A file's contents, with changes made by setFile. nullptr if it cannot be loaded.
    [[nodiscard]] const TerrainData* file(std::string_view assetPath);
    /// Replaces a file's contents in memory.
    void setFile(std::string_view assetPath, TerrainData data);
    /// Writes a file and its images to disk, and rounds the contents in memory
    /// to what was written.
    bool saveFile(std::string_view assetPath, std::string* error = nullptr);
    /// The contents of every file loaded so far. Copies are cheap.
    [[nodiscard]] std::map<std::string, TerrainData> files() const;

private:
    struct File {
        std::optional<TerrainData> data;
        std::vector<std::uint32_t> watches;
        bool loaded = false;
    };
    File& load(std::string_view assetPath);
    void read(const std::string& path, File& file);
    void unwatch(File& file);

    AssetManager& m_assets;
    bool m_watch;
    std::map<std::string, File, std::less<>> m_files;
};

namespace terrain {

/// What one SplineTerrain does to a terrain: `path` is in the terrain's own space.
void shape(TerrainData& data, const SplineTerrain& settings, const SplineCurve& path);

} // namespace terrain
} // namespace splitter
