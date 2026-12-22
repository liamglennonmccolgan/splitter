// The brushes in the scene view: sculpting and painting terrain, and scattering
// prefabs. The changes themselves are made by EditorState and the functions in
// terrain/TerrainBrush.hpp.
#include "editor/EditorContext.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/terrain/Terrain.hpp"
#include "splitter/terrain/TerrainBrush.hpp"
#include "splitter/terrain/TerrainSystem.hpp"

#include <imgui.h>
#include <imgui_stdlib.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace splitter::editor {

namespace {

constexpr float kFar = 5000.0f;
constexpr ImU32 kRing = IM_COL32(255, 220, 90, 255);
constexpr ImU32 kCore = IM_COL32(255, 220, 90, 110);

struct Tool {
    BrushTool tool;
    const char* name;
    const char* label;
    const char* hint;
};
constexpr Tool kTools[] = {
    {BrushTool::Raise, "raise", "Raise", "Drag to raise the ground. With Ctrl, lower it."},
    {BrushTool::Level, "level", "Level", "Drag to bring the ground to the height where the drag began."},
    {BrushTool::Smooth, "smooth", "Smooth", "Drag to even out bumps. Shift does this with any brush."},
    {BrushTool::Roughen, "roughen", "Roughen", "Drag to add natural bumps. With Ctrl, the opposite ones."},
    {BrushTool::Paint, "paint", "Paint", "Drag to paint a mask, which layers and foliage follow.\n"
                                "With Ctrl, wipe it."},
    {BrushTool::Holes, "holes", "Holes", "Drag to cut holes. With Ctrl, close them."},
};
constexpr Tool kScatter{BrushTool::Scatter, "scatter", "Scatter prefabs",
                        "Drag to place copies of a prefab. With Ctrl, remove them."};

bool sculpts(BrushTool tool) {
    return tool != BrushTool::None && tool != BrushTool::Scatter;
}

/// The nearest thing with a surface along a ray: terrain, or a model's triangles.
std::optional<std::pair<Vec3, Vec3>> surfaceAlong(Context& ctx, const Ray& ray, Entity skip) {
    World& world = ctx.game->world();
    std::optional<std::pair<Vec3, Vec3>> best;
    float distance = kFar;
    if (const auto hit = raycastTerrain(world, ray, kFar)) {
        best = {hit->position, hit->normal};
        distance = hit->distance;
    }
    const auto bounds = ctx.modelBounds();
    const auto exact = ctx.exactPick();
    for (const Entity e : world.query<MeshRenderer, Transform3D>()) {
        bool skipped = false;
        for (Entity up = e; up.valid(); up = world.parentOf(up)) {
            skipped = skipped || up == skip;
        }
        const auto box = skipped ? std::nullopt : bounds3D(world, e, bounds, 0.0f);
        const auto near = box ? intersect(ray, *box) : std::nullopt;
        if (!near || (*near >= distance && !box->contains(ray.origin))) {
            continue;
        }
        const auto hit = exact(e, ray);
        if (!hit || *hit >= distance) {
            continue;
        }
        distance = *hit;
        // The slope, from two more rays close by.
        const Vec3 at = ray.at(distance);
        const Vec3 side = normalize(cross(ray.direction, std::abs(ray.direction.y) > 0.9f
                                                             ? Vec3{1.0f, 0.0f, 0.0f}
                                                             : kUp));
        const Vec3 other = cross(side, ray.direction);
        constexpr float kStep = 0.01f;
        const auto a = exact(e, {ray.origin + side * kStep, ray.direction});
        const auto b = exact(e, {ray.origin + other * kStep, ray.direction});
        Vec3 normal = kUp;
        if (a && b) {
            normal = normalize(cross(side * kStep + ray.direction * (*a - distance),
                                     other * kStep + ray.direction * (*b - distance)));
            if (dot(normal, ray.direction) > 0.0f) {
                normal = normal * -1.0f;
            }
        }
        best = {at, normal};
    }
    return best;
}

/// The terrain the brushes work on: the selection's.
Entity brushTerrain(Context& ctx) {
    World& world = ctx.game->world();
    const Entity terrain = terrainOf(world, ctx.editor().selected());
    return world.has<TerrainGround>(terrain) ? terrain : kNullEntity;
}

/// The place under the mouse a brush would work on.
std::optional<Vec3> brushPoint(Context& ctx) {
    World& world = ctx.game->world();
    const Ray ray = ctx.camera3D.ray(ctx.mousePixels(), ctx.viewportPixels());
    if (ctx.brush.tool == BrushTool::Scatter) {
        const auto hit = surfaceAlong(ctx, ray, ctx.editor().scatterGroup(ctx.brush.scatter.prefab));
        return hit ? std::optional(hit->first) : std::nullopt;
    }
    const Entity terrain = brushTerrain(ctx);
    if (!terrain.valid()) {
        return std::nullopt;
    }
    // Holes are ground to a brush, or they could not be closed again.
    const Mat4 matrix = world.get<Transform3D>(terrain)->matrix();
    const Mat4 back = inverse(matrix);
    const Ray local{transformPoint(back, ray.origin), transformDirection(back, ray.direction)};
    const auto t = world.get<TerrainGround>(terrain)->data.raycast(local, kFar);
    return t ? std::optional(ray.at(*t)) : std::nullopt;
}

void drawRing(Context& ctx, ImDrawList* draw, Vec3 center, float radius, ImU32 color) {
    World& world = ctx.game->world();
    constexpr int kPoints = 64;
    std::optional<ImVec2> previous;
    for (int i = 0; i <= kPoints; ++i) {
        const float angle = 2.0f * kPi * static_cast<float>(i) / kPoints;
        Vec3 p = center + Vec3{std::cos(angle) * radius, 0.0f, std::sin(angle) * radius};
        if (const auto ground = terrainAt(world, p)) {
            p.y = ground->position.y;
        }
        const auto pixel = ctx.camera3D.worldToScreen(p, ctx.viewportPixels());
        const auto at = pixel ? std::optional(ctx.toScreen(*pixel)) : std::nullopt;
        if (at && previous) {
            draw->AddLine(*previous, *at, color, 2.0f);
        }
        previous = at;
    }
}

void applyBrush(Context& ctx, Vec3 point, float seconds) {
    EditorState& ed = ctx.editor();
    World& world = ctx.game->world();
    BrushState& b = ctx.brush;
    const ImGuiIO& io = ImGui::GetIO();
    if (b.tool == BrushTool::Scatter) {
        if (io.KeyCtrl) {
            ed.eraseScattered(b.scatter.prefab, point, b.radius);
            return;
        }
        const Entity group = ed.scatterGroup(b.scatter.prefab);
        ed.scatter(b.scatter, point, b.radius, [&](Vec3 at) {
            // From a little above the brush's middle, so a roof high over it does not catch them.
            const Vec3 from{at.x, point.y + b.radius + 1.0f, at.z};
            return surfaceAlong(ctx, {from, {0.0f, -1.0f, 0.0f}}, group);
        });
        return;
    }
    const Entity terrain = brushTerrain(ctx);
    const PlacedBrush at =
        placeBrush(*world.get<Transform3D>(terrain), point, b.radius, b.hardness);
    const float amount = (io.KeyCtrl ? -1.0f : 1.0f) * b.strength * seconds;
    // How far toward its goal a brush gets this frame: about nine tenths in a
    // second at a strength of 2.
    const float share = 1.0f - std::exp(-b.strength * seconds * 1.2f);
    const std::string holes = world.get<Terrain>(terrain)->holes;
    ed.editTerrain(terrain, [&](TerrainData& data) {
        if (io.KeyShift) {
            terrain::smooth(data, at.brush, clamp(share * 6.0f, 0.0f, 1.0f));
            return;
        }
        switch (b.tool) {
        case BrushTool::Raise:
            terrain::raise(data, at.brush, amount / at.up);
            break;
        case BrushTool::Level:
            terrain::level(data, at.brush, b.levelHeight, clamp(share * 3.0f, 0.0f, 1.0f));
            break;
        case BrushTool::Smooth:
            terrain::smooth(data, at.brush, clamp(share * 6.0f, 0.0f, 1.0f));
            break;
        case BrushTool::Roughen:
            terrain::roughen(data, at.brush, amount / at.up, b.bumpSize);
            break;
        case BrushTool::Paint:
            if (!b.mask.empty()) {
                terrain::paint(data, b.mask, at.brush, io.KeyCtrl ? 0.0f : b.paintValue,
                               clamp(share * 3.0f, 0.0f, 1.0f));
            }
            break;
        case BrushTool::Holes: {
            TerrainBrush sharp = at.brush;
            sharp.hardness = 1.0f;
            terrain::paint(data, holes.empty() ? "holes" : holes, sharp, io.KeyCtrl ? 0.0f : 1.0f,
                           1.0f);
            break;
        }
        default:
            break;
        }
    });
}

void toolButton(Context& ctx, const Tool& tool) {
    BrushState& b = ctx.brush;
    const bool active = b.tool == tool.tool;
    if (active) {
        ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
    }
    if (ImGui::Button(tool.label)) {
        b.tool = active ? BrushTool::None : tool.tool;
    }
    if (active) {
        ImGui::PopStyleColor();
    }
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("%s", tool.hint);
    }
}

