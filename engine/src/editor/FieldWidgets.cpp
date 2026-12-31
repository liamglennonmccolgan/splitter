// One ImGui editor per reflected field type, so every registered component
// is editable in the inspector with no per-component code.
#include "editor/EditorContext.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <cmath>
#include <unordered_map>

namespace splitter::editor {

namespace {

/// Euler angles being typed into a rotation field, keyed by the field's
/// address. Converting quaternion -> Euler -> quaternion every frame would
/// make the numbers jump while dragging (several Euler triples mean the same rotation).
std::unordered_map<const void*, Vec3>& eulerCache() {
    static std::unordered_map<const void*, Vec3> cache;
    return cache;
}

/// A list of Vec2 or Vec3: one row each, with buttons to remove and add.
template <typename V> bool drawPointList(const char* label, std::vector<V>& list, bool& committed) {
    bool changed = false;
    // Folded when long: a path with many points is easier to edit in the scene.
    const ImGuiTreeNodeFlags flags = list.size() <= 8 ? ImGuiTreeNodeFlags_DefaultOpen : 0;
    if (!ImGui::TreeNodeEx(label, flags, "%s (%zu)", label, list.size())) {
        return false;
    }
    for (std::size_t i = 0; i < list.size(); ++i) {
        ImGui::PushID(static_cast<int>(i));
        ImGui::SetNextItemWidth(-28.0f);
        changed |= ImGui::DragScalarN("##item", ImGuiDataType_Float, &list[i].x,
                                      static_cast<int>(sizeof(V) / sizeof(float)), 0.02f, nullptr,
                                      nullptr, "%.3f");
        committed |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SameLine();
        const bool remove = ImGui::SmallButton("x");
        ImGui::PopID();
        if (remove) {
            list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
            changed = true;
            committed = true;
            break;
        }
    }
    if (ImGui::SmallButton("+")) {
        list.push_back(list.empty() ? V{} : list.back());
        changed = true;
        committed = true;
    }
    ImGui::TreePop();
    return changed;
}

} // namespace

bool acceptAssetDrop(std::string& value) {
    bool dropped = false;
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetPayload)) {
            value = static_cast<const char*>(payload->Data);
            dropped = true;
        }
        ImGui::EndDragDropTarget();
    }
    return dropped;
}

