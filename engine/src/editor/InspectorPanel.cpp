// The Inspector panel: the selected entity's name and every registered
// component on it, with editors for each field, plus Add Component.
#include "editor/EditorContext.hpp"
#include "splitter/core/Log.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/scene/Scene.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>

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
    // A new prefab path changes the entity's children, not just a field. The
    // field changes with every key typed, so remember the path from before.
    if (e != ctx.prefabEntity || !ImGui::IsAnyItemActive()) {
        const Prefab* prefab = world.get<Prefab>(e);
        ctx.prefabEntity = e;
        ctx.prefabPath = prefab != nullptr ? prefab->path : std::string();
    }
    const std::string prefabBefore = ctx.prefabPath;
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
            for (const FieldInfo& field : info->fields) {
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

    Prefab* prefabAfter = world.get<Prefab>(e);
    if (!toRemove.empty()) {
        ed.removeComponent(e, toRemove);
    } else if (committed && prefabAfter != nullptr && prefabAfter->path != prefabBefore) {
        const std::string path = prefabAfter->path;
        prefabAfter->path = prefabBefore; // setPrefab needs to know what it was
        std::string error;
        if (!ed.setPrefab(e, path, &error)) {
            log::error("Cannot use prefab '{}': {}", path, error);
        }
    } else if (committed) {
        ed.commit();
    }
}

} // namespace splitter::editor
