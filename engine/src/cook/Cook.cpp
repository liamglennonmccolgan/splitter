#include "splitter/cook/Cook.hpp"

#include "cook/GltfImages.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/platform/FileSystem.hpp"
#include "splitter/runtime/Game.hpp"
#include "json/Json.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <map>
#include <set>

namespace splitter::cook {

namespace {

namespace files = std::filesystem;

constexpr const char* kRulesFile = "cook.json";
/// Written to the output folder: what each file was made from.
constexpr const char* kManifestFile = "cook-manifest.json";
/// Part of every hash. Raise it when a change here should redo old cooks.
constexpr const char* kCookVersion = "1";

bool hasExtension(std::string_view path, std::initializer_list<std::string_view> extensions) {
    std::string ext = files::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](char c) {
        return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
    });
    return std::find(extensions.begin(), extensions.end(), ext) != extensions.end();
}

bool isImage(std::string_view path) {
    return hasExtension(path, {".png", ".jpg", ".jpeg"});
}

bool isModel(std::string_view path) {
    return hasExtension(path, {".gltf", ".glb"});
}

/// FNV-1a: only used to notice changes, so it need not be cryptographic.
std::string hash(std::string_view bytes, std::string_view settings) {
    std::uint64_t h = 14695981039346656037u;
    const auto add = [&h](std::string_view part) {
        for (const char c : part) {
            h = (h ^ static_cast<unsigned char>(c)) * 1099511628211u;
        }
        h = (h ^ 0xFFu) * 1099511628211u;
    };
    add(kCookVersion);
    add(settings);
    add(bytes);
    return std::format("{:016x}", h);
}

/// `*` matches any run of characters, including slashes.
bool matches(std::string_view pattern, std::string_view text) {
    std::size_t p = 0;
    std::size_t t = 0;
    std::size_t star = std::string_view::npos;
    std::size_t resume = 0;
    while (t < text.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            resume = t;
        } else if (p < pattern.size() && pattern[p] == text[t]) {
            ++p;
            ++t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++resume;
        } else {
            return false;
        }
    }
    return pattern.find_first_not_of('*', p) == std::string_view::npos;
}

struct Rule {
    std::string match;
    std::optional<bool> compress;
    std::optional<TextureUsage> usage;
    std::optional<TextureQuality> quality;
    std::optional<bool> mipmaps;
    std::optional<int> maxSize;
};

/// Reads cook.json. False (and `error`) if anything in it is not understood:
/// a misspelled rule should not silently do nothing.
bool parseRules(std::string_view text, std::vector<Rule>& rules, std::string& error) {
    const auto root = json::parse(text, &error);
    if (!root) {
        return false;
    }
    if (!root->is_object() || !root->contains("textures") || !(*root)["textures"].is_array()) {
        error = "expected {\"textures\": [rules]}";
        return false;
    }
    for (const json::Value& entry : (*root)["textures"]) {
        if (!entry.is_object() || !entry.contains("match") || !entry["match"].is_string()) {
            error = "every rule needs a \"match\" pattern";
            return false;
        }
        Rule rule;
        rule.match = entry["match"].get<std::string>();
        for (const auto& [key, value] : entry.items()) {
            const std::string word = value.is_string() ? value.get<std::string>() : "";
            bool ok = true;
            if (key == "compress" && value.is_boolean()) {
                rule.compress = value.get<bool>();
            } else if (key == "mipmaps" && value.is_boolean()) {
                rule.mipmaps = value.get<bool>();
            } else if (key == "maxSize" && value.is_number_integer() && value.get<int>() >= 0) {
                rule.maxSize = value.get<int>();
            } else if (key == "usage" && word == "color") {
                rule.usage = TextureUsage::Color;
            } else if (key == "usage" && word == "normal") {
                rule.usage = TextureUsage::Normal;
            } else if (key == "usage" && word == "data") {
                rule.usage = TextureUsage::Data;
            } else if (key == "quality" && word == "high") {
                rule.quality = TextureQuality::High;
            } else if (key == "quality" && word == "small") {
                rule.quality = TextureQuality::Small;
            } else {
                ok = key == "match";
            }
            if (!ok) {
                error = std::format("rule \"{}\": cannot use \"{}\": {}", rule.match, key,
                                    value.dump());
                return false;
            }
        }
        rules.push_back(std::move(rule));
    }
    return true;
}

