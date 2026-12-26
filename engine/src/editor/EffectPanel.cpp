// The Effect panel: every setting of a particle effect file, with a copy of the
// effect playing in the scene view, its shape outlined, and a gizmo to move it.
#include "editor/EditorContext.hpp"
#include "splitter/ecs/Hierarchy.hpp"
#include "splitter/ecs/Transform.hpp"
#include "splitter/render/Texture.hpp"
#include "splitter/runtime/Game.hpp"

#include <ImGuizmo.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>

namespace splitter::editor {

namespace {

constexpr ImU32 kShapeColor = IM_COL32(120, 230, 255, 200);
constexpr ImU32 kPlaneColor = IM_COL32(255, 200, 90, 160);
constexpr ImVec4 kWarning{1.0f, 0.75f, 0.35f, 1.0f};

using Effect = ParticleEffect;

/// The entities that play an effect.
std::vector<Entity> emittersOf(World& world, std::string_view path) {
    std::vector<Entity> list;
    world.each<ParticleEmitter>([&](Entity e, ParticleEmitter& emitter) {
        if (emitter.effect == path) {
            list.push_back(e);
        }
    });
    return list;
}

/// The effect the selected entity plays, if any.
std::string selectedEffect(Context& ctx) {
    const auto* emitter = ctx.game->world().get<ParticleEmitter>(ctx.editor().selected());
    return emitter != nullptr ? emitter->effect : std::string();
}

/// Draws fields and collects whether they changed anything.
struct Fields {
    bool changed = false;
    bool committed = false;

    /// After a widget that is dragged or typed into.
    void edited(bool now, const char* help) {
        changed |= now;
        committed |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SetItemTooltip("%s", help);
    }
    /// After a widget whose every change is complete.
    void chosen(bool now, const char* help) {
        changed |= now;
        committed |= now;
        ImGui::SetItemTooltip("%s", help);
    }

    void number(const char* label, float& value, float speed, float min, float max,
                const char* format, const char* help) {
        edited(
            ImGui::DragFloat(label, &value, speed, min, max, format, ImGuiSliderFlags_AlwaysClamp),
            help);
    }
    void integer(const char* label, int& value, float speed, int min, int max, const char* help) {
        edited(ImGui::DragInt(label, &value, speed, min, max, "%d", ImGuiSliderFlags_AlwaysClamp),
               help);
    }
    void toggle(const char* label, bool& value, const char* help) {
        chosen(ImGui::Checkbox(label, &value), help);
    }
    template <typename E, std::size_t N>
    void choice(const char* label, E& value, const std::array<const char*, N>& names,
                const char* help) {
        int index = static_cast<int>(value);
        const bool now = ImGui::Combo(label, &index, names.data(), static_cast<int>(names.size()));
        value = static_cast<E>(index);
        chosen(now, help);
    }