bool drawField(const FieldInfo& field, void* component, bool& committed) {
    const char* label = field.name.c_str();
    bool changed = false;
    auto finished = [&] {
        if (ImGui::IsItemDeactivatedAfterEdit()) {
            committed = true;
        }
    };
    switch (field.type) {
    case FieldType::Bool:
        // A checkbox edit is complete at once.
        if (ImGui::Checkbox(label, &field.get<bool>(component))) {
            changed = true;
            committed = true;
        }
        break;
    case FieldType::Int:
        changed = ImGui::DragInt(label, &field.get<int>(component), 0.2f);
        finished();
        break;
    case FieldType::Float:
        changed = ImGui::DragFloat(label, &field.get<float>(component), 0.02f, 0.0f, 0.0f, "%.3f");
        finished();
        break;
    case FieldType::Angle: {
        float& radians = field.get<float>(component);
        float degrees = radiansToDegrees(radians);
        if (ImGui::DragFloat(label, &degrees, 0.5f, 0.0f, 0.0f, "%.1f deg")) {
            radians = degreesToRadians(degrees);
            changed = true;
        }
        finished();
        break;
    }
    case FieldType::String: {
        auto& value = field.get<std::string>(component);
        changed = ImGui::InputText(label, &value);
        finished();
        if (acceptAssetDrop(value)) {
            changed = true;
            committed = true;
        }
        break;
    }
    case FieldType::StringList: {
        auto& list = field.get<std::vector<std::string>>(component);
        if (ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_DefaultOpen, "%s (%zu)", label,
                              list.size())) {
            // Tilemap rows and other grids read best in a monospaced, unlabeled column.
            for (std::size_t i = 0; i < list.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::SetNextItemWidth(-28.0f);
                changed |= ImGui::InputText("##item", &list[i]);
                finished();
                if (acceptAssetDrop(list[i])) {
                    changed = true;
                    committed = true;
                }
                ImGui::SameLine();
                if (ImGui::SmallButton("x")) {
                    list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
                    changed = true;
                    committed = true;
                    ImGui::PopID();
                    break;
                }
                ImGui::PopID();
            }
            if (ImGui::SmallButton("+ Add")) {
                list.push_back(list.empty() ? std::string() : list.back());
                changed = true;
                committed = true;
            }
            ImGui::TreePop();
        }
        break;
    }
    case FieldType::Vec2:
        changed =
            ImGui::DragFloat2(label, &field.get<Vec2>(component).x, 0.02f, 0.0f, 0.0f, "%.3f");
        finished();
        break;
    case FieldType::Vec3:
        changed =
            ImGui::DragFloat3(label, &field.get<Vec3>(component).x, 0.02f, 0.0f, 0.0f, "%.3f");
        finished();
        break;
    case FieldType::Rotation: {
        Quat& q = field.get<Quat>(component);
        auto& cache = eulerCache();
        const void* key = &q;
        auto it = cache.find(key);
        const bool editing = it != cache.end();
        Vec3 degrees = editing ? it->second : toEuler(q) * radiansToDegrees(1.0f);
        if (ImGui::DragFloat3(label, &degrees.x, 0.5f, 0.0f, 0.0f, "%.1f")) {
            q = Quat::fromEuler(degrees * degreesToRadians(1.0f));
            changed = true;
        }
        if (ImGui::IsItemActive()) {
            cache[key] = degrees;
        } else if (editing) {
            cache.erase(key);
        }
        finished();
        break;
    }
    case FieldType::Color:
        changed = ImGui::ColorEdit4(label, &field.get<Color>(component).r,
                                    ImGuiColorEditFlags_Float | ImGuiColorEditFlags_AlphaBar);
        finished();
        break;
    case FieldType::Rect:
        changed = ImGui::DragFloat4(label, &field.get<Rect>(component).x, 0.1f, 0.0f, 0.0f, "%.2f");
        finished();
        break;
    case FieldType::Vec2List:
        changed = drawPointList(label, field.get<std::vector<Vec2>>(component), committed);
        break;
    case FieldType::Vec3List:
        changed = drawPointList(label, field.get<std::vector<Vec3>>(component), committed);
        break;
    case FieldType::FloatList:
    case FieldType::AngleList: {
        auto& list = field.get<std::vector<float>>(component);
        const bool degrees = field.type == FieldType::AngleList;
        if (ImGui::TreeNodeEx(label, ImGuiTreeNodeFlags_DefaultOpen, "%s (%zu)", label,
                              list.size())) {
            for (std::size_t i = 0; i < list.size(); ++i) {
                ImGui::PushID(static_cast<int>(i));
                ImGui::SetNextItemWidth(-28.0f);
                float shown = degrees ? radiansToDegrees(list[i]) : list[i];
                if (ImGui::DragFloat("##item", &shown, degrees ? 1.0f : 0.05f)) {
                    list[i] = degrees ? degreesToRadians(shown) : shown;
                    changed = true;
                }
                finished();
                ImGui::SameLine();
                if (ImGui::SmallButton("x")) {
                    list.erase(list.begin() + static_cast<std::ptrdiff_t>(i));
                    changed = true;
                    committed = true;
                    ImGui::PopID();
                    break;
                }
                ImGui::PopID();
            }
            if (ImGui::SmallButton("+")) {
                list.push_back(0.0f);
                changed = true;
                committed = true;
            }
            ImGui::TreePop();
        }
        break;
    }
    case FieldType::Named:
        // Whoever knows what the names mean has better widgets (see drawShaderValues).
        for (auto& [name, value] : field.get<NamedValues>(component)) {
            if (auto* text = std::get_if<std::string>(&value)) {
                changed |= ImGui::InputText(name.c_str(), text);
            } else {
                auto& numbers = std::get<std::vector<float>>(value);
                changed |= ImGui::DragScalarN(name.c_str(), ImGuiDataType_Float, numbers.data(),
                                              static_cast<int>(numbers.size()), 0.01f);
            }
            finished();
        }
        break;
    }
    return changed;
}

} // namespace splitter::editor