void maskChooser(Context& ctx, Entity terrain) {
    BrushState& b = ctx.brush;
    World& world = ctx.game->world();
    const TerrainData& data = world.get<TerrainGround>(terrain)->data;
    // Selecting a layer or foliage picks the mask that places it.
    if (const Entity e = ctx.editor().selected(); e != b.maskFrom) {
        b.maskFrom = e;
        const auto* layer = world.get<TerrainLayer>(e);
        const auto* foliage = world.get<Foliage>(e);
        const std::string own = layer != nullptr     ? layer->mask
                                : foliage != nullptr ? foliage->mask
                                                     : std::string();
        b.mask = own.empty() ? b.mask : own;
    }
    if (ImGui::BeginCombo("mask", b.mask.empty() ? "(choose or add one)" : b.mask.c_str())) {
        for (const std::string& name : data.masks()) {
            if (ImGui::Selectable(name.c_str(), name == b.mask)) {
                b.mask = name;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::InputTextWithHint("##new mask", "New mask", &b.newMask);
    ImGui::SameLine();
    if (ImGui::Button("Add") && !b.newMask.empty()) {
        ctx.editor().editTerrain(terrain, [&](TerrainData& d) { d.addMask(b.newMask); });
        ctx.editor().commit();
        b.mask = std::exchange(b.newMask, {});
    }
    ImGui::BeginDisabled(data.maskIndex(b.mask) < 0);
    if (ImGui::Button("Delete mask")) {
        ctx.editor().editTerrain(terrain, [&](TerrainData& d) { d.removeMask(b.mask); });
        ctx.editor().commit();
        b.mask.clear();
    }
    ImGui::EndDisabled();
}

void assetInput(const char* label, std::string& value) {
    ImGui::InputText(label, &value);
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetPayload)) {
            value = static_cast<const char*>(payload->Data);
        }
        ImGui::EndDragDropTarget();
    }
}