    /// One number for every particle or, with the button pressed, two to pick between.
    void range(const char* label, ParticleRange& value, float speed, float min, float max,
               const char* format, const char* help) {
        ImGui::PushID(label);
        ImGuiStorage* storage = ImGui::GetStateStorage();
        const ImGuiID key = ImGui::GetID("split");
        const bool split = storage->GetBool(key) || value.min != value.max;
        const float spacing = ImGui::GetStyle().ItemInnerSpacing.x;
        const float button = ImGui::GetFrameHeight();
        const float width = ImGui::CalcItemWidth() - button - spacing;
        const ImGuiSliderFlags flags =
            min < max ? ImGuiSliderFlags_AlwaysClamp : ImGuiSliderFlags_None;
        if (split) {
            const float half = (width - spacing) * 0.5f;
            ImGui::SetNextItemWidth(half);
            edited(ImGui::DragFloat("##min", &value.min, speed, min, max, format, flags), help);
            ImGui::SameLine(0.0f, spacing);
            ImGui::SetNextItemWidth(half);
            edited(ImGui::DragFloat("##max", &value.max, speed, min, max, format, flags), help);
        } else {
            ImGui::SetNextItemWidth(width);
            edited(ImGui::DragFloat("##both", &value.min, speed, min, max, format, flags), help);
            value.max = value.min;
        }
        ImGui::SameLine(0.0f, spacing);
        if (split) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
        }
        const bool pressed = ImGui::Button("~", {button, 0.0f});
        if (split) {
            ImGui::PopStyleColor();
        }
        ImGui::SetItemTooltip(split ? "Use one value for every particle"
                                    : "Pick a random value between two for each particle");
        storage->SetBool(key, split != pressed);
        if (pressed && value.min != value.max) {
            value.min = value.max = (value.min + value.max) * 0.5f;
            changed = committed = true;
        }
        ImGui::SameLine(0.0f, spacing);
        ImGui::TextUnformatted(label);
        ImGui::PopID();
    }
};

void emissionFields(Fields& f, Effect& e) {
    f.toggle("loop", e.loop, "Start over after `duration`, for as long as it plays");
    f.number("duration", e.duration, 0.02f, 0.01f, 600.0f, "%.2f s",
             "How long one cycle emits. Bursts are timed within it.");
    f.number("rate", e.rate, 0.5f, 0.0f, 1e6f, "%.1f / s", "Particles per second");
    f.number("rate over distance", e.rateOverDistance, 0.05f, 0.0f, 1e4f, "%.2f / m",
             "Particles for each meter the emitter moves (dust behind a car).\n"
             "Turn on \"move\" above to see it.");
    if (!e.bursts.empty() &&
        ImGui::BeginTable("bursts", 5, ImGuiTableFlags_SizingStretchSame | ImGuiTableFlags_RowBg)) {
        for (const char* column : {"burst at", "count", "times", "every"}) {
            ImGui::TableSetupColumn(column);
        }
        ImGui::TableSetupColumn("##x", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());
        ImGui::TableHeadersRow();
        std::optional<std::size_t> remove;
        for (std::size_t i = 0; i < e.bursts.size(); ++i) {
            Effect::Burst& b = e.bursts[i];
            ImGui::PushID(static_cast<int>(i));
            const auto cell = [] {
                ImGui::TableNextColumn();
                ImGui::SetNextItemWidth(-1.0f);
            };
            cell();
            f.number("##time", b.time, 0.01f, 0.0f, 600.0f, "%.2f s",
                     "When it first fires, from the start of the cycle");
            cell();
            f.integer("##count", b.count, 0.5f, 0, 1'000'000, "Particles each time it fires");
            cell();
            f.integer("##cycles", b.cycles, 0.05f, 0, 10'000,
                      "How many times it fires. 0 goes on until the cycle ends.");
            cell();
            ImGui::BeginDisabled(b.cycles == 1);
            f.number("##interval", b.interval, 0.01f, 0.01f, 600.0f, "%.2f s",
                     "Time from one firing to the next");
            ImGui::EndDisabled();
            ImGui::TableNextColumn();
            if (ImGui::Button("x")) {
                remove = i;
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
        if (remove) {
            e.bursts.erase(e.bursts.begin() + static_cast<std::ptrdiff_t>(*remove));
            f.changed = f.committed = true;
        }
    }
    if (ImGui::Button("Add Burst")) {
        e.bursts.emplace_back();
        f.changed = f.committed = true;
    }
    ImGui::SetItemTooltip("Many particles at one moment: explosions, impacts, puffs");
}

void shapeFields(Fields& f, Effect& e) {
    static constexpr std::array kShapes{"point", "sphere", "hemisphere", "cone",
                                        "box",   "circle", "line"};
    f.choice("shape", e.shape, kShapes,
             "Where particles start and which way they go. Cones, boxes, and lines send\n"
             "them up, the others outward. Turn the entity to aim it.");
    using Shape = Effect::Shape;
    if (e.shape == Shape::Box) {
        f.edited(ImGui::DragFloat3("box size", &e.boxSize.x, 0.05f, 0.0f, 0.0f, "%.2f"),
                 "Meters along each side");
    } else if (e.shape != Shape::Point) {
        f.number("radius", e.radius, 0.01f, 0.0f, 1e4f, "%.2f m",
                 e.shape == Shape::Line ? "Half the line's length" : "Meters");
    }
    if (e.shape == Shape::Cone) {
        f.number("angle", e.angle, 0.5f, 0.0f, 180.0f, "%.0f deg",
                 "How far from straight up particles may go. 0 is a jet.");
    }
    if (e.shape != Shape::Point && e.shape != Shape::Line) {
        f.toggle("from surface", e.fromSurface, "Start only on the shape's outside");
    }
    f.number("random direction", e.randomDirection, 0.005f, 0.0f, 1.0f, "%.2f",
             "0 keeps the shape's direction, 1 goes any way at all");
}

void motionFields(Fields& f, Effect& e) {
    f.range("speed", e.speed, 0.05f, 0.0f, 0.0f, "%.2f",
            "Meters per second at the start. Below 0 goes the other way: a box that\n"
            "emits down, for rain.");
    f.edited(ImGui::DragFloat3("gravity", &e.gravity.x, 0.05f, 0.0f, 0.0f, "%.2f"),
             "Acceleration, in meters per second squared. -9.81 on y falls like a\n"
             "stone. A little on x is wind, a little up on y is heat.");
    f.number("drag", e.drag, 0.01f, 0.0f, 100.0f, "%.2f",
             "How quickly the air slows particles down");
    f.number("inherit velocity", e.inheritVelocity, 0.01f, -10.0f, 10.0f, "%.2f",
             "How much of the emitter's own motion particles start with");
    f.toggle("local space", e.localSpace,
             "Particles move with the emitter, instead of staying behind.\n"
             "They do not collide.");
}

void addImages(const AssetEntry& entry, std::vector<std::string>& out) {
    for (const AssetEntry& child : entry.children) {
        addImages(child, out);
    }
    const std::string extension = std::filesystem::path(entry.path).extension().string();
    if (!entry.folder && (extension == ".png" || extension == ".jpg" || extension == ".jpeg")) {
        out.push_back(entry.path);
    }
}

void textureFields(Context& ctx, Fields& f, Effect& e) {
    if (ImGui::BeginCombo("texture", e.texture.empty() ? "(soft dot)" : e.texture.c_str())) {
        std::vector<std::string> images{std::string()};
        addImages(ctx.assets, images);
        for (const std::string& image : images) {
            if (ImGui::Selectable(image.empty() ? "(soft dot)" : image.c_str(),
                                  image == e.texture)) {
                e.texture = image;
                f.changed = f.committed = true;
            }
        }
        ImGui::EndCombo();
    }
    ImGui::SetItemTooltip("An image, white where the colors should show. Images can be\n"
                          "dropped here from Assets.");
    if (acceptAssetDrop(e.texture)) {
        f.changed = f.committed = true;
    }
    if (e.texture.empty()) {
        return;
    }
    f.integer("columns", e.columns, 0.05f, 1, 64, "Frames across, if the image is a flipbook");
    f.integer("rows", e.rows, 0.05f, 1, 64, "Frames down, if the image is a flipbook");
    if (e.columns * e.rows > 1) {
        f.number("frame rate", e.frameRate, 0.1f, 0.0f, 240.0f,
                 e.frameRate > 0.0f ? "%.1f / s" : "once per life",
                 "Frames per second, over and over. 0 plays them once over a\n"
                 "particle's life.");
        f.toggle("random frame", e.randomFrame, "Start each particle on a frame of its own");
    }
    const Texture* texture = ctx.game->textures().get(e.texture);
    if (texture == nullptr || texture->gpu() == nullptr) {
        return;
    }
    const float w = static_cast<float>(texture->width());
    const float h = static_cast<float>(texture->height());
    const float scale = std::min(1.0f, 128.0f / std::max(w, h));
    ImGui::Image(ImTextureRef(reinterpret_cast<ImTextureID>(texture->gpu())),
                 {w * scale, h * scale});
    const ImVec2 a = ImGui::GetItemRectMin();
    const ImVec2 b = ImGui::GetItemRectMax();
    for (int i = 1; i < e.columns; ++i) {
        const float x = lerp(a.x, b.x, static_cast<float>(i) / static_cast<float>(e.columns));
        ImGui::GetWindowDrawList()->AddLine({x, a.y}, {x, b.y}, kShapeColor);
    }
    for (int i = 1; i < e.rows; ++i) {
        const float y = lerp(a.y, b.y, static_cast<float>(i) / static_cast<float>(e.rows));
        ImGui::GetWindowDrawList()->AddLine({a.x, y}, {b.x, y}, kShapeColor);
    }
}

void lookFields(Context& ctx, Fields& f, Effect& e) {
    static constexpr std::array kBlends{"alpha", "additive"};
    static constexpr std::array kAligns{"camera", "velocity"};
    textureFields(ctx, f, e);
    f.edited(ImGui::ColorEdit4("tint", &e.tint.r,
                               ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_DisplayHex),
             "Multiplies the color over life");
    f.choice("blend", e.blend, kBlends,
             "Alpha covers what is behind it, as smoke and dust do. Additive adds\n"
             "light, for fire, sparks, and magic.");
    f.choice("align", e.align, kAligns,
             "Face the camera, or lie along the way they move (sparks, rain)");
    if (e.align == Effect::Align::Velocity) {
        f.number("stretch", e.stretch, 0.002f, 0.0f, 10.0f, "%.3f",
                 "Extra length for each meter per second of speed");
    }
    if (ctx.is3D()) {
        f.number("emissive", e.emissive, 0.05f, 0.0f, 100.0f, "%.2f",
                 "Brightness. Above 1 glows, where the scene has bloom.");
        f.number("lighting", e.lighting, 0.005f, 0.0f, 1.0f, "%.2f",
                 "How much the scene's lights and shadows matter: 1 for smoke and\n"
                 "dust, 0 for what glows by itself");
        f.number("softness", e.softness, 0.01f, 0.0f, 10.0f, "%.2f",
                 "Fade out before running into something solid, by this many times\n"
                 "a particle's size. 0 cuts it off along a line.");
    } else {
        f.integer("layer", e.layer, 0.05f, -1000, 1000,
                  "Draw order, as on a Sprite. The emitter's own `layer` wins.");
    }
}

void collisionFields(Fields& f, Effect& e) {
    static constexpr std::array kModes{"none", "plane", "world"};
    f.choice("collide with", e.collision, kModes,
             "A level plane costs next to nothing. The world is whatever has a\n"
             "Collider or, for effects on the GPU, whatever the camera sees.");
    if (e.collision == Effect::Collision::None) {
        return;
    }
    if (e.localSpace) {
        ImGui::TextColored(kWarning, "Off: particles in local space do not collide.");
    }
    if (e.collision == Effect::Collision::Plane) {
        f.number("plane height", e.planeHeight, 0.02f, 0.0f, 0.0f, "y = %.2f",
                 "In the world, wherever the emitter is");
    }
    f.toggle("die on contact", e.dieOnCollision, "Vanish at the first hit, as rain does");
    if (!e.dieOnCollision) {
        f.number("bounce", e.bounce, 0.005f, 0.0f, 1.0f, "%.2f",
                 "Speed kept away from the surface: 0 sticks, 1 bounces fully");
        f.number("friction", e.friction, 0.005f, 0.0f, 1.0f, "%.2f",
                 "Speed lost along the surface");
    }
}

void simulationFields(Context& ctx, Fields& f, Effect& e) {
    static constexpr std::array kSimulations{"auto", "cpu", "gpu"};
    int most = static_cast<int>(e.maxParticles);
    f.integer("max particles", most, 10.0f, 1, static_cast<int>(Effect::kMaxGpuParticles),
              "The most that one emitter keeps alive. No more are born until some die.");
    e.maxParticles = static_cast<std::size_t>(std::max(most, 1));
    f.choice("simulation", e.simulation, kSimulations,
             "The GPU takes up to two million particles, the CPU 100,000. Auto picks\n"
             "the GPU above 5,000, unless they collide with the world.");
    if (e.simulation == Effect::Simulation::Gpu) {
        int fallback = static_cast<int>(e.fallbackParticles);
        f.integer("without a GPU", fallback, 10.0f, 0, static_cast<int>(Effect::kMaxCpuParticles),
                  "About how many to keep alive where the GPU cannot simulate (the web)");
        e.fallbackParticles = static_cast<std::size_t>(std::max(fallback, 0));
    }
    ImGui::TextDisabled("Runs on the %s here.",
                        ctx.game->particles().usesGpu(e, !ctx.is3D()) ? "GPU" : "CPU");
}

/// Playing, pausing, and placing the copy in the scene view.
void previewControls(Context& ctx, const Effect& effect) {
    EffectView& view = ctx.effect;
    ParticleSystem& particles = ctx.game->particles();
    const std::vector<Entity> emitters = emittersOf(ctx.game->world(), view.path);

    if (ImGui::Button("Restart")) {
        particles.restartPreview();
        for (const Entity e : emitters) {
            particles.clear(e);
            particles.restart(e);
        }
    }
    ImGui::SameLine();
    ImGui::BeginDisabled(ctx.editor().playing());
    ImGui::Checkbox("Show a copy", &view.showCopy);
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Play it in the scene view, without adding anything to the scene.\n"
                          "Drag its gizmo while no entity is selected.");
    const bool copy = view.showCopy && !ctx.editor().playing();
    if (copy) {
        ImGui::SameLine();
        if (ImGui::Button("Bring Here")) {
            view.preview.position = ctx.viewFocus();
        }
        ImGui::SetItemTooltip("Move the copy to the middle of the view");
    }
    if (copy || !emitters.empty()) {
        ImGui::SameLine();
        if (ImGui::Button("Go To")) {
            frameEffect(ctx);
        }
        ImGui::SetItemTooltip("Point the camera at it");
    }
    if (copy) {
        ImGui::SliderFloat("speed of time", &view.preview.speed, 0.0f, 2.0f, "x %.2f");
        ImGui::SetItemTooltip("For the copy alone. Ctrl+click to type a number.");
        bool moving = view.preview.moveRadius > 0.0f;
        if (ImGui::Checkbox("move", &moving)) {
            view.preview.moveRadius = moving ? 2.0f : 0.0f;
        }
        ImGui::SetItemTooltip("Carry the copy around a circle, to see what it does behind\n"
                              "something that moves");
        if (moving) {
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.35f);
            ImGui::DragFloat("##radius", &view.preview.moveRadius, 0.02f, 0.1f, 100.0f,
                             "radius %.1f m", ImGuiSliderFlags_AlwaysClamp);
            ImGui::SameLine();
            ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.6f);
            ImGui::DragFloat("##speed", &view.preview.moveSpeed, 0.05f, 0.0f, 100.0f, "%.1f m/s",
                             ImGuiSliderFlags_AlwaysClamp);
        }
    }

