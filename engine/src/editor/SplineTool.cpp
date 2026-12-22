// Editing splines in the scene view: their lines, points, and handles, and the
// selected point's settings in the inspector. The changes themselves are made
// by EditorState and the functions in spline/Spline.hpp.
#include "editor/EditorContext.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/runtime/Game.hpp"
#include "splitter/spline/SplineSystem.hpp"

#include <ImGuizmo.h>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace splitter::editor {

namespace {

using Part = EditorState::SplinePart;

constexpr ImU32 kLine = IM_COL32(120, 200, 255, 130);
constexpr ImU32 kSelectedLine = IM_COL32(255, 200, 90, 255);
constexpr ImU32 kPoint = IM_COL32(255, 255, 255, 255);
constexpr ImU32 kSelectedPoint = IM_COL32(255, 130, 30, 255);
constexpr ImU32 kHandle = IM_COL32(140, 230, 140, 255);
constexpr ImU32 kUpTick = IM_COL32(120, 255, 120, 200);
/// How close, in ImGui points, a click must be.
constexpr float kPointReach = 9.0f;
constexpr float kLineReach = 6.0f;

/// A world position in ImGui coordinates; nullopt behind the camera.
std::optional<ImVec2> project(Context& ctx, Vec3 world) {
    const Vec2 size = ctx.viewportPixels();
    if (!ctx.is3D()) {
        return ctx.toScreen(ctx.camera2D.worldToScreen({world.x, world.y}, size));
    }
    const auto pixel = ctx.camera3D.worldToScreen(world, size);
    return pixel ? std::optional(ctx.toScreen(*pixel)) : std::nullopt;
}

float gap(ImVec2 a, ImVec2 b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

struct Target {
    std::size_t index = 0;
    Part part = Part::Point;
};

/// Where a point or handle of the selected spline is in the world.
Vec3 positionOf(const Spline& s, const Mat4& matrix, Target t) {
    Vec3 p = s.points[t.index];
    if (t.part != Part::Point) {
        const spline::Handles h = spline::handles(s, t.index);
        p += t.part == Part::HandleIn ? h.in : h.out;
    }
    return transformPoint(matrix, p);
}

/// The point or handle of the selected spline under the mouse. Handles only
/// count while shown: on the selected point, when it is "bezier".
std::optional<Target> targetUnderMouse(Context& ctx) {
    EditorState& ed = ctx.editor();
    World& world = ctx.game->world();
    const auto* s = world.get<Spline>(ed.selected());
    if (s == nullptr) {
        return std::nullopt;
    }
    const Mat4 matrix = worldTransform3D(world, ed.selected()).matrix();
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    std::optional<Target> best;
    float bestGap = kPointReach;
    const auto consider = [&](Target t) {
        const auto at = project(ctx, positionOf(*s, matrix, t));
        if (at && gap(*at, mouse) < bestGap) {
            bestGap = gap(*at, mouse);
            best = t;
        }
    };
    if (const auto point = ed.splinePoint();
        point && spline::pointMode(*s, *point) == spline::PointMode::Bezier) {
        consider({*point, Part::HandleIn});
        consider({*point, Part::HandleOut});
    }
    for (std::size_t i = 0; i < s->points.size(); ++i) {
        consider({i, Part::Point});
    }
    return best;
}

/// The curve parameter where a spline's line passes under the mouse, and how
/// far from it the mouse is.
struct LineHit {
    float parameter = 0.0f;
    float distance = std::numeric_limits<float>::max();
};
LineHit lineUnderMouse(Context& ctx, const SplineCurve& curve) {
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    LineHit best;
    const auto& samples = curve.samples();
    std::optional<ImVec2> previous;
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto at = project(ctx, samples[i].position);
        if (at && previous) {
            const ImVec2 along{at->x - previous->x, at->y - previous->y};
            const float size = along.x * along.x + along.y * along.y;
            const float t = size > 0.0f ? clamp(((mouse.x - previous->x) * along.x +
                                                 (mouse.y - previous->y) * along.y) /
                                                    size,
                                                0.0f, 1.0f)
                                        : 0.0f;
            const float d = gap({previous->x + along.x * t, previous->y + along.y * t}, mouse);
            if (d < best.distance) {
                best = {lerp(samples[i - 1].parameter, samples[i].parameter, t), d};
            }
        }
        previous = at;
    }
    return best;
}

/// Where Shift+click puts a new point: under the mouse, on terrain or level with
/// the point it continues from.
Vec3 newPointPosition(Context& ctx) {
    EditorState& ed = ctx.editor();
    World& world = ctx.game->world();
    if (!ctx.is3D()) {
        const Vec2 at = ctx.camera2D.screenToWorld(ctx.mousePixels(), ctx.viewportPixels());
        return {at.x, at.y, 0.0f};
    }
    if (const auto ground = groundUnderMouse(ctx)) {
        return *ground;
    }
    const Mat4 matrix = worldTransform3D(world, ed.selected()).matrix();
    const auto& points = world.get<Spline>(ed.selected())->points;
    const Vec3 from = points.empty()
                          ? Vec3{}
                          : (ed.splinePoint() == std::size_t{0} ? points.front() : points.back());
    const float height = transformPoint(matrix, from).y;
    const Ray ray = ctx.camera3D.ray(ctx.mousePixels(), ctx.viewportPixels());
    if (const auto t = intersect(ray, Plane{kUp, -height}); t && *t < 1000.0f) {
        return ray.at(*t);
    }
    return ray.at(ctx.camera3D.distance);
}

} // namespace

