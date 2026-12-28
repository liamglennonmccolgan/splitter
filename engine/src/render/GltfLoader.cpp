#include "splitter/render/Model.hpp"

#include <cgltf.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <memory>

namespace splitter {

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

/// Reads a glTF material's base color, metallic-roughness, normal, occlusion,
/// and emissive values. `imageOf` loads a texture's image and returns its index.
template <typename ImageOf>
void readMaterial(const cgltf_material& m, ModelPart& part, const ImageOf& imageOf) {
    part.pbr.twoSided = m.double_sided != 0;
    if (m.alpha_mode == cgltf_alpha_mode_mask) {
        part.pbr.alphaCutoff = m.alpha_cutoff;
    }
    if (m.has_pbr_metallic_roughness) {
        const auto& pbr = m.pbr_metallic_roughness;
        part.color = {pbr.base_color_factor[0], pbr.base_color_factor[1], pbr.base_color_factor[2],
                      pbr.base_color_factor[3]};
        part.image = imageOf(pbr.base_color_texture);
        if (const cgltf_texture* texture = pbr.base_color_texture.texture;
            texture != nullptr && texture->sampler != nullptr) {
            part.pbr.clampTexture = texture->sampler->wrap_s == cgltf_wrap_mode_clamp_to_edge &&
                                    texture->sampler->wrap_t == cgltf_wrap_mode_clamp_to_edge;
        }
        part.pbr.metallic = pbr.metallic_factor;
        part.pbr.roughness = pbr.roughness_factor;
        part.metallicRoughnessImage = imageOf(pbr.metallic_roughness_texture);
    }
    part.normalImage = imageOf(m.normal_texture);
    if (part.normalImage >= 0) {
        part.pbr.normalScale = m.normal_texture.scale;
    }
    part.occlusionImage = imageOf(m.occlusion_texture);
    if (part.occlusionImage >= 0) {
        part.pbr.occlusionStrength = m.occlusion_texture.scale;
    }
    part.emissiveImage = imageOf(m.emissive_texture);
    float strength = 1.0f;
    if (m.has_emissive_strength) {
        strength = m.emissive_strength.emissive_strength;
    }
    part.pbr.emissive = {m.emissive_factor[0] * strength, m.emissive_factor[1] * strength,
                         m.emissive_factor[2] * strength};
}

std::optional<ImageData> readModelImage(const cgltf_image& image, const cgltf_options& options,
                                        std::string_view modelPath, const ModelFileReader& read) {
    if (image.buffer_view != nullptr) {
        const auto* bytes = cgltf_buffer_view_data(image.buffer_view);
        if (bytes == nullptr) {
            return std::nullopt;
        }
        return loadImage({reinterpret_cast<const char*>(bytes), image.buffer_view->size});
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
        std::string_view base64 = uri.substr(comma + 8);
        while (!base64.empty() && base64.back() == '=') {
            base64.remove_suffix(1); // cgltf's decoder rejects padding
        }
        const cgltf_size size = base64.size() * 3 / 4;
        void* data = nullptr;
        if (cgltf_load_buffer_base64(&options, size, base64.data(), &data) !=
            cgltf_result_success) {
            return std::nullopt;
        }
        auto decoded = loadImage({static_cast<const char*>(data), size});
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
    return bytes ? loadImage(*bytes) : std::nullopt;
}

/// Transforms a box by a matrix: the box around its eight moved corners.
Aabb transformBox(const Mat4& m, const Aabb& box) {
    Aabb out;
    if (box.empty()) {
        return out;
    }
    for (int i = 0; i < 8; ++i) {
        out.add(transformPoint(m, {(i & 1) != 0 ? box.max.x : box.min.x,
                                   (i & 2) != 0 ? box.max.y : box.min.y,
                                   (i & 4) != 0 ? box.max.z : box.min.z}));
    }
    return out;
}

/// Reads JOINTS_0 and WEIGHTS_0 into `mesh.skin`. False if either is missing.
bool readSkinWeights(const cgltf_primitive& prim, MeshData& mesh) {
    const cgltf_accessor* joints = nullptr;
    const cgltf_accessor* weights = nullptr;
    for (cgltf_size i = 0; i < prim.attributes_count; ++i) {
        const auto& attr = prim.attributes[i];
        if (attr.type == cgltf_attribute_type_joints && attr.index == 0) {
            joints = attr.data;
        } else if (attr.type == cgltf_attribute_type_weights && attr.index == 0) {
            weights = attr.data;
        }
    }
    if (joints == nullptr || weights == nullptr || joints->count != mesh.vertices.size() ||
        weights->count != mesh.vertices.size()) {
        return false;
    }
    mesh.skin.resize(mesh.vertices.size());
    for (cgltf_size v = 0; v < joints->count; ++v) {
        cgltf_uint j[4] = {};
        float w[4] = {};
        cgltf_accessor_read_uint(joints, v, j, 4);
        cgltf_accessor_read_float(weights, v, w, 4);
        const float sum = w[0] + w[1] + w[2] + w[3];
        SkinWeights& out = mesh.skin[v];
        for (int k = 0; k < 4; ++k) {
            const auto ku = static_cast<std::size_t>(k);
            out.joints[ku] = static_cast<std::uint16_t>(j[k]);
            out.weights[ku] = sum > 0.0f ? w[k] / sum : (k == 0 ? 1.0f : 0.0f);
        }
    }
    return true;
}

/// Reads a primitive's morph targets into `mesh.morphs`. `transform` is the
/// one the mesh's vertices were moved by.
void readMorphTargets(const cgltf_primitive& prim, const Mat4& transform, MeshData& mesh) {
    const std::size_t count = mesh.vertices.size();
    const Mat4 normalMatrix = transpose(inverse(transform));
    // Unpacking, unlike reading one element, also handles sparse accessors, which
    // exporters use here because most targets move few vertices.
    const auto unpack = [&](const cgltf_accessor& accessor) {
        std::vector<float> values;
        if (accessor.type == cgltf_type_vec3 && accessor.count == count) {
            values.resize(count * 3);
            if (cgltf_accessor_unpack_floats(&accessor, values.data(), values.size()) == 0) {
                values.clear();
            }
        }
        return values;
    };
    for (cgltf_size t = 0; t < prim.targets_count; ++t) {
        MorphTarget target;
        target.positions.resize(count);
        for (cgltf_size a = 0; a < prim.targets[t].attributes_count; ++a) {
            const cgltf_attribute& attr = prim.targets[t].attributes[a];
            if (attr.type == cgltf_attribute_type_position) {
                const std::vector<float> values = unpack(*attr.data);
                for (std::size_t v = 0; v * 3 < values.size(); ++v) {
                    const Vec3 d = transformDirection(
                        transform, {values[v * 3], values[v * 3 + 1], values[v * 3 + 2]});
                    target.positions[v] = d;
                    target.reach = std::max(target.reach, length(d));
                }
            } else if (attr.type == cgltf_attribute_type_normal) {
                const std::vector<float> values = unpack(*attr.data);
                target.normals.resize(values.size() / 3);
                for (std::size_t v = 0; v * 3 < values.size(); ++v) {
                    target.normals[v] = transformDirection(
                        normalMatrix, {values[v * 3], values[v * 3 + 1], values[v * 3 + 2]});
                }
            }
        }
        mesh.morphs.push_back(std::move(target));
    }
}

bool readPrimitive(const cgltf_primitive& prim, const Mat4& transform, ModelPart& part,
                   bool skinned = false) {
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
    if (skinned && readSkinWeights(prim, local)) {
        local.computeBounds(); // bind space: the joints place it
        readMorphTargets(prim, Mat4::identity(), local);
        part.mesh = std::move(local);
        return true;
    }
    part.mesh.append(local, transform);
    readMorphTargets(prim, transform, part.mesh);
    return true;
}

/// Rest translation, rotation, and scale of a node, from a matrix or TRS.
void restTransform(const cgltf_node& node, ModelNode& out) {
    if (node.has_matrix) {
        Mat4 m;
        std::memcpy(m.m.data(), node.matrix, sizeof(node.matrix));
        decompose(m, out.translation, out.rotation, out.scale);
        return;
    }
    if (node.has_translation) {
        out.translation = {node.translation[0], node.translation[1], node.translation[2]};
    }
    if (node.has_rotation) {
        out.rotation = {node.rotation[0], node.rotation[1], node.rotation[2], node.rotation[3]};
    }
    if (node.has_scale) {
        out.scale = {node.scale[0], node.scale[1], node.scale[2]};
    }
}

/// Notes the names and rest weights of the morph targets on a node's mesh.
void readMorphNames(const cgltf_node& node, int index, ModelNode& out, ModelRig& rig) {
    if (node.mesh == nullptr || node.mesh->primitives_count == 0) {
        return;
    }
    const cgltf_mesh& mesh = *node.mesh;
    out.firstMorph = static_cast<int>(rig.morphs.size());
    // Every primitive has the same targets, says glTF.
    out.morphCount = static_cast<int>(mesh.primitives[0].targets_count);
    for (cgltf_size t = 0; t < mesh.primitives[0].targets_count; ++t) {
        ModelMorph morph;
        morph.node = index;
        morph.name = t < mesh.target_names_count && mesh.target_names[t] != nullptr
                         ? std::string(mesh.target_names[t])
                         : std::to_string(t);
        if (t < node.weights_count) {
            morph.weight = node.weights[t];
        } else if (t < mesh.weights_count) {
            morph.weight = mesh.weights[t];
        }
        rig.morphs.push_back(std::move(morph));
    }
}

/// Copies the node tree, parents before children, and returns each glTF
/// node's index in it.
std::map<const cgltf_node*, int> readNodes(const cgltf_data& data, ModelRig& rig) {
    std::map<const cgltf_node*, int> index;
    std::vector<const cgltf_node*> stack;
    for (cgltf_size n = data.nodes_count; n > 0; --n) {
        if (data.nodes[n - 1].parent == nullptr) {
            stack.push_back(&data.nodes[n - 1]);
        }
    }
    while (!stack.empty()) {
        const cgltf_node* node = stack.back();
        stack.pop_back();
        ModelNode out;
        if (node->name != nullptr) {
            out.name = node->name;
        }
        out.parent = node->parent != nullptr ? index.at(node->parent) : -1;
        restTransform(*node, out);
        readMorphNames(*node, static_cast<int>(rig.nodes.size()), out, rig);
        index[node] = static_cast<int>(rig.nodes.size());
        rig.nodes.push_back(std::move(out));
        for (cgltf_size c = node->children_count; c > 0; --c) {
            stack.push_back(node->children[c - 1]);
        }
    }
    return index;
}

void readAnimations(const cgltf_data& data, const std::map<const cgltf_node*, int>& nodes,
                    ModelRig& rig) {
    for (cgltf_size a = 0; a < data.animations_count; ++a) {
        const cgltf_animation& anim = data.animations[a];
        AnimationClip clip;
        clip.name = anim.name != nullptr ? anim.name : "animation " + std::to_string(a);
        for (cgltf_size c = 0; c < anim.channels_count; ++c) {
            const cgltf_animation_channel& ch = anim.channels[c];
            if (ch.target_node == nullptr || ch.sampler == nullptr) {
                continue;
            }
            AnimationChannel out;
            out.node = nodes.at(ch.target_node);
            std::size_t width = 3;
            switch (ch.target_path) {
            case cgltf_animation_path_type_translation:
                out.path = AnimationChannel::Path::Translation;
                break;
            case cgltf_animation_path_type_rotation:
                out.path = AnimationChannel::Path::Rotation;
                width = 4;
                break;
            case cgltf_animation_path_type_scale:
                out.path = AnimationChannel::Path::Scale;
                break;
            case cgltf_animation_path_type_weights:
                out.path = AnimationChannel::Path::Weights;
                width = static_cast<std::size_t>(
                    rig.nodes[static_cast<std::size_t>(out.node)].morphCount);
                break;
            default:
                continue;
            }
            switch (ch.sampler->interpolation) {
            case cgltf_interpolation_type_step:
                out.interpolation = AnimationChannel::Interpolation::Step;
                break;
            case cgltf_interpolation_type_cubic_spline:
                out.interpolation = AnimationChannel::Interpolation::CubicSpline;
                break;
            default:
                out.interpolation = AnimationChannel::Interpolation::Linear;
                break;
            }
            const cgltf_accessor* input = ch.sampler->input;
            const cgltf_accessor* output = ch.sampler->output;
            out.times.resize(input->count);
            cgltf_accessor_unpack_floats(input, out.times.data(), input->count);
            if (out.path == AnimationChannel::Path::Weights) {
                // One number per element: every target's weight for the first key, then the next.
                out.values.resize(output->count);
                cgltf_accessor_unpack_floats(output, out.values.data(), output->count);
            } else {
                out.values.resize(output->count * width);
                for (cgltf_size k = 0; k < output->count; ++k) {
                    cgltf_accessor_read_float(output, k, &out.values[k * width], width);
                }
            }
            const std::size_t perKey =
                out.interpolation == AnimationChannel::Interpolation::CubicSpline ? 3 : 1;
            if (out.times.empty() || width == 0 ||
                out.values.size() != out.times.size() * width * perKey) {
                continue;
            }
            clip.duration = std::max(clip.duration, out.times.back());
            clip.channels.push_back(std::move(out));
        }
        rig.clips.push_back(std::move(clip));
    }
}

} // namespace

const AnimationClip* ModelRig::clip(std::string_view name) const {
    for (const AnimationClip& c : clips) {
        if (c.name == name) {
            return &c;
        }
    }
    return nullptr;
}

int ModelRig::node(std::string_view name) const {
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].name == name) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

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
    ModelRig& rig = model.rig;
    const auto nodeIndex = readNodes(*data, rig);
    // Rest transforms in model space (parents come first).
    std::vector<Mat4> restWorld(rig.nodes.size());
    for (std::size_t i = 0; i < rig.nodes.size(); ++i) {
        const ModelNode& node = rig.nodes[i];
        const Mat4 local = Mat4::trs(node.translation, node.rotation, node.scale);
        restWorld[i] =
            node.parent < 0 ? local : restWorld[static_cast<std::size_t>(node.parent)] * local;
        rig.restInverse.push_back(inverse(restWorld[i]));
    }
    std::map<const cgltf_skin*, int> skinIndex;
    for (cgltf_size k = 0; k < data->skins_count; ++k) {
        const cgltf_skin& skin = data->skins[k];
        ModelSkin out;
        for (cgltf_size j = 0; j < skin.joints_count; ++j) {
            out.joints.push_back(nodeIndex.at(skin.joints[j]));
            Mat4 inverseBind;
            if (skin.inverse_bind_matrices != nullptr) {
                cgltf_accessor_read_float(skin.inverse_bind_matrices, j, inverseBind.m.data(), 16);
            }
            out.inverseBind.push_back(inverseBind);
        }
        skinIndex[&skin] = static_cast<int>(rig.skins.size());
        rig.skins.push_back(std::move(out));
    }
    readAnimations(*data, nodeIndex, rig);

    std::map<const cgltf_image*, int> imageIndex;
    // One part per (mesh primitive, node) pair. Rigid parts have the node's
    // rest transform baked in; skinned parts stay in bind space.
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
            part.node = nodeIndex.at(&node);
            if (prim.material != nullptr) {
                readMaterial(*prim.material, part, [&](const cgltf_texture_view& view) {
                    const cgltf_texture* tex = view.texture;
                    if (tex == nullptr) {
                        return -1;
                    }
                    // KHR_texture_basisu names a KTX2 image; `source`, if also there, is a
                    // PNG or JPEG for loaders that cannot read it.
                    const cgltf_image* source =
                        tex->basisu_image != nullptr ? tex->basisu_image : tex->image;
                    if (source == nullptr) {
                        return -1;
                    }
                    if (const auto found = imageIndex.find(source); found != imageIndex.end()) {
                        return found->second;
                    }
                    auto image = readModelImage(*source, options, assetPath, readFileFn);
                    if (!image && source != tex->image && tex->image != nullptr) {
                        image = readModelImage(*tex->image, options, assetPath, readFileFn);
                    }
                    if (!image) {
                        return -1;
                    }
                    const int index = static_cast<int>(model.images.size());
                    imageIndex.emplace(source, index);
                    model.images.push_back(std::move(*image));
                    return index;
                });
            }
            if (!readPrimitive(prim, transform, part, node.skin != nullptr)) {
                continue;
            }
            Aabb placed = part.mesh.bounds;
            if (!part.mesh.skin.empty()) {
                part.skin = skinIndex.at(node.skin);
                const ModelSkin& skin = rig.skins[static_cast<std::size_t>(part.skin)];
                part.jointBounds.assign(skin.joints.size(), Aabb{});
                for (std::size_t v = 0; v < part.mesh.vertices.size(); ++v) {
                    const SkinWeights& w = part.mesh.skin[v];
                    for (std::size_t k = 0; k < 4; ++k) {
                        if (w.weights[k] > 0.0f && w.joints[k] < part.jointBounds.size()) {
                            part.jointBounds[w.joints[k]].add(part.mesh.vertices[v].position);
                        }
                    }
                }
                placed = Aabb{};
                for (std::size_t j = 0; j < skin.joints.size(); ++j) {
                    const Aabb moved = transformBox(
                        restWorld[static_cast<std::size_t>(skin.joints[j])] * skin.inverseBind[j],
                        part.jointBounds[j]);
                    if (!moved.empty()) {
                        placed.add(moved.min);
                        placed.add(moved.max);
                    }
                }
            }
            // Weights at rest other than zero bend the mesh already.
            const ModelNode& holder = rig.nodes[static_cast<std::size_t>(part.node)];
            float reach = 0.0f;
            for (std::size_t t = 0; t < part.mesh.morphs.size(); ++t) {
                const auto m = static_cast<std::size_t>(holder.firstMorph) + t;
                reach += m < rig.morphs.size()
                             ? std::abs(rig.morphs[m].weight) * part.mesh.morphs[t].reach
                             : 0.0f;
            }
            const Vec3 grow{reach, reach, reach};
            model.bounds.add(placed.min - grow);
            model.bounds.add(placed.max + grow);
            model.parts.push_back(std::move(part));
        }
    }
    if (model.parts.empty()) {
        return fail("model has no triangle meshes");
    }
    return model;
}