    std::size_t alive = copy ? particles.previewCount() : 0;
    for (const Entity e : emitters) {
        alive += particles.count(e);
    }
    const std::string places = emitters.empty()
                                   ? std::string("not in this scene")
                                   : std::to_string(emitters.size()) + " in this scene";
    ImGui::TextDisabled("%zu particles alive, %s", alive, places.c_str());
    const float steady = steadyParticleCount(effect);
    if (steady > static_cast<float>(effect.maxParticles)) {
        ImGui::PushTextWrapPos();
        ImGui::TextColored(kWarning,
                           "This would keep about %.0f alive, but max particles is %zu: it will "
                           "stutter. Raise it under Simulation, or emit fewer.",
                           static_cast<double>(steady), effect.maxParticles);
        ImGui::PopTextWrapPos();
    }
}

/// Hands the copy to the particle system, and plays finished one-shots in the scene again.
void updatePreview(Context& ctx) {
    EffectView& view = ctx.effect;
    ParticleSystem& particles = ctx.game->particles();
    const bool editing = view.open && !view.path.empty() && !ctx.editor().playing();
    if (editing && view.showCopy) {
        view.preview.effect = view.path;
        view.preview.twoD = !ctx.is3D();
        particles.setPreview(view.preview);
    } else {
        particles.setPreview(std::nullopt);
    }
    if (editing) {
        for (const Entity e : emittersOf(ctx.game->world(), view.path)) {
            if (particles.finished(e)) {
                particles.restart(e);
            }
        }
    }
}

