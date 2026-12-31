// The Inspector panel: the selected entity's name and every registered
// component on it, with editors for each field, plus Add Component.
#include "editor/EditorContext.hpp"
#include "splitter/render/Animation.hpp"
#include "splitter/render/Components.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/render/RenderSystem3D.hpp"
#include "splitter/runtime/Game.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <optional>
#include <set>
#include <string_view>

namespace splitter::editor {

namespace {

void addComponentButton(Context& ctx, Entity e) {
    World& world = ctx.game->world();
    if (ImGui::Button("Add Component", {-1.0f, 0.0f})) {
        ctx.componentFilter.clear();
        ImGui::OpenPopup("add_component");
    }
    if (!ImGui::BeginPopup("add_component")) {
        return;
    }
    if (ImGui::IsWindowAppearing()) {
        ImGui::SetKeyboardFocusHere();
    }
    ImGui::InputTextWithHint("##search", "Search", &ctx.componentFilter);
    std::string chosen;
    for (const auto& info : world.registry().all()) {
        // Local transforms come and go with a parent (drag in the Hierarchy).
        if (info->name == "Name" || info->name.starts_with("LocalTransform") ||
            info->get(world, e) != nullptr) {
            continue;
        }
        if (!ctx.componentFilter.empty() &&
            info->name.find(ctx.componentFilter) == std::string::npos) {
            continue;
        }
        if (ImGui::Selectable(info->name.c_str())) {
            chosen = info->name;
        }
    }
    ImGui::EndPopup();
    if (!chosen.empty()) {
        ctx.editor().addComponent(e, chosen);
    }
}

/// A slider for each of the model's morph targets, in place of the component's
/// two lists. False if the entity's model has none.
bool drawMorphSliders(Context& ctx, Entity e, MorphTargets& morphs, bool& committed) {
    const auto* mr = ctx.game->world().get<MeshRenderer>(e);
    RenderAssets3D* assets = ctx.game->renderAssets3D();
    const Model* model = mr != nullptr && assets != nullptr ? assets->model(mr->mesh) : nullptr;
    if (model == nullptr || !model->rig || model->rig->morphs.empty()) {
        return false;
    }
    std::set<std::string_view> shown; // meshes may share names
    for (const ModelMorph& morph : model->rig->morphs) {
        if (!shown.insert(morph.name).second) {
            continue;
        }
        ImGui::PushID(morph.name.c_str());
        const std::optional<float> now = heldMorphTarget(morphs, morph.name);
        bool held = now.has_value();
        if (ImGui::Checkbox("##held", &held)) {
            setMorphTarget(morphs, morph.name, held ? std::optional(0.0f) : std::nullopt);
            committed = true;
        }
        ImGui::SetItemTooltip("Hold this shape at a weight, whatever the animation does");
        ImGui::SameLine();
        ImGui::BeginDisabled(!held);
        float weight = now.value_or(morph.weight);
        if (ImGui::SliderFloat(morph.name.c_str(), &weight, 0.0f, 1.0f) && held) {
            setMorphTarget(morphs, morph.name, weight);
        }
        committed |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::EndDisabled();
        ImGui::PopID();
    }
    return true;
}

/// A widget for each uniform of the entity's shader, in place of the bare list of values. False if
/// the shader is missing or broken.
bool drawShaderValues(Context& ctx, SpriteShader& shader, bool& committed) {
    const Shader2D* loaded = shader.file.empty() ? nullptr : ctx.game->shaders().get(shader.file);
    if (loaded == nullptr) {
        return false;
    }
    if (!ctx.game->renderer().drawsShaders()) {
        ImGui::TextDisabled("Not shown: needs \"gpu\": true in game.json");
    }
    const auto row = [&](const std::string& name, const auto& widget) {
        ImGui::PushID(name.c_str());
        widget();
        committed |= ImGui::IsItemDeactivatedAfterEdit();
        if (shader.values.contains(name)) {
            ImGui::SameLine();
            if (ImGui::SmallButton("x")) {
                shader.values.erase(name);
                committed = true;
            }
            ImGui::SetItemTooltip("Back to what the shader says");
        }
        ImGui::PopID();
    };
    for (const ShaderParameter& p : loaded->parameters()) {
        row(p.name, [&] {
            const auto it = shader.values.find(p.name);
            const auto* own =
                it != shader.values.end() ? std::get_if<std::vector<float>>(&it->second) : nullptr;
            std::vector<float> now =
                own != nullptr && own->size() == p.initial.size() ? *own : p.initial;
            const bool color = p.components >= 3 && (p.name.find("color") != std::string::npos ||
                                                     p.name.find("colour") != std::string::npos);
            constexpr ImGuiColorEditFlags kFlags = ImGuiColorEditFlags_Float;
            bool changed = false;
            if (color) {
                changed = p.components == 3 ? ImGui::ColorEdit3(p.name.c_str(), now.data(), kFlags)
                                            : ImGui::ColorEdit4(p.name.c_str(), now.data(), kFlags);
            } else {
                changed = ImGui::DragScalarN(p.name.c_str(), ImGuiDataType_Float, now.data(),
                                             p.components, p.integer ? 0.1f : 0.01f, nullptr,
                                             nullptr, p.integer ? "%.0f" : "%.3f");
            }
            if (changed) {
                shader.values[p.name] = std::move(now);
            }
        });
    }
    for (const std::string& name : loaded->textures()) {
        row(name, [&] {
            const auto it = shader.values.find(name);
            const auto* own =
                it != shader.values.end() ? std::get_if<std::string>(&it->second) : nullptr;
            std::string path = own != nullptr ? *own : std::string();
            const bool typed = ImGui::InputText(name.c_str(), &path);
            const bool dropped = acceptAssetDrop(path);
            if (typed || dropped) {
                shader.values[name] = path;
            }
            committed |= dropped;
        });
    }
    return true;
}

} // namespace

void drawInspectorPanel(Context& ctx) {
    if (!ctx.showInspector) {
        return;
    }
    if (!ImGui::Begin("Inspector", &ctx.showInspector)) {
        ImGui::End();
        return;
    }
    EditorState& ed = ctx.editor();
    World& world = ctx.game->world();
    const Entity e = ed.selected();
    drawBrushInspector(ctx);
    if (!world.alive(e)) {
        ImGui::TextDisabled("Select an entity in the Scene or the Hierarchy.");
        ImGui::End();
        return;
    }

    std::string name(world.nameOf(e));
    ImGui::SetNextItemWidth(-60.0f);
    // ImGui keeps the text being typed; apply it once the field is left or Enter is pressed.
    ImGui::InputText("name", &name);
    if (ImGui::IsItemDeactivatedAfterEdit()) {
        ed.rename(e, name);
    }
    ImGui::TextDisabled("entity %u (generation %u)", e.index, e.generation);
    if (ed.playing()) {
        ImGui::TextColored({1.0f, 0.75f, 0.35f, 1.0f}, "Playing: changes are lost on Stop.");
    }
    ImGui::Separator();

    bool committed = false;
    std::string toRemove;
    for (const auto& info : world.registry().all()) {
        if (info->name == "Name") {
            continue;
        }
        void* component = info->get(world, e);
        if (component == nullptr) {
            continue;
        }
        ImGui::PushID(info->name.c_str());
        bool keep = true;
        const bool removable = !info->name.starts_with("LocalTransform");
        if (ImGui::CollapsingHeader(info->name.c_str(), removable ? &keep : nullptr,
                                    ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::PushItemWidth(-110.0f);
            if (info->fields.empty()) {
                ImGui::TextDisabled("(no fields)");
            }
            if (info->name == "Spline") {
                drawSplineInspector(ctx, committed);
            }
            if (info->name == "ParticleEmitter") {
                drawEmitterInspector(ctx, e);
            }
            const bool sliders =
                info->name == "MorphTargets" &&
                drawMorphSliders(ctx, e, *static_cast<MorphTargets*>(component), committed);
            for (const FieldInfo& field : info->fields) {
                if (sliders) {
                    break;
                }
                if (field.type == FieldType::Named && info->name == "SpriteShader" &&
                    drawShaderValues(ctx, *static_cast<SpriteShader*>(component), committed)) {
                    continue;
                }
                ImGui::PushID(field.name.c_str());
                // Re-fetch every time: an edit never moves a component, but be safe.
                drawField(field, info->get(world, e), committed);
                ImGui::PopID();
            }
            ImGui::PopItemWidth();
        }
        if (!keep) {
            toRemove = info->name;
        }
        ImGui::PopID();
    }
    ImGui::Spacing();
    addComponentButton(ctx, e);
    ImGui::End();

    if (!toRemove.empty()) {
        ed.removeComponent(e, toRemove);
    } else if (committed) {
        ed.commit();
    }
}

} // namespace splitter::editor