/// How to compress an image, or nullopt to leave it. `detected` is the use
/// found in the game's data, if any.
std::optional<TextureSettings> settingsFor(const std::vector<Rule>& rules, std::string_view path,
                                           std::optional<TextureUsage> detected) {
    bool compress = detected.has_value();
    TextureSettings settings;
    settings.usage = detected.value_or(TextureUsage::Color);
    for (const Rule& rule : rules) {
        if (!matches(rule.match, path)) {
            continue;
        }
        compress = rule.compress.value_or(compress);
        settings.usage = rule.usage.value_or(settings.usage);
        settings.quality = rule.quality.value_or(settings.quality);
        settings.mipmaps = rule.mipmaps.value_or(settings.mipmaps);
        settings.maxSize = rule.maxSize.value_or(settings.maxSize);
    }
    return compress ? std::optional(settings) : std::nullopt;
}

std::string describe(const TextureSettings& s) {
    return std::format("usage {} quality {} mipmaps {} maxSize {};", static_cast<int>(s.usage),
                       static_cast<int>(s.quality), s.mipmaps, s.maxSize);
}

using UsageMap = std::map<std::string, TextureUsage, std::less<>>;

/// Records a use. Normal beats data beats color, so an image used two ways
/// keeps the precision its stricter use needs.
void addUsage(UsageMap& uses, const std::string& path, TextureUsage usage) {
    const auto rank = [](TextureUsage u) {
        return u == TextureUsage::Normal ? 2 : u == TextureUsage::Data ? 1 : 0;
    };
    const auto [it, added] = uses.emplace(path, usage);
    if (!added && rank(usage) > rank(it->second)) {
        it->second = usage;
    }
}

/// Finds the textures of every MeshRenderer in a scene or prefab, at any depth.
void findMaterials(const json::Value& value, UsageMap& uses) {
    if (value.is_object()) {
        for (const auto& [key, child] : value.items()) {
            if (key == "MeshRenderer" && child.is_object()) {
                const auto use = [&](const char* field, TextureUsage usage) {
                    if (child.contains(field) && child[field].is_string()) {
                        addUsage(uses, child[field].get<std::string>(), usage);
                    }
                };
                use("texture", TextureUsage::Color);
                use("emissiveMap", TextureUsage::Color);
                use("normalMap", TextureUsage::Normal);
                use("metallicRoughnessMap", TextureUsage::Data);
                use("occlusionMap", TextureUsage::Data);
            }
            findMaterials(child, uses);
        }
    } else if (value.is_array()) {
        for (const json::Value& child : value) {
            findMaterials(child, uses);
        }
    }
}

/// A file to produce: its output path and the hash of what it is made from.
struct Output {
    std::string path;
    std::string hash;
};

using Manifest = std::map<std::string, Output>; // by source path

Manifest readManifest(const std::string& path) {
    Manifest manifest;
    const auto text = fs::readFile(path);
    const auto root = text ? json::parse(*text) : std::nullopt;
    if (root && root->is_object() && root->contains("files") && (*root)["files"].is_object()) {
        for (const auto& [source, entry] : (*root)["files"].items()) {
            if (entry.is_object() && entry.contains("output") && entry["output"].is_string() &&
                entry.contains("hash") && entry["hash"].is_string()) {
                manifest[source] = {entry["output"].get<std::string>(),
                                    entry["hash"].get<std::string>()};
            }
        }
    }
    return manifest;
}

bool writeManifest(const std::string& path, const Manifest& manifest) {
    json::Value entries = json::Value::object();
    for (const auto& [source, output] : manifest) {
        entries[source] = {{"output", output.path}, {"hash", output.hash}};
    }
    json::Value root;
    root["files"] = std::move(entries);
    return fs::writeFile(path, json::write(root));
}

/// Whether `inner` is `outer` or inside it. Both absolute and normalized.
bool contains(const files::path& outer, const files::path& inner) {
    const auto [end, rest] = std::mismatch(outer.begin(), outer.end(), inner.begin(), inner.end());
    return end == outer.end();
}

files::path normalized(const std::string& path) {
    files::path out = files::weakly_canonical(files::absolute(path));
    return out.has_filename() ? out : out.parent_path();
}

class Cooker {
public:
    Cooker(files::path source, files::path output)
        : m_source(std::move(source)), m_output(std::move(output)) {}

    bool run(std::string& error) {
        if (!checkFolders(error) || !listFiles(error)) {
            return false;
        }
        findUses();
        findTranslatedUses();
        const std::string manifestPath = (m_output / kManifestFile).generic_string();
        if (files::exists(m_output / kManifestFile)) {
            m_previous = readManifest(manifestPath);
        }
        // Claim the folder first, so an interrupted cook can be resumed.
        files::create_directories(m_output);
        if (!writeManifest(manifestPath, m_previous)) {
            error = "cannot write to the output folder";
            return false;
        }
        for (const std::string& path : m_files) {
            if (!cookFile(path, error)) {
                error = path + ": " + error;
                Manifest merged = m_previous; // keep what is done for next time
                for (const auto& [key, value] : m_manifest) {
                    merged[key] = value;
                }
                writeManifest(manifestPath, merged);
                return false;
            }
        }
        removeStale();
        return writeManifest(manifestPath, m_manifest);
    }