// --- Outlines in the scene view ------------------------------------------------------------

void drawShape(Context& ctx, ImDrawList* draw, const Effect& e, const Mat4& matrix) {
    const auto line = [&](Vec3 a, Vec3 b) {
        drawWorldLine(ctx, draw, transformPoint(matrix, a), transformPoint(matrix, b), kShapeColor,
                      1.5f);
    };
    // An arc around `center` from u towards v, by a part of a full turn.
    const auto arc = [&](Vec3 center, Vec3 u, Vec3 v, float turn) {
        constexpr int kSteps = 32;
        Vec3 from = center + u;
        for (int i = 1; i <= kSteps; ++i) {
            const float a = 2.0f * kPi * turn * static_cast<float>(i) / kSteps;
            const Vec3 to = center + u * std::cos(a) + v * std::sin(a);
            line(from, to);
            from = to;
        }
    };
    const float r = e.radius;
    const Vec3 x{1.0f, 0.0f, 0.0f};
    const Vec3 y{0.0f, 1.0f, 0.0f};
    const Vec3 z{0.0f, 0.0f, 1.0f};
    // Which way particles leave, about as far as they get in a while.
    const float speed = (e.speed.min + e.speed.max) * 0.5f;
    const float reach = std::clamp(std::abs(speed) * 0.3f, 0.4f, 2.0f);
    const Vec3 up = y * (speed < 0.0f ? -reach : reach);
    const auto arrow = [&] {
        line({}, up);
        line(up, up * 0.8f + x * (reach * 0.1f));
        line(up, up * 0.8f - x * (reach * 0.1f));
    };
    switch (e.shape) {
    case Effect::Shape::Point:
        break;
    case Effect::Shape::Sphere:
        arc({}, x * r, y * r, 1.0f);
        arc({}, x * r, z * r, 1.0f);
        arc({}, z * r, y * r, 1.0f);
        break;
    case Effect::Shape::Hemisphere:
        arc({}, x * r, z * r, 1.0f);
        arc({}, x * r, y * r, 0.5f);
        arc({}, z * r, y * r, 0.5f);
        break;
    case Effect::Shape::Cone: {
        const float angle = degreesToRadians(std::clamp(e.angle, 0.0f, 180.0f));
        const Vec3 rise = up * std::cos(angle);
        const float wide = r + (speed < 0.0f ? -1.0f : 1.0f) * reach * std::sin(angle);
        arc({}, x * r, z * r, 1.0f);
        arc(rise, x * wide, z * wide, 1.0f);
        for (const Vec3 side : {x, z, x * -1.0f, z * -1.0f}) {
            line(side * r, rise + side * wide);
        }
        break;
    }
    case Effect::Shape::Box: {
        const Vec3 h = e.boxSize * 0.5f;
        const auto corner = [&](int i) {
            return Vec3{(i & 1) != 0 ? h.x : -h.x, (i & 2) != 0 ? h.y : -h.y,
                        (i & 4) != 0 ? h.z : -h.z};
        };
        for (int i = 0; i < 8; ++i) {
            for (const int bit : {1, 2, 4}) {
                if ((i & bit) == 0) {
                    line(corner(i), corner(i | bit));
                }
            }
        }
        arrow();
        break;
    }
    case Effect::Shape::Circle:
        arc({}, x * r, y * r, 1.0f);
        break;
    case Effect::Shape::Line:
        line(x * -r, x * r);
        arrow();
        break;
    }
    if (e.collision == Effect::Collision::Plane && !e.localSpace) {
        const Vec3 at = transformPoint(matrix, {});
        constexpr float kHalf = 2.0f;
        for (int i = -2; i <= 2; ++i) {
            const float offset = static_cast<float>(i) * kHalf * 0.5f;
            if (!ctx.is3D() && i != 0) {
                continue;
            }
            const float depth = ctx.is3D() ? offset : 0.0f;
            drawWorldLine(ctx, draw, {at.x - kHalf, e.planeHeight, at.z + depth},
                          {at.x + kHalf, e.planeHeight, at.z + depth}, kPlaneColor, 1.0f);
            if (ctx.is3D()) {
                drawWorldLine(ctx, draw, {at.x + offset, e.planeHeight, at.z - kHalf},
                              {at.x + offset, e.planeHeight, at.z + kHalf}, kPlaneColor, 1.0f);
            }
        }
    }
}

