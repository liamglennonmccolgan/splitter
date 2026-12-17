#include "splitter/render/Model.hpp"

#include <cgltf.h>
#include <stb_image.h>

#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>

namespace splitter {

std::optional<ImageData> decodeImage(std::string_view bytes) {
    int width = 0;
    int height = 0;
    int channels = 0;
    unsigned char* pixels =
        stbi_load_from_memory(reinterpret_cast<const stbi_uc*>(bytes.data()),
                              static_cast<int>(bytes.size()), &width, &height, &channels, 4);
    if (pixels == nullptr) {
        return std::nullopt;
    }
    ImageData image;
    image.width = width;
    image.height = height;
    image.rgba.assign(pixels, pixels + static_cast<std::size_t>(width) *
                                           static_cast<std::size_t>(height) * 4);
    stbi_image_free(pixels);
    return image;
}

namespace {

/// cgltf calls this to read .bin and image files. Paths arrive as
/// "<model folder>/<uri>", which is already an asset path.
cgltf_result readFile(const cgltf_memory_options*, const cgltf_file_options* options,
                      const char* path, cgltf_size* size, void** data) {
    const auto& reader = *static_cast<const ModelFileReader*>(options->user_data);
    std::string decoded = path;
    decoded.resize(cgltf_decode_uri(decoded.data()));
    const auto bytes = reader(decoded);
    if (!bytes) {
        return cgltf_result_file_not_found;
    }
    void* copy = std::malloc(bytes->empty() ? 1 : bytes->size());
    if (copy == nullptr) {
        return cgltf_result_out_of_memory;
    }
    std::memcpy(copy, bytes->data(), bytes->size());
    *size = bytes->size();
    *data = copy;
    return cgltf_result_success;
}

void releaseFile(const cgltf_memory_options*, const cgltf_file_options*, void* data) {
    std::free(data);
}

const char* describe(cgltf_result result) {
    switch (result) {
    case cgltf_result_data_too_short:
        return "file is truncated";
    case cgltf_result_unknown_format:
        return "not a glTF file";
    case cgltf_result_invalid_json:
        return "invalid JSON";
    case cgltf_result_invalid_gltf:
        return "invalid glTF";
    case cgltf_result_file_not_found:
        return "a referenced file was not found";
    case cgltf_result_legacy_gltf:
        return "glTF 1.0 is not supported";
    default:
        return "cannot be read";
    }
}

struct GltfDeleter {
    void operator()(cgltf_data* d) const { cgltf_free(d); }
};

std::optional<ImageData> loadImage(const cgltf_image& image, const cgltf_options& options,
                                   std::string_view modelPath, const ModelFileReader& read) {
    if (image.buffer_view != nullptr) {
        const auto* bytes = cgltf_buffer_view_data(image.buffer_view);
        if (bytes == nullptr) {
            return std::nullopt;
        }
        return decodeImage({reinterpret_cast<const char*>(bytes), image.buffer_view->size});
    }
    if (image.uri == nullptr) {
        return std::nullopt;
    }
    const std::string_view uri = image.uri;
    if (uri.rfind("data:", 0) == 0) {
        const auto comma = uri.find(";base64,");
        if (comma == std::string_view::npos) {
            return std::nullopt;
        }
        const std::string_view base64 = uri.substr(comma + 8);
        const cgltf_size size = base64.size() / 4 * 3;
        void* data = nullptr;
        if (cgltf_load_buffer_base64(&options, size, base64.data(), &data) !=
            cgltf_result_success) {
            return std::nullopt;
        }
        auto decoded = decodeImage({static_cast<const char*>(data), size});
        std::free(data);
        return decoded;
    }
    const auto slash = modelPath.rfind('/');
    std::string path = slash == std::string_view::npos
                           ? std::string()
                           : std::string(modelPath.substr(0, slash + 1));
    path += uri;
    path.resize(cgltf_decode_uri(path.data()));
    const auto bytes = read(path);
    return bytes ? decodeImage(*bytes) : std::nullopt;
}

bool readPrimitive(const cgltf_primitive& prim, const Mat4& transform, ModelPart& part) {
    if (prim.type != cgltf_primitive_type_triangles) {
        return false; // points and lines are not drawn
    }
    const cgltf_accessor* positions = nullptr;
    const cgltf_accessor* normals = nullptr;
    const cgltf_accessor* uvs = nullptr;
    for (cgltf_size i = 0; i < prim.attributes_count; ++i) {
        const auto& attr = prim.attributes[i];
        if (attr.type == cgltf_attribute_type_position) {
            positions = attr.data;
        } else if (attr.type == cgltf_attribute_type_normal) {
            normals = attr.data;
        } else if (attr.type == cgltf_attribute_type_texcoord && attr.index == 0) {
            uvs = attr.data;
        }
    }
    if (positions == nullptr) {
        return false;
    }
    MeshData local;
    local.vertices.resize(positions->count);
    for (cgltf_size v = 0; v < positions->count; ++v) {
        Vertex3D& out = local.vertices[v];
        float p[3] = {};
        cgltf_accessor_read_float(positions, v, p, 3);
        out.position = {p[0], p[1], p[2]};
        if (normals != nullptr) {
            float n[3] = {};
            cgltf_accessor_read_float(normals, v, n, 3);
            out.normal = {n[0], n[1], n[2]};
        }
        if (uvs != nullptr) {
            float t[2] = {};
            cgltf_accessor_read_float(uvs, v, t, 2);
            out.uv = {t[0], t[1]};
        }
    }
    if (prim.indices != nullptr) {
        local.indices.resize(prim.indices->count);
        for (cgltf_size i = 0; i < prim.indices->count; ++i) {
            local.indices[i] =
                static_cast<std::uint32_t>(cgltf_accessor_read_index(prim.indices, i));
        }
    } else {
        for (cgltf_size i = 0; i < positions->count; ++i) {
            local.indices.push_back(static_cast<std::uint32_t>(i));
        }
    }
    if (normals == nullptr) {
        // Flat normals per triangle; shared vertices get the average.
        for (auto& v : local.vertices) {
            v.normal = {};
        }
        for (std::size_t i = 0; i + 2 < local.indices.size(); i += 3) {
            Vertex3D& a = local.vertices[local.indices[i]];
            Vertex3D& b = local.vertices[local.indices[i + 1]];
            Vertex3D& c = local.vertices[local.indices[i + 2]];
            const Vec3 n = cross(b.position - a.position, c.position - a.position);
            a.normal += n;
            b.normal += n;
            c.normal += n;
        }
        for (auto& v : local.vertices) {
            v.normal = normalize(v.normal);
        }
    }
    part.mesh.append(local, transform);
    return true;
}

} // namespace

std::optional<ModelData> loadGltf(std::string_view bytes, std::string_view assetPath,
                                  const ModelFileReader& readFileFn, std::string* error) {
    auto fail = [&](std::string message) -> std::optional<ModelData> {
        if (error != nullptr) {
            *error = std::move(message);
        }
        return std::nullopt;
    };

    cgltf_options options{};
    options.file.read = readFile;
    options.file.release = releaseFile;
    options.file.user_data = const_cast<ModelFileReader*>(&readFileFn);

    cgltf_data* raw = nullptr;
    cgltf_result result = cgltf_parse(&options, bytes.data(), bytes.size(), &raw);
    if (result != cgltf_result_success) {
        return fail(describe(result));
    }
    const std::unique_ptr<cgltf_data, GltfDeleter> data(raw);
    const std::string path(assetPath);
    result = cgltf_load_buffers(&options, data.get(), path.c_str());
    if (result != cgltf_result_success) {
        return fail(std::string("cannot load buffers: ") + describe(result));
    }
    if (cgltf_validate(data.get()) != cgltf_result_success) {
        return fail("glTF data is inconsistent");
    }

    ModelData model;
    std::map<const cgltf_image*, int> imageIndex;
    // One part per (mesh primitive, node) pair, with the node's world transform baked in.
    for (cgltf_size n = 0; n < data->nodes_count; ++n) {
        const cgltf_node& node = data->nodes[n];
        if (node.mesh == nullptr) {
            continue;
        }
        Mat4 transform;
        cgltf_node_transform_world(&node, transform.m.data());
        for (cgltf_size p = 0; p < node.mesh->primitives_count; ++p) {
            const cgltf_primitive& prim = node.mesh->primitives[p];
            ModelPart part;
            if (prim.material != nullptr && prim.material->has_pbr_metallic_roughness) {
                const auto& pbr = prim.material->pbr_metallic_roughness;
                part.color = {pbr.base_color_factor[0], pbr.base_color_factor[1],
                              pbr.base_color_factor[2], pbr.base_color_factor[3]};
                const cgltf_texture* tex = pbr.base_color_texture.texture;
                if (tex != nullptr && tex->image != nullptr) {
                    const auto found = imageIndex.find(tex->image);
                    if (found != imageIndex.end()) {
                        part.image = found->second;
                    } else if (auto image =
                                   loadImage(*tex->image, options, assetPath, readFileFn)) {
                        part.image = static_cast<int>(model.images.size());
                        imageIndex.emplace(tex->image, part.image);
                        model.images.push_back(std::move(*image));
                    }
                }
            }
            if (readPrimitive(prim, transform, part)) {
                model.bounds.add(part.mesh.bounds.min);
                model.bounds.add(part.mesh.bounds.max);
                model.parts.push_back(std::move(part));
            }
        }
    }
    if (model.parts.empty()) {
        return fail("model has no triangle meshes");
    }
    return model;
}

} // namespace splitter
