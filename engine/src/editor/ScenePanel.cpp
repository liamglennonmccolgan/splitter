// The Scene panel: a see-through window the game draws into, with the editor
// camera's controls, click-to-select, selection outlines, entity markers, a
// grid, transform gizmos, and asset drops.
#include "editor/EditorContext.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/render/Components.hpp"
#include "splitter/render/Components3D.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/spline/Spline.hpp"
#include "splitter/terrain/Terrain.hpp"

#include <ImGuizmo.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <cstdio>
#include <filesystem>

namespace splitter::editor {

namespace {

constexpr ImU32 kSelectionColor = IM_COL32(255, 160, 40, 255);
constexpr ImU32 kMarkerColor = IM_COL32(220, 220, 255, 200);
constexpr ImU32 kGridMinor = IM_COL32(255, 255, 255, 22);
constexpr ImU32 kGridMajor = IM_COL32(255, 255, 255, 48);

bool hasExtension(std::string_view path, std::string_view ext) {
    return path.size() >= ext.size() &&
           path.compare(path.size() - ext.size(), ext.size(), ext) == 0;
}

/// A short label for entities that draw nothing themselves.
const char* markerLabel(World& world, Entity e) {
    if (world.has<Camera2D>(e) || world.has<Camera3D>(e)) {
        return "camera";
    }
    if (world.has<DirectionalLight>(e)) {
        return "sun";
    }
    if (world.has<PointLight>(e)) {
        return "light";
    }
    if (world.has<Spline>(e)) {
        return "spline";
    }
    if (terrainOf(world, e).valid() && (world.has<TerrainLayer>(e) || world.has<Foliage>(e))) {
        return nullptr;
    }
    if (world.has<Sprite>(e) || world.has<Tilemap>(e) || world.has<MeshRenderer>(e)) {
        return nullptr;
    }
    return "";
}

// --- 2D --------------------------------------------------------------------------------

void drawGrid2D(Context& ctx, ImDrawList* draw) {
    const Vec2 size = ctx.viewportPixels();
    const float ppu = size.y / ctx.camera2D.viewHeight;
    // Grid spacing: a power of ten world units, at least 12 pixels apart.
    float step = std::pow(10.0f, std::floor(std::log10(12.0f / ppu)) + 1.0f);
    while (step * ppu < 12.0f) {
        step *= 2.0f;
    }
    const Vec2 lo = ctx.camera2D.screenToWorld({0.0f, size.y}, size);
    const Vec2 hi = ctx.camera2D.screenToWorld({size.x, 0.0f}, size);
    for (float x = std::floor(lo.x / step) * step; x <= hi.x; x += step) {
        const float px = ctx.camera2D.worldToScreen({x, 0.0f}, size).x;
        const bool major = std::fmod(std::abs(x) + step * 0.5f, step * 10.0f) < step;
        draw->AddLine(ctx.toScreen({px, 0.0f}), ctx.toScreen({px, size.y}),
                      major ? kGridMajor : kGridMinor);
    }
    for (float y = std::floor(lo.y / step) * step; y <= hi.y; y += step) {
        const float py = ctx.camera2D.worldToScreen({0.0f, y}, size).y;
        const bool major = std::fmod(std::abs(y) + step * 0.5f, step * 10.0f) < step;
        draw->AddLine(ctx.toScreen({0.0f, py}), ctx.toScreen({size.x, py}),
                      major ? kGridMajor : kGridMinor);
    }
}

void drawRect2D(Context& ctx, ImDrawList* draw, Rect r, ImU32 color, float thickness) {
    const Vec2 size = ctx.viewportPixels();
    const Vec2 a = ctx.camera2D.worldToScreen({r.x, r.y + r.h}, size);
    const Vec2 b = ctx.camera2D.worldToScreen({r.x + r.w, r.y}, size);
    draw->AddRect(ctx.toScreen(a), ctx.toScreen(b), color, 0.0f, 0, thickness);
}

void drawMarkers2D(Context& ctx, ImDrawList* draw) {
    World& world = ctx.game->world();
    const Vec2 size = ctx.viewportPixels();
    world.each<Transform2D>([&](Entity e, Transform2D& t) {
        const char* label = markerLabel(world, e);
        if (label == nullptr) {
            return;
        }
        const ImVec2 p = ctx.toScreen(ctx.camera2D.worldToScreen(t.position, size));
        draw->AddCircle(p, 8.0f, kMarkerColor, 12, 1.5f);
        const std::string_view name = world.nameOf(e);
        draw->AddText({p.x + 10.0f, p.y - 7.0f}, kMarkerColor,
                      name.empty() ? label : std::string(name).c_str());
    });
}

Mat4 matrix2D(const Transform2D& t) {
    return Mat4::trs({t.position.x, t.position.y, 0.0f},
                     Quat::axisAngle({0.0f, 0.0f, 1.0f}, t.rotation), {t.scale.x, t.scale.y, 1.0f});
}

// --- 3D --------------------------------------------------------------------------------

/// A ground grid on y = 0 around the focus, spaced by a power of ten that suits the zoom.
void drawGrid3D(Context& ctx, ImDrawList* draw) {
    const float span = std::max(ctx.camera3D.distance, 1.0f);
    const float step = std::pow(10.0f, std::floor(std::log10(span / 4.0f)));
    constexpr int kLines = 40;
    const float half = step * kLines;
    const float cx = std::round(ctx.camera3D.focus.x / step) * step;
    const float cz = std::round(ctx.camera3D.focus.z / step) * step;
    for (int i = -kLines; i <= kLines; ++i) {
        const float x = cx + static_cast<float>(i) * step;
        const float z = cz + static_cast<float>(i) * step;
        const bool majorX = std::fmod(std::abs(x) + step * 0.5f, step * 10.0f) < step;
        const bool majorZ = std::fmod(std::abs(z) + step * 0.5f, step * 10.0f) < step;
        const ImU32 colorX = std::abs(x) < step * 0.5f ? IM_COL32(90, 140, 255, 110)
                             : majorX                  ? kGridMajor
                                                       : kGridMinor;
        const ImU32 colorZ = std::abs(z) < step * 0.5f ? IM_COL32(255, 90, 90, 110)
                             : majorZ                  ? kGridMajor
                                                       : kGridMinor;
        drawWorldLine(ctx, draw, {x, 0.0f, cz - half}, {x, 0.0f, cz + half}, colorX, 1.0f);
        drawWorldLine(ctx, draw, {cx - half, 0.0f, z}, {cx + half, 0.0f, z}, colorZ, 1.0f);
    }
}

void drawBox3D(Context& ctx, ImDrawList* draw, const Aabb& box, ImU32 color) {
    auto corner = [&](int i) {
        return Vec3{(i & 1) ? box.max.x : box.min.x, (i & 2) ? box.max.y : box.min.y,
                    (i & 4) ? box.max.z : box.min.z};
    };
    constexpr int kEdges[12][2] = {{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
                                   {4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}};
    for (const auto& edge : kEdges) {
        drawWorldLine(ctx, draw, corner(edge[0]), corner(edge[1]), color, 1.5f);
    }
}

void drawMarkers3D(Context& ctx, ImDrawList* draw) {
    World& world = ctx.game->world();
    const Vec2 size = ctx.viewportPixels();
    world.each<Transform3D>([&](Entity e, Transform3D& t) {
        const char* label = markerLabel(world, e);
        if (label == nullptr) {
            return;
        }
        const auto pixel = ctx.camera3D.worldToScreen(t.position, size);
        if (!pixel) {
            return;
        }
        const ImVec2 p = ctx.toScreen(*pixel);
        draw->AddCircle(p, 8.0f, kMarkerColor, 12, 1.5f);
        if (world.has<Camera3D>(e) || world.has<DirectionalLight>(e)) {
            // Show which way it faces.
            if (const auto tip =
                    ctx.camera3D.worldToScreen(t.position + t.forward() * 1.5f, size)) {
                draw->AddLine(p, ctx.toScreen(*tip), kMarkerColor, 1.5f);
            }
        }
        const std::string_view name = world.nameOf(e);
        draw->AddText({p.x + 10.0f, p.y - 7.0f}, kMarkerColor,
                      name.empty() ? label : std::string(name).c_str());
    });
}

/// Where to put something dropped on the scene: on terrain, on the ground (y = 0)
/// or, failing that, in front of the camera.
Vec3 dropPoint(Context& ctx) {
    if (const auto ground = groundUnderMouse(ctx)) {
        return *ground;
    }
    const Ray ray = ctx.camera3D.ray(ctx.mousePixels(), ctx.viewportPixels());
    if (const auto t = intersect(ray, Plane{kUp, 0.0f}); t && *t < 1000.0f) {
        return ray.at(*t);
    }
    return ray.at(ctx.camera3D.distance);
}

// --- Input -------------------------------------------------------------------------------

void cameraControls(Context& ctx, bool hovered, bool active) {
    const ImGuiIO& io = ImGui::GetIO();
    const Vec2 size = ctx.viewportPixels();
    const Vec2 delta{io.MouseDelta.x * ctx.pixelScale.x, io.MouseDelta.y * ctx.pixelScale.y};
    const bool right = active && ImGui::IsMouseDown(ImGuiMouseButton_Right);
    const bool middle = active && ImGui::IsMouseDown(ImGuiMouseButton_Middle);
    if (ctx.is3D()) {
        if (right) {
            ctx.camera3D.orbit(delta);
            // Fly while the right button is held, like most 3D editors.
            Vec3 move;
            if (ImGui::IsKeyDown(ImGuiKey_W))
                move.z += 1.0f;
            if (ImGui::IsKeyDown(ImGuiKey_S))
                move.z -= 1.0f;
            if (ImGui::IsKeyDown(ImGuiKey_D))
                move.x += 1.0f;
            if (ImGui::IsKeyDown(ImGuiKey_A))
                move.x -= 1.0f;
            if (ImGui::IsKeyDown(ImGuiKey_E))
                move.y += 1.0f;
            if (ImGui::IsKeyDown(ImGuiKey_Q))
                move.y -= 1.0f;
            const float speed = std::max(ctx.camera3D.distance, 2.0f) *
                                (ImGui::IsKeyDown(ImGuiMod_Shift) ? 2.5f : 0.8f);
            ctx.camera3D.fly(move * (speed * io.DeltaTime));
        } else if (middle) {
            ctx.camera3D.pan(delta, size);
        }
        if (hovered && io.MouseWheel != 0.0f) {
            ctx.camera3D.zoom(io.MouseWheel);
        }
        return;
    }
    if (right || middle) {
        ctx.camera2D.pan(delta, size);
    }
    if (hovered && io.MouseWheel != 0.0f) {
        ctx.camera2D.zoomAt(io.MouseWheel, ctx.mousePixels(), size);
    }
}

void gizmo(Context& ctx) {
    EditorState& ed = ctx.editor();
    World& world = ctx.game->world();
    const Entity e = ed.selected();
    const Vec2 size = ctx.viewportPixels();
    ImGuizmo::SetDrawlist();
    ImGuizmo::SetRect(ctx.viewPos.x, ctx.viewPos.y, ctx.viewSize.x, ctx.viewSize.y);

    const bool snapping = ctx.snap != ImGui::IsKeyDown(ImGuiMod_Ctrl);
    float snap[3] = {ctx.snapMove, ctx.snapMove, ctx.snapMove};
    if (ctx.gizmo == GizmoOp::Rotate) {
        snap[0] = snap[1] = snap[2] = ctx.snapAngle;
    } else if (ctx.gizmo == GizmoOp::Scale) {
        snap[0] = snap[1] = snap[2] = ctx.snapScale;
    }
    const ImGuizmo::MODE mode = ctx.gizmoLocal ? ImGuizmo::LOCAL : ImGuizmo::WORLD;
    bool used = false;

    // A spline point under the mouse goes first where a gizmo covers it.
    ctx.overSplinePoint = !ImGuizmo::IsUsingAny() && overSplinePoint(ctx);
    ImGuizmo::Enable(!ctx.overSplinePoint);
    if (ed.splinePoint()) {
        used = splineGizmo(ctx, snapping ? snap : nullptr);
    } else if (auto* t = world.get<Transform3D>(e); t != nullptr && ctx.is3D()) {
        ImGuizmo::SetOrthographic(ctx.camera3D.orthographic);
        const ImGuizmo::OPERATION op = ctx.gizmo == GizmoOp::Move     ? ImGuizmo::TRANSLATE
                                       : ctx.gizmo == GizmoOp::Rotate ? ImGuizmo::ROTATE
                                                                      : ImGuizmo::SCALE;
        const Mat4 view = ctx.camera3D.viewMatrix();
        const Mat4 projection = ctx.camera3D.projection(size);
        Mat4 matrix = t->matrix();
        if (ImGuizmo::Manipulate(view.m.data(), projection.m.data(), op, mode, matrix.m.data(),
                                 nullptr, snapping ? snap : nullptr)) {
            decompose(matrix, t->position, t->rotation, t->scale);
        }
        used = ImGuizmo::IsUsing();
    } else if (auto* t2 = world.get<Transform2D>(e); t2 != nullptr && !ctx.is3D()) {
        ImGuizmo::SetOrthographic(true);
        const ImGuizmo::OPERATION op =
            ctx.gizmo == GizmoOp::Move     ? ImGuizmo::TRANSLATE_X | ImGuizmo::TRANSLATE_Y
            : ctx.gizmo == GizmoOp::Rotate ? ImGuizmo::ROTATE_Z
                                           : ImGuizmo::SCALE_X | ImGuizmo::SCALE_Y;
        const Mat4 view = ctx.camera2D.viewMatrix();
        const Mat4 projection = ctx.camera2D.projection(size);
        Mat4 matrix = matrix2D(*t2);
        if (ImGuizmo::Manipulate(view.m.data(), projection.m.data(), op, mode, matrix.m.data(),
                                 nullptr, snapping ? snap : nullptr)) {
            Vec3 position;
            Quat rotation;
            Vec3 scale;
            decompose(matrix, position, rotation, scale);
            t2->position = {position.x, position.y};
            // A turn about Z only: the angle is twice atan2(z, w).
            t2->rotation = 2.0f * std::atan2(rotation.z, rotation.w);
            // Keep mirrored sprites mirrored (decompose returns positive lengths).
            t2->scale = {std::copysign(scale.x, t2->scale.x), std::copysign(scale.y, t2->scale.y)};
        }
        used = ImGuizmo::IsUsing();
    } else if (!world.alive(e)) {
        used = effectGizmo(ctx, snapping ? snap : nullptr);
    }
    if (used) {
        ctx.gizmoActive = true;
    } else if (ctx.gizmoActive) {
        // The drag ended: one undo step for the whole drag.
        ctx.gizmoActive = false;
        ed.commit();
    }
}

void dropAsset(Context& ctx, const std::string& path) {
    EditorState& ed = ctx.editor();
    World& world = ctx.game->world();
    const std::string stem = std::filesystem::path(path).stem().string();
    if (isEffect(path)) {
        const Vec2 at = ctx.camera2D.screenToWorld(ctx.mousePixels(), ctx.viewportPixels());
        ed.createEmitter(path, ctx.is3D() ? dropPoint(ctx) : Vec3{at.x, at.y, 0.0f});
    } else if (hasExtension(path, ".json")) {
        ctx.requestOpen(path);
    } else if (ctx.is3D() && (hasExtension(path, ".gltf") || hasExtension(path, ".glb"))) {
        const Entity e = ed.createEntity(stem, dropPoint(ctx));
        world.add<MeshRenderer>(e).mesh = path;
        ed.commit();
    } else if (!ctx.is3D() && (hasExtension(path, ".png") || hasExtension(path, ".jpg"))) {
        const Vec2 at = ctx.camera2D.screenToWorld(ctx.mousePixels(), ctx.viewportPixels());
        const Entity e = ed.createEntity(stem, {at.x, at.y, 0.0f});
        world.add<Sprite>(e).texture = path;
        ed.commit();
    } else if (hasExtension(path, ".lua") && world.alive(ed.selected())) {
        ed.addComponent(ed.selected(), "Script");
        if (const ComponentInfo* info = world.registry().find("Script")) {
            if (const FieldInfo* field = info->field("path")) {
                field->get<std::string>(info->get(world, ed.selected())) = path;
            }
        }
        ed.commit();
    } else {
        log::warn("Drop '{}' onto an inspector field to use it", path);
    }
}

void statsLine(Context& ctx, ImDrawList* draw) {
    Game& game = *ctx.game;
    char text[256];
    const ImGuiIO& io = ImGui::GetIO();
    if (ctx.is3D()) {
        const auto& stats = game.renderer3D().stats();
        std::snprintf(text, sizeof(text), "3D  %zu entities  %.0f fps  %s  %zu draws  %zu tris",
                      game.world().size(), static_cast<double>(io.Framerate),
                      game.renderer3D().backendName().c_str(), stats.batches, stats.triangles);
    } else {
        std::snprintf(text, sizeof(text), "2D  %zu entities  %.0f fps  %zu sprites",
                      game.world().size(), static_cast<double>(io.Framerate),
                      game.renderer().commands().size());
    }
    const ImVec2 at{ctx.viewPos.x + 8.0f, ctx.viewPos.y + 6.0f};
    draw->AddText({at.x + 1.0f, at.y + 1.0f}, IM_COL32(0, 0, 0, 160), text);
    draw->AddText(at, IM_COL32(255, 255, 255, 220), text);
}

} // namespace

void drawWorldLine(Context& ctx, ImDrawList* draw, Vec3 a, Vec3 b, ImU32 color, float thickness) {
    if (!ctx.is3D()) {
        const Vec2 pixels = ctx.viewportPixels();
        draw->AddLine(ctx.toScreen(ctx.camera2D.worldToScreen({a.x, a.y}, pixels)),
                      ctx.toScreen(ctx.camera2D.worldToScreen({b.x, b.y}, pixels)), color,
                      thickness);
        return;
    }
    const Mat4 view = ctx.camera3D.viewMatrix();
    const Vec2 size = ctx.viewportPixels();
    Vec3 va = transformPoint(view, a);
    Vec3 vb = transformPoint(view, b);
    const float nearZ = -ctx.camera3D.nearPlane * 2.0f;
    if (!ctx.camera3D.orthographic) {
        if (va.z > nearZ && vb.z > nearZ) {
            return;
        }
        if (va.z > nearZ) {
            va = lerp(va, vb, (va.z - nearZ) / (va.z - vb.z));
        } else if (vb.z > nearZ) {
            vb = lerp(vb, va, (vb.z - nearZ) / (vb.z - va.z));
        }
    }
    const Mat4 projection = ctx.camera3D.projection(size);
    auto toPixels = [&](Vec3 v) {
        const Vec4 clip = projection * Vec4{v.x, v.y, v.z, 1.0f};
        const float w = std::abs(clip.w) > 1e-6f ? clip.w : 1e-6f;
        return Vec2{(clip.x / w * 0.5f + 0.5f) * size.x, (0.5f - clip.y / w * 0.5f) * size.y};
    };
    draw->AddLine(ctx.toScreen(toPixels(va)), ctx.toScreen(toPixels(vb)), color, thickness);
}

void drawScenePanel(Context& ctx) {
    // An undecorated, see-through window kept over the dockspace's empty
    // central node (ctx.viewPos/viewSize), behind every panel.
    ctx.viewSize = {std::max(ctx.viewSize.x, 1.0f), std::max(ctx.viewSize.y, 1.0f)};
    ImGui::SetNextWindowPos(ctx.viewPos);
    ImGui::SetNextWindowSize(ctx.viewSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0.0f, 0.0f});
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("Scene", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus |
                     ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(2);
    ctx.sceneFocused = ImGui::IsWindowFocused();

    EditorState& ed = ctx.editor();
    const bool playing = ed.playing();
    const bool editorView = !playing || ctx.editorCameraInPlay;

    // One invisible button over the whole view takes the clicks, except while
    // the mouse is over a gizmo handle (as of last frame) or dragging one:
    // ImGuizmo starts a drag only when no ImGui item is hovered or active, so
    // the button must not exist then. A Dummy keeps the layout the same. A
    // camera drag that started on the button keeps it while crossing a gizmo.
    const bool onGizmo = editorView && !brushActive(ctx) &&
                         ImGui::GetActiveID() != ImGui::GetID("view") &&
                         ((ImGuizmo::IsOver() && !ctx.overSplinePoint) || ImGuizmo::IsUsingAny());
    bool hovered = false;
    bool active = false;
    if (onGizmo) {
        ImGui::Dummy(ctx.viewSize);
        hovered = ImGui::IsWindowHovered();
    } else {
        ImGui::InvisibleButton("view", ctx.viewSize,
                               ImGuiButtonFlags_MouseButtonLeft |
                                   ImGuiButtonFlags_MouseButtonRight |
                                   ImGuiButtonFlags_MouseButtonMiddle);
        hovered = ImGui::IsItemHovered();
        active = ImGui::IsItemActive();
    }
    ctx.sceneHovered = hovered;
    if (ImGui::BeginDragDropTarget()) {
        if (const ImGuiPayload* payload = ImGui::AcceptDragDropPayload(kAssetPayload)) {
            dropAsset(ctx, static_cast<const char*>(payload->Data));
        }
        ImGui::EndDragDropTarget();
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    if (editorView) {
        cameraControls(ctx, hovered, active);
        World& world = ctx.game->world();
        const Entity selected = ed.selected();
        const bool wholeEntity = !ed.splinePoint();
        if (ctx.is3D()) {
            if (ctx.showGrid) {
                drawGrid3D(ctx, draw);
            }
            drawMarkers3D(ctx, draw);
            if (const auto box = bounds3D(world, selected, ctx.modelBounds(), ctx.markerSize());
                box && wholeEntity) {
                drawBox3D(ctx, draw, *box, kSelectionColor);
            }
        } else {
            if (ctx.showGrid) {
                drawGrid2D(ctx, draw);
            }
            drawMarkers2D(ctx, draw);
            if (const auto rect = bounds2D(world, selected, ctx.markerSize());
                rect && wholeEntity) {
                drawRect2D(ctx, draw, *rect, kSelectionColor, 2.0f);
            }
        }
        drawSplines(ctx, draw);
        drawEffectShapes(ctx, draw);
        const bool brushing = brushActive(ctx) && !ctx.gizmoActive;
        if (brushing) {
            updateBrush(ctx, draw, hovered, active);
        } else {
            gizmo(ctx);
        }

        // Click (without dragging, and not on the gizmo) to select.
        if (!brushing && hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
            (ctx.overSplinePoint || !ImGuizmo::IsOver()) && !ImGuizmo::IsUsing() &&
            !ctx.gizmoActive &&
            ImGui::GetIO().MouseDragMaxDistanceSqr[ImGuiMouseButton_Left] < 16.0f &&
            !clickSplines(ctx)) {
            Entity picked = kNullEntity;
            if (ctx.is3D()) {
                picked = pick3D(world, ctx.camera3D.ray(ctx.mousePixels(), ctx.viewportPixels()),
                                ctx.modelBounds(), ctx.markerSize(), ctx.exactPick());
            } else {
                picked = pick2D(world,
                                ctx.camera2D.screenToWorld(ctx.mousePixels(), ctx.viewportPixels()),
                                ctx.markerSize());
            }
            ed.select(picked);
            ed.selectSplinePoint(std::nullopt);
        }
    }
    statsLine(ctx, draw);
    if (playing && !ctx.sceneFocused) {
        const char* hint = "Click the scene to play with keyboard and mouse";
        const ImVec2 textSize = ImGui::CalcTextSize(hint);
        const ImVec2 at{ctx.viewPos.x + (ctx.viewSize.x - textSize.x) * 0.5f,
                        ctx.viewPos.y + ctx.viewSize.y - textSize.y - 12.0f};
        draw->AddRectFilled({at.x - 6.0f, at.y - 3.0f},
                            {at.x + textSize.x + 6.0f, at.y + textSize.y + 3.0f},
                            IM_COL32(0, 0, 0, 150), 3.0f);
        draw->AddText(at, IM_COL32(255, 210, 120, 255), hint);
    }
    ImGui::End();
}

} // namespace splitter::editor
