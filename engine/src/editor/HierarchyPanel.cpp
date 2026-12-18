// The Hierarchy panel: every entity in the scene as a tree of parents and
// children, with a filter (which shows a flat list), selection, drag and drop
// to reparent, and a context menu to add a child, duplicate, or delete.
#include "editor/EditorContext.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/runtime/Game.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>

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
        if (info->name == "Name" || info->name == "Transform2D" || info->name == "Transform3D" ||
            info->name.starts_with("LocalTransform")) {
            continue;
        }
        if (info->get(world, e) != nullptr) {
            return info->name;
        }
    }
    return {};
}

constexpr const char* kDragType = "SPLITTER_ENTITY";

/// What the panel will change once the list is drawn.
struct Pending {
    Entity duplicate = kNullEntity;
    Entity destroy = kNullEntity;
    Entity createChildOf = kNullEntity;
    Entity reparent = kNullEntity;
    Entity newParent = kNullEntity;
    bool reparentToRoot = false;
};

/// Selection, framing, the context menu, and the kind hint for one row.
void rowInteractions(Context& ctx, World& world, Entity e, Pending& pending) {
    EditorState& ed = ctx.editor();
    if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen()) {
        ed.select(e);
    }
    if (ed.selected() == e && ImGui::IsItemHovered() &&
        ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        ctx.frameSelected();
    }
    if (ImGui::BeginDragDropSource()) {
        const std::uint64_t bits = e.toBits();
        ImGui::SetDragDropPayload(kDragType, &bits, sizeof(bits));
        const std::string_view name = world.nameOf(e);
        ImGui::Text("Move %.*s", static_cast<int>(name.size()), name.data());
        ImGui::EndDragDropSource();
    }
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kDragType)) {
            std::uint64_t bits = 0;
            std::memcpy(&bits, payload->Data, sizeof(bits));
            pending.reparent = Entity::fromBits(bits);
            pending.newParent = e;
        }
        ImGui::EndDragDropTarget();
    }
    if (ImGui::BeginPopupContextItem()) {
        ed.select(e);
        if (ImGui::MenuItem("Frame", "F")) {
            ctx.frameSelected();
        }
        if (ImGui::MenuItem("Add child")) {
            pending.createChildOf = e;
        }
        if (world.parentOf(e).valid() && ImGui::MenuItem("Move to top level")) {
            pending.reparent = e;
            pending.reparentToRoot = true;
        }
        if (ImGui::MenuItem("Duplicate", "Ctrl+D")) {
            pending.duplicate = e;
        }
        if (ImGui::MenuItem("Delete", "Delete")) {
            pending.destroy = e;
        }
        ImGui::EndPopup();
    }
    const std::string_view kind = kindOf(world, e);
    if (!kind.empty()) {
        ImGui::SameLine();
        ImGui::TextDisabled("%.*s", static_cast<int>(kind.size()), kind.data());
    }
}

std::string labelOf(World& world, Entity e) {
    const std::string_view name = world.nameOf(e);
    return name.empty() ? "(entity " + std::to_string(e.index) + ")" : std::string(name);
}

/// One entity and, when its node is open, its children.
void drawTreeNode(Context& ctx, World& world, Entity e, Pending& pending) {
    EditorState& ed = ctx.editor();
    const auto& children = world.childrenOf(e);
    ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow |
                               ImGuiTreeNodeFlags_OpenOnDoubleClick |
                               ImGuiTreeNodeFlags_SpanAvailWidth;
    if (children.empty()) {
        flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
    }
    if (ed.selected() == e) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }
    // Picking a child in the scene opens the branches down to it.
    if (ed.selected().valid() && world.isDescendant(ed.selected(), e)) {
        ImGui::SetNextItemOpen(true, ImGuiCond_Always);
    }
    ImGui::PushID(static_cast<int>(e.index));
    const bool open = ImGui::TreeNodeEx("##node", flags, "%s", labelOf(world, e).c_str());
    rowInteractions(ctx, world, e, pending);
    if (open && !children.empty()) {
        for (const Entity child : children) {
            drawTreeNode(ctx, world, child, pending);
        }
        ImGui::TreePop();
    }
    ImGui::PopID();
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
    Pending pending;
    if (ctx.hierarchyFilter.empty()) {
        for (const Entity e : world.entities()) {
            if (!world.parentOf(e).valid()) {
                drawTreeNode(ctx, world, e, pending);
            }
        }
        // Dropping below the tree moves an entity to the top level.
        const ImVec2 rest = ImGui::GetContentRegionAvail();
        ImGui::InvisibleButton("##top level", {std::max(rest.x, 1.0f), std::max(rest.y, 24.0f)});
        if (ImGui::BeginDragDropTarget()) {
            if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kDragType)) {
                std::uint64_t bits = 0;
                std::memcpy(&bits, payload->Data, sizeof(bits));
                pending.reparent = Entity::fromBits(bits);
                pending.reparentToRoot = true;
            }
            ImGui::EndDragDropTarget();
        }
    } else {
        // Filtered: a flat, clipped list of matches, so 10,000 entities stay fast.
        std::vector<Entity> shown;
        for (const Entity e : world.entities()) {
            if (containsIgnoringCase(world.nameOf(e), ctx.hierarchyFilter) ||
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
                ImGui::Selectable(labelOf(world, e).c_str(), ed.selected() == e);
                rowInteractions(ctx, world, e, pending);
                ImGui::PopID();
            }
        }
    }
    ImGui::EndChild();
    // Change the world only after the list is drawn.
    if (pending.duplicate.valid()) {
        ed.duplicate(pending.duplicate);
    }
    if (pending.destroy.valid()) {
        ed.destroy(pending.destroy);
    }
    if (pending.createChildOf.valid()) {
        ed.createEntity("entity", {}, pending.createChildOf);
    }
    if (pending.reparent.valid()) {
        ed.setParent(pending.reparent, pending.reparentToRoot ? kNullEntity : pending.newParent);
    }
    ImGui::End();
}

} // namespace splitter::editor
