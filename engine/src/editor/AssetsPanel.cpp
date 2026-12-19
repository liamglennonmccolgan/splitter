// The Assets panel: the game's asset folder as a tree. Drag a file onto an
// inspector field or into the scene view; double-click a scene to open it,
// or any other file to open it in its usual program.
#include "editor/EditorContext.hpp"
#include "splitter/runtime/Game.hpp"

#include <SDL3/SDL.h>
#include <imgui.h>
#include <imgui_stdlib.h>

#include <filesystem>

namespace splitter::editor {

namespace {

bool hasExtension(std::string_view path, std::string_view ext) {
    return path.size() >= ext.size() &&
           path.compare(path.size() - ext.size(), ext.size(), ext) == 0;
}

bool isImage(std::string_view path) {
    return hasExtension(path, ".png") || hasExtension(path, ".jpg") || hasExtension(path, ".jpeg");
}

/// A JSON file with an "entities" list is a scene.
bool isScene(Context& ctx, const std::string& path) {
    return isSceneFile(ctx, path);
}

void openExternally(Context& ctx, const std::string& path) {
    const std::filesystem::path file = std::filesystem::absolute(ctx.game->assets().resolve(path));
    const std::string url = "file://" + file.generic_string();
    if (!SDL_OpenURL(url.c_str())) {
        log::warn("Cannot open '{}': {}", path, SDL_GetError());
    }
}

void previewTooltip(Context& ctx, const AssetEntry& entry) {
    if (!isImage(entry.path) || !ImGui::BeginItemTooltip()) {
        return;
    }
    const Texture* texture = ctx.game->textures().get(entry.path);
    if (texture != nullptr && texture->gpu() != nullptr) {
        const float w = static_cast<float>(texture->width());
        const float h = static_cast<float>(texture->height());
        const float scale = std::min(1.0f, 256.0f / std::max(w, h));
        ImGui::Image(ImTextureRef(reinterpret_cast<ImTextureID>(texture->gpu())),
                     {w * scale, h * scale});
        ImGui::Text("%d x %d", texture->width(), texture->height());
    } else {
        ImGui::TextUnformatted(entry.path.c_str());
    }
    ImGui::EndTooltip();
}

bool matches(const AssetEntry& entry, const std::string& filter) {
    if (filter.empty() || entry.path.find(filter) != std::string::npos) {
        return true;
    }
    for (const auto& child : entry.children) {
        if (matches(child, filter)) {
            return true;
        }
    }
    return false;
}

void drawEntry(Context& ctx, const AssetEntry& entry) {
    if (!matches(entry, ctx.assetFilter)) {
        return;
    }
    if (entry.folder) {
        const ImGuiTreeNodeFlags flags =
            ctx.assetFilter.empty() ? ImGuiTreeNodeFlags_None : ImGuiTreeNodeFlags_DefaultOpen;
        if (ImGui::TreeNodeEx(entry.path.c_str(), flags, "%s/", entry.name.c_str())) {
            for (const auto& child : entry.children) {
                drawEntry(ctx, child);
            }
            ImGui::TreePop();
        }
        return;
    }
    const bool current = entry.path == ctx.editor().scenePath();
    const ImGuiTreeNodeFlags flags =
        ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen |
        ImGuiTreeNodeFlags_SpanAvailWidth |
        (ctx.selectedAsset == entry.path ? ImGuiTreeNodeFlags_Selected : ImGuiTreeNodeFlags_None);
    if (current) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4{0.55f, 0.8f, 1.0f, 1.0f});
    }
    ImGui::TreeNodeEx(entry.path.c_str(), flags, "%s", entry.name.c_str());
    if (current) {
        ImGui::PopStyleColor();
    }
    if (ImGui::IsItemClicked()) {
        ctx.selectedAsset = entry.path;
    }
    if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
        if (isScene(ctx, entry.path)) {
            ctx.requestOpen(entry.path);
        } else {
            openExternally(ctx, entry.path);
        }
    }
    if (ImGui::BeginDragDropSource()) {
        ImGui::SetDragDropPayload(kAssetPayload, entry.path.c_str(), entry.path.size() + 1);
        ImGui::TextUnformatted(entry.path.c_str());
        ImGui::EndDragDropSource();
    }
    previewTooltip(ctx, entry);
    if (ImGui::BeginPopupContextItem()) {
        if (isScene(ctx, entry.path) && ImGui::MenuItem("Open Scene")) {
            ctx.requestOpen(entry.path);
        }
        if (hasExtension(entry.path, ".json") && !isScene(ctx, entry.path) &&
            ImGui::MenuItem("Place in Scene")) {
            // Where the scene camera is looking.
            const Vec3 at = ctx.is3D() ? ctx.camera3D.focus
                                       : Vec3{ctx.camera2D.center.x, ctx.camera2D.center.y, 0.0f};
            std::string error;
            if (!ctx.editor().placePrefab(entry.path, at, &error).valid()) {
                log::error("Cannot place '{}': {}", entry.path, error);
            }
        }
        if (ImGui::MenuItem("Open With System")) {
            openExternally(ctx, entry.path);
        }
        if (ImGui::MenuItem("Copy Path")) {
            ImGui::SetClipboardText(entry.path.c_str());
        }
        ImGui::EndPopup();
    }
}

} // namespace

void drawAssetsPanel(Context& ctx) {
    if (!ctx.showAssets) {
        return;
    }
    if (!ImGui::Begin("Assets", &ctx.showAssets)) {
        ImGui::End();
        return;
    }
    if (ImGui::Button("Refresh")) {
        ctx.rescanAssets();
    }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::InputTextWithHint("##filter", "Filter", &ctx.assetFilter);
    ImGui::Separator();
    ImGui::BeginChild("tree");
    for (const auto& child : ctx.assets.children) {
        drawEntry(ctx, child);
    }
    ImGui::EndChild();
    ImGui::End();
}

bool isSceneFile(Context& ctx, const std::string& path) {
    if (!hasExtension(path, ".json")) {
        return false;
    }
    const auto text = ctx.game->assets().readText(path);
    return text && text->find("\"entities\"") != std::string::npos;
}

} // namespace splitter::editor