void drawSplines(Context& ctx, ImDrawList* draw) {
    EditorState& ed = ctx.editor();
    World& world = ctx.game->world();
    for (const Entity e : world.query<Spline>()) {
        const SplineCurve* curve = ctx.game->splines().curve(world, e);
        if (curve == nullptr) {
            continue;
        }
        const bool selected = e == ed.selected();
        std::optional<ImVec2> previous;
        for (const SplineSample& s : curve->samples()) {
            const auto at = project(ctx, s.position);
            if (at && previous) {
                draw->AddLine(*previous, *at, selected ? kSelectedLine : kLine,
                              selected ? 2.5f : 1.5f);
            }
            previous = at;
        }
        if (!selected) {
            continue;
        }
        // Arrows show which way it runs.
        for (std::size_t i = 0; i < curve->segmentCount(); ++i) {
            const SplineSample s = curve->atParameter(static_cast<float>(i) + 0.5f);
            const auto tip = project(ctx, s.position);
            const auto ahead = project(ctx, s.position + s.direction * 0.05f);
            if (!tip || !ahead || gap(*tip, *ahead) < 1e-3f) {
                continue;
            }
            const float len = gap(*tip, *ahead);
            const ImVec2 d{(ahead->x - tip->x) / len * 7.0f, (ahead->y - tip->y) / len * 7.0f};
            draw->AddTriangleFilled({tip->x + d.x, tip->y + d.y},
                                    {tip->x - d.x - d.y * 0.7f, tip->y - d.y + d.x * 0.7f},
                                    {tip->x - d.x + d.y * 0.7f, tip->y - d.y - d.x * 0.7f},
                                    kSelectedLine);
        }
        const Spline& s = *world.get<Spline>(e);
        const Mat4 matrix = worldTransform3D(world, e).matrix();
        const auto point = ed.splinePoint();
        for (std::size_t i = 0; i < s.points.size(); ++i) {
            const auto at = project(ctx, transformPoint(matrix, s.points[i]));
            if (!at) {
                continue;
            }
            const SplineSample sample = curve->at(curve->distanceOfPoint(i));
            if (ctx.is3D()) {
                if (const auto top =
                        project(ctx, sample.position + sample.up * (ctx.markerSize() * 1.2f))) {
                    draw->AddLine(*at, *top, kUpTick, 1.5f);
                }
            }
            const bool chosen = point == i;
            if (chosen && spline::pointMode(s, i) == spline::PointMode::Bezier) {
                for (const Part part : {Part::HandleIn, Part::HandleOut}) {
                    if (const auto h = project(ctx, positionOf(s, matrix, {i, part}))) {
                        draw->AddLine(*at, *h, kHandle, 1.5f);
                        draw->AddCircleFilled(*h, 5.0f,
                                              ed.splinePart() == part ? kSelectedPoint : kHandle);
                    }
                }
            }
            const bool on = chosen && ed.splinePart() == Part::Point;
            draw->AddCircleFilled(*at, on ? 7.0f : 5.0f, on ? kSelectedPoint : kPoint);
            draw->AddCircle(*at, on ? 7.0f : 5.0f, IM_COL32(0, 0, 0, 200));
        }
    }
}