bool copyShown(Context& ctx) {
    return ctx.game->particles().preview().has_value();
}

} // namespace

// --- Opening -------------------------------------------------------------------------------

bool isEffect(std::string_view path) {
    return path.ends_with(".particles.json");
}

Vec3 Context::viewFocus() const {
    return is3D() ? camera3D.focus : Vec3{camera2D.center.x, camera2D.center.y, 0.0f};
}

void Context::openEffect(const std::string& path) {
    effect.path = path;
    effect.open = true;
    effect.focus = 3;
    effect.showCopy = emittersOf(game->world(), path).empty();
    effect.preview = {};
    effect.preview.position = viewFocus();
    if (const auto loaded = editor().effect(path); loaded && loaded->rate <= 0.0f &&
                                                   loaded->bursts.empty() &&
                                                   loaded->rateOverDistance > 0.0f) {
        effect.preview.moveRadius = 2.0f; // or there would be nothing to see
    }
}

void Context::requestNewEffect(const std::string& copyFrom, Entity forEmitter) {
    effect.openNew = true;
    effect.copyFrom = copyFrom;
    effect.forEmitter = forEmitter;
    pathInput = "effects/new.particles.json";
    if (!copyFrom.empty()) {
        pathInput = copyFrom.substr(0, copyFrom.rfind(".particles.json")) + "_copy.particles.json";
    }
}

