// The Hierarchy panel: every entity in the scene, with a filter, selection,
// and a context menu to duplicate or delete.
#include "editor/EditorContext.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/runtime/Game.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>

namespace splitter::editor {

namespace {

bool containsIgnoringCase(std::string_view text, std::string_view part) {
    if (part.empty()) {
        return true;
    }
    const auto it =
        std::search(text.begin(), text.end(), part.begin(), part.end(), [](char a, char b) {
            return std::tolower(static_cast<unsigned char>(a)) ==
                   std::tolower(static_cast<unsigned char>(b));
        });
    return it != text.end();
}

/// The first registered component other than Name and the transforms: a hint
/// of what the entity is ("Sprite", "Camera3D").
std::string_view kindOf(World& world, Entity e) {
    for (const auto& info : world.registry().all()) {
        if (info->name == "Name" || info->name == "Transform2D" || info->name == "Transform3D") {
            continue;
        }
        if (info->get(world, e) != nullptr) {
            return info->name;
        }
    }
    return {};
}

} // namespace

void drawHierarchyPanel(Context& ctx) {
    if (!ctx.showHierarchy) {
        return;
    }
    if (!ImGui::Begin("Hierarchy", &ctx.showHierarchy)) {
        ImGui::End();
        return;
    }
    EditorState& ed = ctx.editor();
    World& world = ctx.game->world();

    if (ImGui::Button("+ Entity")) {
        const Vec3 at = ctx.is3D() ? ctx.camera3D.focus
                                   : Vec3{ctx.camera2D.center.x, ctx.camera2D.center.y, 0.0f};
        ed.createEntity("entity", at);
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##filter", "Filter by name or component", &ctx.hierarchyFilter);
    ImGui::Separator();

    ImGui::BeginChild("entities");
    const auto entities = world.entities();
    Entity toDuplicate = kNullEntity;
    Entity toDelete = kNullEntity;
    // Clipped list: only visible rows are drawn, so 10,000 entities stay fast.
    std::vector<Entity> shown;
    shown.reserve(entities.size());
    for (const Entity e : entities) {
        if (ctx.hierarchyFilter.empty() ||
            containsIgnoringCase(world.nameOf(e), ctx.hierarchyFilter) ||
            containsIgnoringCase(kindOf(world, e), ctx.hierarchyFilter)) {
            shown.push_back(e);
        }
    }
    ImGuiListClipper clipper;
    clipper.Begin(static_cast<int>(shown.size()));
    while (clipper.Step()) {
        for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row) {
            const Entity e = shown[static_cast<std::size_t>(row)];
            ImGui::PushID(static_cast<int>(e.index));
            const std::string_view name = world.nameOf(e);
            const std::string label =
                name.empty() ? "(entity " + std::to_string(e.index) + ")" : std::string(name);
            if (ImGui::Selectable(label.c_str(), ed.selected() == e)) {
                ed.select(e);
            }
            if (ed.selected() == e && ImGui::IsItemHovered() &&
                ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
                ctx.frameSelected();
            }
            if (ImGui::BeginPopupContextItem()) {
                ed.select(e);
                if (ImGui::MenuItem("Frame", "F")) {
                    ctx.frameSelected();
                }
                if (ImGui::MenuItem("Duplicate", "Ctrl+D")) {
                    toDuplicate = e;
                }
                if (ImGui::MenuItem("Delete", "Delete")) {
                    toDelete = e;
                }
                ImGui::EndPopup();
            }
            const std::string_view kind = kindOf(world, e);
            if (!kind.empty()) {
                ImGui::SameLine();
                ImGui::TextDisabled("%.*s", static_cast<int>(kind.size()), kind.data());
            }
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    // Change the world only after the list is drawn.
    if (toDuplicate != kNullEntity) {
        ed.duplicate(toDuplicate);
    }
    if (toDelete != kNullEntity) {
        ed.destroy(toDelete);
    }
    ImGui::End();
}

} // namespace splitter::editor