bool clickSplines(Context& ctx) {
    EditorState& ed = ctx.editor();
    World& world = ctx.game->world();
    const bool editing = world.has<Spline>(ed.selected());
    if (editing && ImGui::GetIO().KeyShift) {
        const SplineCurve* curve = ctx.game->splines().curve(world, ed.selected());
        const LineHit hit = curve != nullptr ? lineUnderMouse(ctx, *curve) : LineHit{};
        return hit.distance < kPointReach ? ed.splitSpline(hit.parameter)
                                          : ed.addSplinePoint(newPointPosition(ctx));
    }
    if (const auto target = targetUnderMouse(ctx)) {
        ed.selectSplinePoint(target->index, target->part);
        return true;
    }
    // Any spline can be selected by its line.
    Entity best = kNullEntity;
    float bestDistance = kLineReach;
    for (const Entity e : world.query<Spline>()) {
        const SplineCurve* curve = ctx.game->splines().curve(world, e);
        const float d = curve != nullptr ? lineUnderMouse(ctx, *curve).distance : bestDistance;
        if (d < bestDistance) {
            bestDistance = d;
            best = e;
        }
    }
    if (best == kNullEntity) {
        return false;
    }
    ed.select(best);
    ed.selectSplinePoint(std::nullopt);
    return true;
}

bool overSplinePoint(Context& ctx) {
    const EditorState& ed = ctx.editor();
    const auto target = targetUnderMouse(ctx);
    return target && !(ed.splinePoint() == target->index && ed.splinePart() == target->part);
}

bool splineGizmo(Context& ctx, const float* snap) {
    EditorState& ed = ctx.editor();
    World& world = ctx.game->world();
    const auto index = ed.splinePoint();
    const auto position = ed.splinePointPosition();
    const SplineCurve* curve = ctx.game->splines().curve(world, ed.selected());
    if (!index || !position || curve == nullptr) {
        return false;
    }
    Spline& s = *world.get<Spline>(ed.selected());
    const Vec2 size = ctx.viewportPixels();
    const bool is3D = ctx.is3D();
    const Mat4 view = is3D ? ctx.camera3D.viewMatrix() : ctx.camera2D.viewMatrix();
    const Mat4 projection = is3D ? ctx.camera3D.projection(size) : ctx.camera2D.projection(size);
    ImGuizmo::SetOrthographic(is3D ? ctx.camera3D.orthographic : true);

    const SplineSample here = curve->at(curve->distanceOfPoint(*index));
    const Quat along =
        is3D ? here.rotation()
             : Quat::axisAngle({0.0f, 0.0f, 1.0f}, std::atan2(here.direction.y, here.direction.x));
    const bool whole = ed.splinePart() == Part::Point;
    const auto manipulate = [&](ImGuizmo::OPERATION op, ImGuizmo::MODE mode, Mat4& matrix) {
        return ImGuizmo::Manipulate(view.m.data(), projection.m.data(), op, mode, matrix.m.data(),
                                    nullptr, snap);
    };
    Vec3 p;
    Quat q;
    Vec3 scale;
    if (whole && ctx.gizmo == GizmoOp::Rotate) {
        if (!is3D) {
            return false; // nothing leans in 2D
        }
        Mat4 matrix = Mat4::trs(*position, along, {1.0f, 1.0f, 1.0f});
        if (manipulate(ImGuizmo::ROTATE_Z, ImGuizmo::LOCAL, matrix)) {
            decompose(matrix, p, q, scale);
            const Vec3 up = rotate(q, kUp);
            const float turn =
                std::atan2(dot(cross(here.up, up), here.direction), dot(here.up, up));
            spline::setRoll(s, *index, spline::roll(s, *index) + turn);
        }
    } else if (whole && ctx.gizmo == GizmoOp::Scale) {
        const float width = std::max(spline::width(s, *index), 0.01f);
        Mat4 matrix = Mat4::trs(*position, along, {width, width, width});
        if (manipulate(is3D ? ImGuizmo::SCALE_X : ImGuizmo::SCALE_Y, ImGuizmo::LOCAL, matrix)) {
            decompose(matrix, p, q, scale);
            spline::setWidth(s, *index, std::max(is3D ? scale.x : scale.y, 0.01f));
        }
    } else {
        Mat4 matrix = Mat4::trs(*position, ctx.gizmoLocal ? along : Quat{}, {1.0f, 1.0f, 1.0f});
        const ImGuizmo::OPERATION op =
            is3D ? ImGuizmo::TRANSLATE : ImGuizmo::TRANSLATE_X | ImGuizmo::TRANSLATE_Y;
        if (manipulate(op, ctx.gizmoLocal ? ImGuizmo::LOCAL : ImGuizmo::WORLD, matrix)) {
            ed.moveSplinePoint({matrix.at(0, 3), matrix.at(1, 3), matrix.at(2, 3)},
                               ImGui::GetIO().KeyAlt);
        }
    }
    return ImGuizmo::IsUsing();
}