void importControls(Context& ctx, Entity terrain) {
    BrushState& b = ctx.brush;
    if (!ImGui::TreeNode("Import an image")) {
        return;
    }
    assetInput("image", b.importPath);
    ImGui::DragFloatRange2("black, white", &b.importLow, &b.importHigh, 0.1f, 0.0f, 0.0f,
                           "%.1f m");
    std::string error;
    ImGui::BeginDisabled(b.importPath.empty());
    bool failed = false;
    if (ImGui::Button("As heights")) {
        failed = !ctx.editor().importTerrainImage(terrain, b.importPath, {}, b.importLow,
                                                  b.importHigh, &error);
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(b.mask.empty());
    if (ImGui::Button("As the chosen mask")) {
        failed = !ctx.editor().importTerrainImage(terrain, b.importPath, b.mask, 0.0f, 1.0f,
                                                  &error);
    }
    ImGui::EndDisabled();
    ImGui::EndDisabled();
    if (failed) {
        log::error("Import: {}", error);
    }
    ImGui::TreePop();
}

} // namespace

BrushTool brushNamed(std::string_view name) {
    for (const Tool& tool : kTools) {
        if (name == tool.name) {
            return tool.tool;
        }
    }
    return name == kScatter.name ? kScatter.tool : BrushTool::None;
}

bool brushActive(Context& ctx) {
    if (ctx.brush.tool == BrushTool::None || !ctx.is3D() || ctx.editor().playing()) {
        return false;
    }
    return ctx.brush.tool == BrushTool::Scatter || brushTerrain(ctx).valid();
}