void drawNewEffectChoices(Context& ctx) {
    EffectView& view = ctx.effect;
    if (!view.copyFrom.empty()) {
        ImGui::Text("A copy of %s", view.copyFrom.c_str());
    } else {
        const auto& presets = particleEffectPresets();
        const auto chosen = static_cast<std::size_t>(view.preset);
        ImGui::SetNextItemWidth(420.0f);
        if (ImGui::BeginCombo("start from", presets[chosen].name.c_str())) {
            for (std::size_t i = 0; i < presets.size(); ++i) {
                if (ImGui::Selectable(presets[i].name.c_str(), i == chosen)) {
                    view.preset = static_cast<int>(i);
                }
            }
            ImGui::EndCombo();
        }
    }
    if (ctx.game->world().alive(view.forEmitter)) {
        ImGui::Text("For '%s'", std::string(ctx.game->world().nameOf(view.forEmitter)).c_str());
    } else {
        ImGui::BeginDisabled(ctx.editor().playing());
        ImGui::Checkbox("Add an entity that plays it", &view.addToScene);
        ImGui::EndDisabled();
    }
}

bool createNewEffect(Context& ctx, const std::string& path, std::string* error) {
    EffectView& view = ctx.effect;
    EditorState& ed = ctx.editor();
    Effect effect = particleEffectPresets()[static_cast<std::size_t>(view.preset)].effect;
    if (!view.copyFrom.empty()) {
        const auto source = ed.effect(view.copyFrom);
        if (!source) {
            *error = "cannot read " + view.copyFrom;
            return false;
        }
        effect = *source;
    }
    if (!ed.createEffect(path, effect, error)) {
        return false;
    }
    if (auto* emitter = ctx.game->world().get<ParticleEmitter>(view.forEmitter)) {
        emitter->effect = path;
        ed.commit();
    } else if (view.addToScene && !ed.playing()) {
        ed.createEmitter(path, ctx.viewFocus());
    }
    ctx.rescanAssets();
    ctx.openEffect(path);
    return true;
}