void drawSplineInspector(Context& ctx, bool& committed) {
    EditorState& ed = ctx.editor();
    World& world = ctx.game->world();
    auto& s = *world.get<Spline>(ed.selected());
    const SplineCurve* curve = ctx.game->splines().curve(world, ed.selected());
    ImGui::Text("%.2f m long, %zu points", static_cast<double>(curve ? curve->length() : 0.0f),
                s.points.size());
    if (ImGui::IsItemHovered()) {
        ImGui::SetTooltip("Shift+click in the scene adds points");
    }
    ImGui::SameLine();
    if (ImGui::SmallButton("Reverse")) {
        spline::reverse(s);
        if (const auto i = ed.splinePoint()) {
            ed.selectSplinePoint(s.points.size() - 1 - *i);
        }
        committed = true;
    }
    if (s.points.empty()) {
        return;
    }
    const auto chosen = ed.splinePoint();
    const std::size_t count = s.points.size();
    if (ImGui::ArrowButton("previous", ImGuiDir_Left)) {
        ed.selectSplinePoint(chosen ? (*chosen + count - 1) % count : count - 1);
    }
    ImGui::SameLine();
    if (ImGui::ArrowButton("next", ImGuiDir_Right)) {
        ed.selectSplinePoint(chosen ? (*chosen + 1) % count : 0);
    }
    ImGui::SameLine();
    if (!chosen) {
        ImGui::TextDisabled("No point selected");
        ImGui::Separator();
        return;
    }
    const std::size_t i = *chosen;
    ImGui::Text("Point %zu of %zu", i + 1, count);
    const int axes = ctx.is3D() ? 3 : 2;
    const auto drag = [&](const char* label, Vec3& v) {
        const bool changed = ImGui::DragScalarN(label, ImGuiDataType_Float, &v.x, axes, 0.02f,
                                                nullptr, nullptr, "%.3f");
        committed |= ImGui::IsItemDeactivatedAfterEdit();
        return changed;
    };
    drag("position", s.points[i]);
    int mode = static_cast<int>(spline::pointMode(s, i));
    if (ImGui::Combo("point mode", &mode, "smooth\0corner\0bezier\0")) {
        spline::setPointMode(s, i, static_cast<spline::PointMode>(mode));
        ed.selectSplinePoint(i);
        committed = true;
    }
    if (spline::pointMode(s, i) == spline::PointMode::Bezier) {
        spline::Handles h = spline::handles(s, i);
        const bool in = drag("handle in", h.in);
        const bool out = drag("handle out", h.out);
        if (in || out) {
            spline::setHandles(s, i, h);
        }
    }
    if (ctx.is3D()) {
        float degrees = radiansToDegrees(spline::roll(s, i));
        if (ImGui::DragFloat("lean", &degrees, 0.5f, 0.0f, 0.0f, "%.1f deg")) {
            spline::setRoll(s, i, degreesToRadians(degrees));
        }
        committed |= ImGui::IsItemDeactivatedAfterEdit();
    }
    float width = spline::width(s, i);
    if (ImGui::DragFloat("width", &width, 0.01f, 0.01f, 100.0f, "%.2f x")) {
        spline::setWidth(s, i, width);
    }
    committed |= ImGui::IsItemDeactivatedAfterEdit();
    ImGui::BeginDisabled(count < 2 || (!s.closed && i + 1 == count));
    if (ImGui::Button("Add point after")) {
        ed.splitSpline(static_cast<float>(i) + 0.5f);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Delete point")) {
        ed.removeSplinePoint();
    }
    ImGui::Separator();
}

} // namespace splitter::editor