    CookReport report;

private:
    bool checkFolders(std::string& error) const {
        if (!files::is_directory(m_source)) {
            error = "no such folder: " + m_source.generic_string();
            return false;
        }
        if (contains(m_source, m_output) || contains(m_output, m_source)) {
            error = "the output folder and the assets folder must not contain each other";
            return false;
        }
        if (files::exists(m_output) &&
            (!files::is_directory(m_output) ||
             (!files::is_empty(m_output) && !files::exists(m_output / kManifestFile)))) {
            error = "the output folder already holds other files: " + m_output.generic_string();
            return false;
        }
        return true;
    }

    bool listFiles(std::string& error) {
        std::set<std::string> found;
        for (const auto& entry : files::recursive_directory_iterator(m_source)) {
            const std::string path = entry.path().lexically_relative(m_source).generic_string();
            const bool hidden = path.front() == '.' || path.find("/.") != std::string::npos;
            if (entry.is_regular_file() && !hidden && path != kRulesFile) {
                found.insert(path);
            }
        }
        m_files.assign(found.begin(), found.end());
        if (files::exists(m_source / kRulesFile)) {
            const auto text = fs::readFile((m_source / kRulesFile).generic_string());
            if (!text || !parseRules(*text, m_rules, error)) {
                error = std::string(kRulesFile) + ": " + error;
                return false;
            }
        }
        return true;
    }

    [[nodiscard]] std::optional<std::string> read(const std::string& path) const {
        return fs::readFile((m_source / path).generic_string());
    }

    /// A picture used in place of another in some language is used the way that one is.
    void findTranslatedUses() {
        const auto settings = files::exists(m_source / "game.json")
                                  ? GameSettings::load(m_source.generic_string())
                                  : std::nullopt;
        const std::string folder = (settings ? settings->localeFolder : "locales") + "/";
        for (const std::string& path : m_files) {
            if (!path.starts_with(folder) || !hasExtension(path, {".json"})) {
                continue;
            }
            const auto text = read(path);
            const auto value = text ? json::parse(*text) : std::nullopt;
            if (!value || !value->is_object() || !value->contains("assets")) {
                continue;
            }
            for (const auto& [from, to] : (*value)["assets"].items()) {
                if (const auto use = m_uses.find(from); use != m_uses.end() && to.is_string()) {
                    addUsage(m_uses, to.get<std::string>(), use->second);
                }
            }
        }
    }

    void findUses() {
        for (const std::string& path : m_files) {
            if (hasExtension(path, {".json"})) {
                const auto text = read(path);
                if (const auto value = text ? json::parse(*text) : std::nullopt) {
                    findMaterials(*value, m_uses);
                }
            } else if (isModel(path)) {
                const auto bytes = read(path);
                const auto model = bytes ? GltfFile::parse(*bytes) : std::nullopt;
                for (const auto& image : model ? model->images() : std::vector<GltfFile::Image>{}) {
                    if (!image.uri.empty() && image.usage) {
                        const files::path file = files::path(path).parent_path() / image.uri;
                        addUsage(m_uses, file.lexically_normal().generic_string(), *image.usage);
                    }
                }
            }
        }
    }

    bool cookFile(const std::string& path, std::string& error) {
        const auto bytes = read(path);
        if (!bytes) {
            error = "cannot read it";
            return false;
        }
        if (isImage(path)) {
            const auto use = m_uses.find(path);
            const bool material = use != m_uses.end();
            if (const auto settings = settingsFor(
                    m_rules, path, material ? std::optional(use->second) : std::nullopt)) {
                return cookImage(path, *bytes, *settings, material, error);
            }
        } else if (isModel(path)) {
            return cookModel(path, *bytes, error);
        }
        return copy(path, *bytes, error);
    }