void drawEmitterInspector(Context& ctx, Entity entity) {
    const std::string path = ctx.game->world().get<ParticleEmitter>(entity)->effect;
    ImGui::BeginDisabled(!isEffect(path));
    if (ImGui::Button("Edit Effect")) {
        ctx.openEffect(path);
    }
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("New Effect...")) {
        ctx.requestNewEffect({}, entity);
    }
}

// --- Scene view ----------------------------------------------------------------------------

void drawEffectShapes(Context& ctx, ImDrawList* draw) {
    ParticleSystem& particles = ctx.game->particles();
    if (const std::string path = selectedEffect(ctx); !path.empty()) {
        World& world = ctx.game->world();
        const Entity e = ctx.editor().selected();
        if (const auto effect = ctx.editor().effect(path)) {
            if (world.has<Transform2D>(e) || world.has<Transform3D>(e)) {
                drawShape(ctx, draw, *effect, worldTransform3D(world, e).matrix());
            }
        }
    }
    if (copyShown(ctx)) {
        if (const auto effect = ctx.editor().effect(ctx.effect.path)) {
            drawShape(ctx, draw, *effect, particles.previewTransform());
        }
    }
}

bool effectGizmo(Context& ctx, const float* snap) {
    if (!copyShown(ctx)) {
        return false;
    }
    ParticlePreview& preview = ctx.effect.preview;
    const Vec2 size = ctx.viewportPixels();
    const bool turn = ctx.gizmo == GizmoOp::Rotate;
    ImGuizmo::SetOrthographic(!ctx.is3D() || ctx.camera3D.orthographic);
    const ImGuizmo::OPERATION op = ctx.is3D() ? (turn ? ImGuizmo::ROTATE : ImGuizmo::TRANSLATE)
                                   : turn     ? ImGuizmo::ROTATE_Z
                                              : ImGuizmo::TRANSLATE_X | ImGuizmo::TRANSLATE_Y;
    const Mat4 view = ctx.is3D() ? ctx.camera3D.viewMatrix() : ctx.camera2D.viewMatrix();
    const Mat4 projection =
        ctx.is3D() ? ctx.camera3D.projection(size) : ctx.camera2D.projection(size);
    Mat4 matrix = Mat4::trs(preview.position, preview.rotation, {1.0f, 1.0f, 1.0f});
    if (ImGuizmo::Manipulate(view.m.data(), projection.m.data(), op,
                             ctx.gizmoLocal ? ImGuizmo::LOCAL : ImGuizmo::WORLD, matrix.m.data(),
                             nullptr, snap)) {
        Vec3 scale;
        decompose(matrix, preview.position, preview.rotation, scale);
    }
    return ImGuizmo::IsUsing();
}

void frameEffect(Context& ctx) {
    const auto effect = ctx.editor().effect(ctx.effect.path);
    if (!effect) {
        return;
    }
    Vec3 at = ctx.effect.preview.position;
    if (!ctx.effect.showCopy || ctx.editor().playing()) {
        const std::vector<Entity> emitters = emittersOf(ctx.game->world(), ctx.effect.path);
        if (emitters.empty()) {
            return;
        }
        const bool selected =
            std::ranges::find(emitters, ctx.editor().selected()) != emitters.end();
        at = worldTransform3D(ctx.game->world(),
                              selected ? ctx.editor().selected() : emitters.front())
                 .position;
    }
    // About as far as particles get, but no smaller or larger than one can work with.
    const float speed = std::max(std::abs(effect->speed.min), std::abs(effect->speed.max));
    const float reach =
        std::clamp(effect->radius + speed * effect->lifetime.max * 0.4f, 0.75f, 8.0f) +
        ctx.effect.preview.moveRadius;
    const Vec3 half{reach, reach, reach};
    if (ctx.is3D()) {
        Aabb box;
        box.add(at - half);
        box.add(at + half);
        ctx.camera3D.frame(box);
    } else {
        ctx.camera2D.frame({at.x - reach, at.y - reach, reach * 2.0f, reach * 2.0f});
    }
}

