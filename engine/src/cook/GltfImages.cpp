#include "cook/GltfImages.hpp"

#include <algorithm>
#include <array>
#include <cstring>

namespace splitter::cook {

namespace {

constexpr std::uint32_t kGlbMagic = 0x46546C67; // "glTF"
constexpr std::uint32_t kJsonChunk = 0x4E4F534A;
constexpr std::uint32_t kBinChunk = 0x004E4942;
constexpr const char* kBasisExtension = "KHR_texture_basisu";

/// glTF numbers are little-endian, whatever this machine is.
std::uint32_t readU32(std::string_view bytes, std::size_t at) {
    std::uint32_t value = 0;
    for (std::size_t i = 0; i < 4; ++i) {
        value |= static_cast<std::uint32_t>(static_cast<unsigned char>(bytes[at + i])) << (8 * i);
    }
    return value;
}

void writeU32(std::string& out, std::size_t value) {
    for (std::size_t i = 0; i < 4; ++i) {
        out += static_cast<char>((value >> (8 * i)) & 0xFF);
    }
}

constexpr std::string_view kBase64 =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string encodeBase64(std::string_view in) {
    std::string out;
    for (std::size_t i = 0; i < in.size(); i += 3) {
        std::uint32_t bits = 0;
        const std::size_t count = std::min<std::size_t>(3, in.size() - i);
        for (std::size_t k = 0; k < 3; ++k) {
            bits = bits << 8 | (k < count ? static_cast<unsigned char>(in[i + k]) : 0u);
        }
        for (std::size_t k = 0; k < 4; ++k) {
            out += k <= count ? kBase64[bits >> (18 - 6 * k) & 63] : '=';
        }
    }
    return out;
}

std::string decodeBase64(std::string_view in) {
    std::string out;
    std::uint32_t bits = 0;
    int have = 0;
    for (const char c : in) {
        const auto value = kBase64.find(c);
        if (value == std::string_view::npos) {
            break; // padding
        }
        bits = bits << 6 | static_cast<std::uint32_t>(value);
        have += 6;
        if (have >= 8) {
            have -= 8;
            out += static_cast<char>(bits >> have & 0xFF);
        }
    }
    return out;
}

std::string decodeUri(std::string_view uri) {
    const auto hex = [](char c) {
        return std::string_view("0123456789abcdef").find(static_cast<char>(c | 0x20));
    };
    std::string out;
    for (std::size_t i = 0; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2 < uri.size() && hex(uri[i + 1]) < 16 && hex(uri[i + 2]) < 16) {
            out += static_cast<char>(hex(uri[i + 1]) * 16 + hex(uri[i + 2]));
            i += 2;
        } else {
            out += uri[i];
        }
    }
    return out;
}

/// Follows object keys; nullptr if one is missing.
const json::Value* find(const json::Value& value, std::initializer_list<const char*> keys) {
    const json::Value* at = &value;
    for (const char* key : keys) {
        if (!at->is_object() || !at->contains(key)) {
            return nullptr;
        }
        at = &(*at)[key];
    }
    return at;
}

/// A non-negative whole number, such as an index.
std::optional<std::size_t> number(const json::Value* value) {
    if (value == nullptr || !value->is_number_unsigned()) {
        return std::nullopt;
    }
    return value->get<std::size_t>();
}

/// The elements of a top-level array, or an empty array.
const json::Value& list(const json::Value& root, const char* key) {
    static const json::Value empty = json::Value::array();
    const json::Value* value = find(root, {key});
    return value != nullptr && value->is_array() ? *value : empty;
}

void addName(json::Value& root, const char* key, const char* name) {
    json::Value& names = root[key];
    if (!names.is_array()) {
        names = json::Value::array();
    }
    if (std::find(names.begin(), names.end(), name) == names.end()) {
        names.push_back(name);
    }
}

} // namespace

std::optional<GltfFile> GltfFile::parse(std::string_view file) {
    GltfFile out;
    std::string_view text = file;
    if (file.size() >= 20 && readU32(file, 0) == kGlbMagic) {
        out.m_binary = true;
        const std::size_t jsonSize = readU32(file, 12);
        if (readU32(file, 16) != kJsonChunk || jsonSize > file.size() - 20) {
            return std::nullopt;
        }
        text = file.substr(20, jsonSize);
        const std::size_t next = 20 + jsonSize;
        if (next + 8 <= file.size() && readU32(file, next + 4) == kBinChunk) {
            const std::size_t binSize = readU32(file, next);
            if (binSize > file.size() - next - 8) {
                return std::nullopt;
            }
            out.m_bin = file.substr(next + 8, binSize);
        }
    }
    auto parsed = json::parse(text);
    if (!parsed || find(*parsed, {"asset", "version"}) == nullptr) {
        return std::nullopt;
    }
    out.m_json = std::move(*parsed);
    return out;
}