ModelPath splitModelPath(std::string_view name) {
    const std::size_t hash = name.find('#');
    if (hash == std::string_view::npos) {
        return {name, {}};
    }
    return {name.substr(0, hash), name.substr(hash + 1)};
}

std::optional<ModelData> modelNode(const ModelData& model, std::string_view node,
                                   std::string* error) {
    const int root = model.rig.node(node);
    if (root < 0) {
        if (error != nullptr) {
            std::string names;
            for (const ModelNode& n : model.rig.nodes) {
                names += (names.empty() ? "" : ", ") + n.name;
            }
            *error = std::format("no node '{}' (it has {})", node, names);
        }
        return std::nullopt;
    }
    const auto below = [&](int index) {
        while (index >= 0 && index != root) {
            index = model.rig.nodes[static_cast<std::size_t>(index)].parent;
        }
        return index == root;
    };
    const Mat4& toNode = model.rig.restInverse[static_cast<std::size_t>(root)];
    ModelData out;
    std::map<int, int> images; // only those its parts use
    const auto keepImage = [&](int& index) {
        if (index < 0) {
            return;
        }
        const auto [it, added] = images.emplace(index, static_cast<int>(out.images.size()));
        if (added) {
            out.images.push_back(model.images[static_cast<std::size_t>(index)]);
        }
        index = it->second;
    };
    for (const ModelPart& source : model.parts) {
        if (!below(source.node) || source.skin >= 0) {
            continue;
        }
        ModelPart part = source;
        part.mesh = MeshData{};
        part.mesh.append(source.mesh, toNode);
        part.node = -1;
        for (int* image : {&part.image, &part.normalImage, &part.metallicRoughnessImage,
                           &part.occlusionImage, &part.emissiveImage}) {
            keepImage(*image);
        }
        out.bounds.add(part.mesh.bounds.min);
        out.bounds.add(part.mesh.bounds.max);
        out.parts.push_back(std::move(part));
    }
    if (out.parts.empty()) {
        if (error != nullptr) {
            *error = std::format("node '{}' has nothing to draw that is not skinned", node);
        }
        return std::nullopt;
    }
    return out;
}

} // namespace splitter