// --- The panel -----------------------------------------------------------------------------

void drawEffectPanel(Context& ctx) {
    EffectView& view = ctx.effect;
    updatePreview(ctx);
    if (!view.open) {
        return;
    }
    if (const ImGuiWindow* inspector = ImGui::FindWindowByName("Inspector")) {
        // Beside the inspector, also with a layout saved before this panel existed.
        ImGui::SetNextWindowDockID(inspector->DockId, ImGuiCond_FirstUseEver);
    }
    if (view.focus > 0) {
        ImGui::SetNextWindowFocus();
        --view.focus;
    }
    if (!ImGui::Begin("Effect", &view.open)) {
        ImGui::End();
        return;
    }
    EditorState& ed = ctx.editor();
    const auto current = view.path.empty() ? nullptr : ed.effect(view.path);
    if (!current) {
        ImGui::PushTextWrapPos();
        if (view.path.empty()) {
            ImGui::TextDisabled("Double-click a *.particles.json file in Assets, or:");
        } else {
            ImGui::TextColored(kWarning,
                               "Cannot read %s. The Console says why; it opens here once the "
                               "file is right.",
                               view.path.c_str());
        }
        ImGui::PopTextWrapPos();
        if (ImGui::Button("New Effect...")) {
            ctx.requestNewEffect();
        }
        ImGui::End();
        return;
    }

    const bool dirty = ed.effectDirty(view.path);
    ImGui::Text("%s%s", view.path.c_str(), dirty ? " *" : "");
    ImGui::BeginDisabled(!dirty);
    if (ImGui::Button("Save")) {
        std::string error;
        if (!ed.saveEffects(&error)) {
            log::error("Cannot save: {}", error);
        }
    }
    ImGui::EndDisabled();
    ImGui::SetItemTooltip("Write the effects that changed. Ctrl+S saves them with the scene.");
    ImGui::SameLine();
    if (ImGui::Button("Copy To...")) {
        ctx.requestNewEffect(view.path);
    }
    ImGui::SameLine();
    if (ImGui::Button("New...")) {
        ctx.requestNewEffect();
    }
    if (ed.playing()) {
        ImGui::TextColored(kWarning, "Playing: changes to effects are kept on Stop.");
    }
    previewControls(ctx, *current);
    ImGui::Separator();

    Effect next = *current;
    Fields f;
    ImGui::BeginChild("settings");
    ImGui::PushItemWidth(ImGui::GetContentRegionAvail().x * 0.58f);
    const auto section = [](const char* title) {
        return ImGui::CollapsingHeader(title, ImGuiTreeNodeFlags_DefaultOpen);
    };
    if (section("Emission")) {
        emissionFields(f, next);
    }
    if (section("Particle")) {
        f.range("lifetime", next.lifetime, 0.01f, 0.001f, 600.0f, "%.2f s",
                "How long each particle lives");
        f.range("size", next.size, 0.005f, 0.0f, 1e4f, "%.3f m", "How wide each particle starts");
        f.range("rotation", next.rotation, 1.0f, 0.0f, 0.0f, "%.0f deg",
                "How far each is turned at the start. 0 to 360 hides that they are all\n"
                "the same image.");
        f.range("spin", next.spin, 1.0f, 0.0f, 0.0f, "%.0f deg/s", "How fast each turns");
    }
    if (section("Over Life")) {
        f.changed |= drawGradient("color", next.color, f.committed);
        ImGui::Spacing();
        f.changed |= drawCurve("size", next.sizeScale, f.committed);
        ImGui::Spacing();
        f.changed |= drawCurve("speed", next.speedScale, f.committed);
    }
    if (section("Shape")) {
        shapeFields(f, next);
    }
    if (section("Motion")) {
        motionFields(f, next);
    }
    if (section("Look")) {
        lookFields(ctx, f, next);
    }
    if (section("Collision")) {
        collisionFields(f, next);
    }
    if (section("Simulation")) {
        simulationFields(ctx, f, next);
    }
    ImGui::PopItemWidth();
    ImGui::EndChild();
    ImGui::End();

    if (f.changed) {
        ed.editEffect(view.path, [&](Effect& e) { e = std::move(next); });
    }
    if (f.committed) {
        ed.commit();
    }
}

} // namespace splitter::editor