std::vector<GltfFile::Image> GltfFile::images() const {
    const json::Value& images = list(m_json, "images");
    const json::Value& textures = list(m_json, "textures");
    std::vector<Image> out(images.size());

    const auto use = [&](const json::Value* view, TextureUsage usage) {
        const auto texture = view != nullptr ? number(find(*view, {"index"})) : std::nullopt;
        if (!texture || *texture >= textures.size()) {
            return;
        }
        const auto image = number(find(textures[*texture], {"source"}));
        if (!image || *image >= out.size()) {
            return;
        }
        // An image used twice (as color and as data, say) keeps the use listed first below.
        if (!out[*image].usage) {
            out[*image].usage = usage;
        }
    };
    const json::Value& materials = list(m_json, "materials");
    for (const json::Value& m : materials) {
        use(find(m, {"normalTexture"}), TextureUsage::Normal);
    }
    for (const json::Value& m : materials) {
        use(find(m, {"pbrMetallicRoughness", "metallicRoughnessTexture"}), TextureUsage::Data);
        use(find(m, {"occlusionTexture"}), TextureUsage::Data);
    }
    for (const json::Value& m : materials) {
        use(find(m, {"pbrMetallicRoughness", "baseColorTexture"}), TextureUsage::Color);
        use(find(m, {"emissiveTexture"}), TextureUsage::Color);
    }

    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i].index = i;
        const json::Value* uri = find(images[i], {"uri"});
        if (uri != nullptr && uri->is_string()) {
            const auto& text = uri->get_ref<const std::string&>();
            constexpr std::string_view marker = ";base64,";
            if (text.rfind("data:", 0) != 0) {
                out[i].uri = decodeUri(text);
            } else if (const auto at = text.find(marker); at != std::string::npos) {
                out[i].bytes = decodeBase64(std::string_view(text).substr(at + marker.size()));
            }
        } else if (const auto view = number(find(images[i], {"bufferView"}))) {
            out[i].bytes = bufferView(*view).value_or("");
        }
    }
    return out;
}

std::optional<std::string> GltfFile::bufferView(std::size_t index) const {
    const json::Value& views = list(m_json, "bufferViews");
    if (index >= views.size()) {
        return std::nullopt;
    }
    const json::Value& view = views[index];
    const std::size_t offset = number(find(view, {"byteOffset"})).value_or(0);
    const std::size_t length = number(find(view, {"byteLength"})).value_or(0);
    // Only a .glb's own chunk: images inside a separate .bin are left alone.
    if (!m_binary || number(find(view, {"buffer"})) != std::size_t{0} || offset > m_bin.size() ||
        length > m_bin.size() - offset) {
        return std::nullopt;
    }
    return m_bin.substr(offset, length);
}

void GltfFile::replaceBufferView(std::size_t index, std::string_view bytes) {
    // Append the new bytes and drop the old ones, unless another view shares
    // them. Later views move by a multiple of 8, so their alignment holds.
    json::Value& views = m_json["bufferViews"];
    const std::size_t offset = number(find(views[index], {"byteOffset"})).value_or(0);
    const std::size_t length = number(find(views[index], {"byteLength"})).value_or(0);
    const std::size_t end = offset + length;
    std::size_t next = m_bin.size();
    bool shared = false;
    for (std::size_t i = 0; i < views.size(); ++i) {
        if (i == index || number(find(views[i], {"buffer"})) != std::size_t{0}) {
            continue;
        }
        const std::size_t start = number(find(views[i], {"byteOffset"})).value_or(0);
        const std::size_t size = number(find(views[i], {"byteLength"})).value_or(0);
        shared = shared || (start < end && start + size > offset);
        if (start >= end) {
            next = std::min(next, start);
        }
    }
    if (!shared) {
        const std::size_t removed = (next - offset) / 8 * 8;
        m_bin.erase(offset, removed);
        for (std::size_t i = 0; i < views.size(); ++i) {
            const std::size_t start = number(find(views[i], {"byteOffset"})).value_or(0);
            if (i != index && number(find(views[i], {"buffer"})) == std::size_t{0} &&
                start >= next) {
                views[i]["byteOffset"] = start - removed;
            }
        }
    }
    m_bin.resize((m_bin.size() + 7) / 8 * 8, '\0');
    views[index]["byteOffset"] = m_bin.size();
    views[index]["byteLength"] = bytes.size();
    m_bin += bytes;
    m_json["buffers"][0]["byteLength"] = m_bin.size();
}

void GltfFile::replaceImage(std::size_t index, const std::vector<std::uint8_t>& ktx2) {
    const std::string_view bytes(reinterpret_cast<const char*>(ktx2.data()), ktx2.size());
    json::Value& image = m_json["images"][index];
    if (const auto view = number(find(image, {"bufferView"}))) {
        replaceBufferView(*view, bytes);
        image["mimeType"] = "image/ktx2";
    } else {
        image["uri"] = "data:image/ktx2;base64," + encodeBase64(bytes);
        if (image.contains("mimeType")) {
            image["mimeType"] = "image/ktx2";
        }
    }
    if (!m_json.contains("textures")) {
        return;
    }
    for (json::Value& texture : m_json["textures"]) {
        if (number(find(texture, {"source"})) == index) {
            texture.erase("source");
            texture["extensions"][kBasisExtension]["source"] = index;
            addName(m_json, "extensionsUsed", kBasisExtension);
            addName(m_json, "extensionsRequired", kBasisExtension);
        }
    }
}

std::string GltfFile::write() const {
    if (!m_binary) {
        return m_json.dump();
    }
    std::string text = m_json.dump();
    text.resize((text.size() + 3) / 4 * 4, ' ');
    std::string bin = m_bin;
    bin.resize((bin.size() + 3) / 4 * 4, '\0');
    std::string out;
    writeU32(out, kGlbMagic);
    writeU32(out, 2);
    writeU32(out, 12 + 8 + text.size() + (bin.empty() ? 0 : 8 + bin.size()));
    writeU32(out, text.size());
    writeU32(out, kJsonChunk);
    out += text;
    if (!bin.empty()) {
        writeU32(out, bin.size());
        writeU32(out, kBinChunk);
        out += bin;
    }
    return out;
}

} // namespace splitter::cook