void updateBrush(Context& ctx, ImDrawList* draw, bool hovered, bool active) {
    BrushState& b = ctx.brush;
    EditorState& ed = ctx.editor();
    const bool down = ImGui::IsMouseDown(ImGuiMouseButton_Left) && active;
    const auto point = hovered || down ? brushPoint(ctx) : std::nullopt;
    if (point) {
        drawRing(ctx, draw, *point, b.radius, kRing);
        if (sculpts(b.tool) && b.tool != BrushTool::Holes && b.hardness > 0.02f) {
            drawRing(ctx, draw, *point, b.radius * b.hardness, kCore);
        }
    }
    if (down && point) {
        if (!b.stroking) {
            b.stroking = true;
            if (const Entity terrain = brushTerrain(ctx); terrain.valid()) {
                const Mat4 matrix = ctx.game->world().get<Transform3D>(terrain)->matrix();
                b.levelHeight = transformPoint(inverse(matrix), *point).y;
            }
        }
        applyBrush(ctx, *point, std::min(ImGui::GetIO().DeltaTime, 0.1f));
    } else if (!down && b.stroking) {
        // The stroke ended: one undo step for all of it.
        b.stroking = false;
        ed.commit();
    }
}

void drawBrushInspector(Context& ctx) {
    BrushState& b = ctx.brush;
    const Entity terrain = brushTerrain(ctx);
    if (!ctx.is3D() || (!terrain.valid() && b.tool != BrushTool::Scatter)) {
        return;
    }
    ImGui::PushID("brush");
    if (!ImGui::CollapsingHeader("Brushes", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::PopID();
        return;
    }
    if (ctx.editor().playing()) {
        ImGui::TextDisabled("Stop the game to use brushes.");
        ImGui::PopID();
        return;
    }
    ImGui::PushItemWidth(-110.0f);
    if (terrain.valid()) {
        int column = 0;
        for (const Tool& tool : kTools) {
            if (column++ % 3 != 0) {
                ImGui::SameLine();
            }
            toolButton(ctx, tool);
        }
    }
    toolButton(ctx, kScatter);
    if (b.tool != BrushTool::None) {
        ImGui::DragFloat("radius", &b.radius, 0.1f, 0.1f, 500.0f, "%.1f m",
                         ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp);
    }
    if (sculpts(b.tool) && b.tool != BrushTool::Holes) {
        ImGui::SliderFloat("strength", &b.strength, 0.1f, 30.0f, "%.1f",
                           ImGuiSliderFlags_Logarithmic);
        ImGui::SliderFloat("hardness", &b.hardness, 0.0f, 1.0f, "%.2f");
    }
    if (b.tool == BrushTool::Roughen) {
        ImGui::DragFloat("bump size", &b.bumpSize, 0.1f, 0.2f, 500.0f, "%.1f m");
    }
    if (b.tool == BrushTool::Paint) {
        ImGui::SliderFloat("amount", &b.paintValue, 0.0f, 1.0f, "%.2f");
        maskChooser(ctx, terrain);
    }
    if (b.tool == BrushTool::Scatter) {
        ScatterSettings& s = b.scatter;
        assetInput("prefab", s.prefab);
        ImGui::DragFloat("spacing", &s.spacing, 0.05f, 0.05f, 500.0f, "%.2f m");
        ImGui::DragFloatRange2("size", &s.scale.x, &s.scale.y, 0.01f, 0.01f, 100.0f, "%.2f x");
        ImGui::SliderFloat("align", &s.align, 0.0f, 1.0f, "%.2f");
        ImGui::DragFloat("offset", &s.offset, 0.01f, 0.0f, 0.0f, "%.2f m");
        float slope = radiansToDegrees(s.maxSlope);
        if (ImGui::SliderFloat("max slope", &slope, 0.0f, 90.0f, "%.0f deg")) {
            s.maxSlope = degreesToRadians(slope);
        }
        ImGui::Checkbox("turn at random", &s.randomTurn);
    }
    if (terrain.valid()) {
        const auto child = [&](const char* label, const char* name, const char* component) {
            if (ImGui::Button(label)) {
                ctx.editor().createEntity(name, {}, terrain);
                World& world = ctx.game->world();
                world.add<MeshRenderer>(ctx.editor().selected()).roughness = 0.95f;
                ctx.editor().addComponent(ctx.editor().selected(), component);
            }
        };
        child("Add layer", "layer", "TerrainLayer");
        ImGui::SameLine();
        child("Add foliage", "foliage", "Foliage");
        importControls(ctx, terrain);
    }
    ImGui::PopItemWidth();
    ImGui::Separator();
    ImGui::PopID();
}

std::optional<Vec3> groundUnderMouse(Context& ctx) {
    const Ray ray = ctx.camera3D.ray(ctx.mousePixels(), ctx.viewportPixels());
    const auto hit = raycastTerrain(ctx.game->world(), ray, kFar);
    return hit ? std::optional(hit->position) : std::nullopt;
}

} // namespace splitter::editor