    bool cookImage(const std::string& path, const std::string& bytes,
                   const TextureSettings& settings, bool material, std::string& error) {
        const Output output{path + ".ktx2", hash(bytes, describe(settings))};
        if (upToDate(path, output)) {
            return true;
        }
        const auto image = decodeImage(bytes);
        if (!image) {
            error = "not a PNG or JPEG image";
            return false;
        }
        const bool whole = image->width % 4 == 0 && image->height % 4 == 0;
        if (!whole && !material) {
            // Sprites and tile sheets are addressed in pixels, so they cannot be resized.
            log::warn("{}: {}x{} is not a multiple of 4, so it is copied uncompressed", path,
                      image->width, image->height);
            return copy(path, bytes, error);
        }
        const auto ktx2 = encode(path, bytes.size(), *image, settings, error);
        return ktx2 && write(path, output,
                             {reinterpret_cast<const char*>(ktx2->data()), ktx2->size()}, error);
    }

    bool cookModel(const std::string& path, const std::string& bytes, std::string& error) {
        auto model = GltfFile::parse(bytes);
        if (!model) {
            log::warn("{}: not a glTF 2.0 file; copied as it is", path);
            return copy(path, bytes, error);
        }
        struct Job {
            GltfFile::Image image;
            TextureSettings settings;
        };
        std::vector<Job> jobs;
        std::string described;
        for (auto& image : model->images()) {
            const std::string name = std::format("{}#{}", path, image.index);
            const auto settings = settingsFor(m_rules, name, image.usage);
            if (!image.bytes.empty() && settings) {
                described += std::format("{} {}", image.index, describe(*settings));
                jobs.push_back({std::move(image), *settings});
            }
        }
        if (jobs.empty()) {
            return copy(path, bytes, error);
        }
        const Output output{path, hash(bytes, described)};
        if (upToDate(path, output)) {
            return true;
        }
        for (const Job& job : jobs) {
            const auto image = loadImage(job.image.bytes);
            if (!image || !image->ktx2.empty()) {
                continue; // already compressed, or a format we leave alone
            }
            const auto ktx2 = encode(std::format("{}#{}", path, job.image.index),
                                     job.image.bytes.size(), *image, job.settings, error);
            if (!ktx2) {
                return false;
            }
            model->replaceImage(job.image.index, *ktx2);
        }
        return write(path, output, model->write(), error);
    }

    std::optional<std::vector<std::uint8_t>> encode(const std::string& name,
                                                    std::size_t sourceBytes, const ImageData& image,
                                                    const TextureSettings& settings,
                                                    std::string& error) {
        auto ktx2 = encodeTexture(image, settings, &error);
        if (ktx2) {
            report.textures.push_back({name, settings, sourceBytes, ktx2->size()});
        }
        return ktx2;
    }

    bool copy(const std::string& path, const std::string& bytes, std::string& error) {
        const Output output{path, hash(bytes, "copy")};
        if (upToDate(path, output)) {
            return true;
        }
        if (!write(path, output, bytes, error)) {
            return false;
        }
        ++report.copied;
        return true;
    }

    bool upToDate(const std::string& path, const Output& output) {
        const auto it = m_previous.find(path);
        if (it == m_previous.end() || it->second.path != output.path ||
            it->second.hash != output.hash || !files::exists(m_output / output.path)) {
            return false;
        }
        m_manifest[path] = output;
        ++report.unchanged;
        return true;
    }

    bool write(const std::string& path, const Output& output, std::string_view bytes,
               std::string& error) {
        const files::path file = m_output / output.path;
        files::create_directories(file.parent_path());
        if (!fs::writeFile(file.generic_string(), bytes)) {
            error = "cannot write " + file.generic_string();
            return false;
        }
        m_manifest[path] = output;
        return true;
    }

    /// Deletes files an earlier cook wrote that this one did not.
    void removeStale() {
        std::set<std::string> kept;
        for (const auto& [source, output] : m_manifest) {
            kept.insert(output.path);
        }
        for (const auto& [source, output] : m_previous) {
            const files::path file = (m_output / output.path).lexically_normal();
            std::error_code ec;
            if (!kept.contains(output.path) && contains(m_output, file) &&
                files::is_regular_file(file, ec) && files::remove(file, ec)) {
                ++report.removed;
            }
        }
    }

    files::path m_source;
    files::path m_output;
    std::vector<std::string> m_files;
    std::vector<Rule> m_rules;
    UsageMap m_uses;
    Manifest m_previous;
    Manifest m_manifest;
};

} // namespace

std::optional<CookReport> cookAssets(const std::string& source, const std::string& output,
                                     std::string* error) {
    std::string message;
    try {
        Cooker cooker(normalized(source), normalized(output));
        if (cooker.run(message)) {
            return std::move(cooker.report);
        }
        if (message.empty()) {
            message = "cannot write to the output folder";
        }
    } catch (const files::filesystem_error& e) {
        message = e.what();
    }
    if (error != nullptr) {
        *error = message;
    }
    return std::nullopt;
}

} // namespace splitter::cook
