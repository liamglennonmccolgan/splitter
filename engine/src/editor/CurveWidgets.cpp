// Editing curves over a particle's life: numbers as a graph, colors as a gradient.
#include "editor/EditorContext.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

namespace splitter::editor {

namespace {

/// How close, in ImGui points, a click must be to a key.
constexpr float kReach = 7.0f;
/// Keeps the keys at the ends whole.
constexpr float kInset = 7.0f;
constexpr ImU32 kKeyColor = IM_COL32(255, 255, 255, 255);
constexpr ImU32 kSelectedColor = IM_COL32(255, 160, 40, 255);

/// Nothing means "the same all along": the first click makes that two keys.
template <typename T> bool giveEnds(ParticleCurve<T>& curve, T value) {
    if (!curve.keys.empty()) {
        return false;
    }
    curve.keys = {{0.0f, value}, {1.0f, value}};
    return true;
}

/// Finer than a pixel, and short in the file.
float tidyTime(float t) {
    return std::round(t * 1000.0f) / 1000.0f;
}

/// Puts a key in its place and returns where that is.
template <typename T> int addKey(ParticleCurve<T>& curve, float t, T value) {
    const auto after = std::ranges::find_if(curve.keys, [&](const auto& k) { return k.t > t; });
    const auto index = after - curve.keys.begin();
    curve.keys.insert(after, {tidyTime(t), value});
    return static_cast<int>(index);
}

/// A key's time, kept between its neighbors.
template <typename T> float limitTime(const ParticleCurve<T>& curve, int index, float t) {
    const auto i = static_cast<std::size_t>(index);
    const float low = i > 0 ? curve.keys[i - 1].t : 0.0f;
    const float high = i + 1 < curve.keys.size() ? curve.keys[i + 1].t : 1.0f;
    return std::clamp(tidyTime(t), low, std::max(low, high));
}

ImU32 packed(const Color& c, bool opaque = false) {
    return ImGui::ColorConvertFloat4ToU32({c.r, c.g, c.b, opaque ? 1.0f : c.a});
}

/// The button that takes the mouse for a whole widget, `height` points high.
struct Canvas {
    ImVec2 min;
    ImVec2 max;
    bool pressed = false;
    bool dragging = false;
    bool removing = false;
    ImGuiID id = 0;

    explicit Canvas(float height) {
        const float width = std::max(ImGui::GetContentRegionAvail().x, 40.0f);
        ImGui::InvisibleButton("canvas", {width, height},
                               ImGuiButtonFlags_MouseButtonLeft |
                                   ImGuiButtonFlags_MouseButtonRight);
        id = ImGui::GetItemID();
        min = ImGui::GetItemRectMin();
        max = ImGui::GetItemRectMax();
        pressed = ImGui::IsItemActivated() && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
        removing = ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Right);
        dragging = ImGui::IsItemActive() && ImGui::IsMouseDown(ImGuiMouseButton_Left);
    }
};

/// The row above a widget: its name, and a button to start over.
template <typename T>
bool titleRow(const char* label, ParticleCurve<T>& curve, int& selected, bool& committed) {
    ImGui::TextUnformatted(label);
    if (curve.keys.empty()) {
        return false;
    }
    const float width = ImGui::CalcTextSize("Clear").x + ImGui::GetStyle().FramePadding.x * 2.0f;
    ImGui::SameLine(ImGui::GetContentRegionMax().x - width);
    const bool clear = ImGui::SmallButton("Clear");
    ImGui::SetItemTooltip("Back to no change over life");
    if (clear) {
        curve.keys.clear();
        selected = -1;
        committed = true;
    }
    return clear;
}

/// The row under a widget: the selected key.
template <typename T>
bool keyRow(ParticleCurve<T>& curve, int& selected, bool& committed, auto&& valueField) {
    bool changed = false;
    const bool valid = selected >= 0 && selected < static_cast<int>(curve.keys.size());
    if (valid) {
        auto& key = curve.keys[static_cast<std::size_t>(selected)];
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.28f);
        float percent = key.t * 100.0f;
        if (ImGui::DragFloat("##t", &percent, 0.5f, 0.0f, 100.0f, "at %.0f%%")) {
            key.t = limitTime(curve, selected, percent / 100.0f);
            changed = true;
        }
        committed |= ImGui::IsItemDeactivatedAfterEdit();
        ImGui::SetItemTooltip("When in a particle's life, from birth (0%%) to death (100%%)");
        ImGui::SameLine();
        changed |= valueField(key.value);
        ImGui::SameLine();
        if (ImGui::Button("Remove")) {
            curve.keys.erase(curve.keys.begin() + selected);
            selected = -1;
            changed = committed = true;
        }
    } else if (curve.keys.empty()) {
        ImGui::AlignTextToFramePadding(); // as high as the fields, so that nothing jumps
        ImGui::TextDisabled("No change over life. Click to add keys.");
    } else {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Click to add a key, right-click to remove one.");
    }
    return changed;
}

} // namespace

bool drawCurve(const char* label, ParticleCurve<float>& curve, bool& committed) {
    ImGui::PushID(label);
    // Kept as values: a reference into the storage dies when anything is added to it.
    ImGuiStorage* storage = ImGui::GetStateStorage();
    int selected = storage->GetInt(ImGui::GetID("selected"), -1);
    float top = storage->GetFloat(ImGui::GetID("top"));
    float bottom = storage->GetFloat(ImGui::GetID("bottom"));
    bool changed = titleRow(label, curve, selected, committed);

    const Canvas canvas(84.0f);
    if (!canvas.dragging || canvas.pressed) {
        // Room above the highest key, held still during a drag.
        float high = 1.0f;
        float low = 0.0f;
        for (const auto& key : curve.keys) {
            high = std::max(high, key.value);
            low = std::min(low, key.value);
        }
        top = high * 1.25f;
        bottom = low * 1.25f;
    }
    const float left = canvas.min.x + kInset;
    const float width = canvas.max.x - kInset - left;
    const float height = canvas.max.y - canvas.min.y;
    const auto place = [&](float t, float value) {
        return ImVec2{left + t * width, canvas.max.y - (value - bottom) / (top - bottom) * height};
    };
    const ImVec2 mouse = ImGui::GetIO().MousePos;
    const float mouseT = std::clamp((mouse.x - left) / width, 0.0f, 1.0f);
    const float mouseValue =
        std::clamp(bottom + (canvas.max.y - mouse.y) / height * (top - bottom), bottom, top);
    const auto nearest = [&] {
        int best = -1;
        float bestGap = kReach * kReach;
        for (std::size_t i = 0; i < curve.keys.size(); ++i) {
            const ImVec2 at = place(curve.keys[i].t, curve.keys[i].value);
            const float gap =
                (at.x - mouse.x) * (at.x - mouse.x) + (at.y - mouse.y) * (at.y - mouse.y);
            if (gap <= bestGap) {
                best = static_cast<int>(i);
                bestGap = gap;
            }
        }
        return best;
    };
    if (canvas.pressed) {
        changed |= giveEnds(curve, 1.0f);
        selected = nearest();
        if (selected < 0) {
            selected = addKey(curve, mouseT, mouseValue);
            changed = true;
        }
        if (changed) {
            ImGui::MarkItemEdited(canvas.id);
        }
    } else if (canvas.dragging && selected >= 0 && selected < static_cast<int>(curve.keys.size()) &&
               ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
        auto& key = curve.keys[static_cast<std::size_t>(selected)];
        key.t = limitTime(curve, selected, mouseT);
        // Two decimals are finer than a pixel, and easier to read in the file.
        key.value = std::round(mouseValue * 100.0f) / 100.0f;
        ImGui::MarkItemEdited(canvas.id);
        changed = true;
    } else if (canvas.removing) {
        if (const int index = nearest(); index >= 0) {
            curve.keys.erase(curve.keys.begin() + index);
            selected = -1;
            changed = committed = true;
        }
    }
    committed |= ImGui::IsItemDeactivatedAfterEdit();

    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->PushClipRect(canvas.min, canvas.max, true);
    draw->AddRectFilled(canvas.min, canvas.max, ImGui::GetColorU32(ImGuiCol_FrameBg));
    for (const float value : {0.0f, 1.0f}) {
        const ImVec2 a = place(0.0f, value);
        draw->AddLine(a, {left + width, a.y}, IM_COL32(255, 255, 255, 40));
    }
    draw->AddText({left + 6.0f, place(0.0f, 1.0f).y}, IM_COL32(255, 255, 255, 90), "1");
    ImVec2 from = place(0.0f, evaluate(curve, 0.0f));
    for (const auto& key : curve.keys) {
        const ImVec2 to = place(key.t, key.value);
        draw->AddLine(from, to, ImGui::GetColorU32(ImGuiCol_PlotLines), 2.0f);
        from = to;
    }
    draw->AddLine(from, place(1.0f, evaluate(curve, 1.0f)), ImGui::GetColorU32(ImGuiCol_PlotLines),
                  2.0f);
    for (std::size_t i = 0; i < curve.keys.size(); ++i) {
        const bool current = static_cast<int>(i) == selected;
        draw->AddCircleFilled(place(curve.keys[i].t, curve.keys[i].value), current ? 5.0f : 4.0f,
                              current ? kSelectedColor : kKeyColor);
    }
    draw->PopClipRect();

    changed |= keyRow(curve, selected, committed, [&](float& value) {
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.35f);
        const bool edited = ImGui::DragFloat("##value", &value, 0.01f, 0.0f, 0.0f, "x %.2f");
        committed |= ImGui::IsItemDeactivatedAfterEdit();
        return edited;
    });
    storage->SetInt(ImGui::GetID("selected"), selected);
    storage->SetFloat(ImGui::GetID("top"), top);
    storage->SetFloat(ImGui::GetID("bottom"), bottom);
    ImGui::PopID();
    return changed;
}

bool drawGradient(const char* label, ParticleCurve<Color>& curve, bool& committed) {
    ImGui::PushID(label);
    int selected = ImGui::GetStateStorage()->GetInt(ImGui::GetID("selected"), -1);
    bool changed = titleRow(label, curve, selected, committed);

    constexpr float kStops = 12.0f; // the strip under the bar that the keys stand on
    const Canvas canvas(24.0f + kStops);
    const float left = canvas.min.x + kInset;
    const float width = canvas.max.x - kInset - left;
    const float barBottom = canvas.max.y - kStops;
    const auto place = [&](float t) { return left + t * width; };
    const float mouseX = ImGui::GetIO().MousePos.x;
    const float mouseT = std::clamp((mouseX - left) / width, 0.0f, 1.0f);
    const auto nearest = [&] {
        int best = -1;
        float bestGap = kReach;
        for (std::size_t i = 0; i < curve.keys.size(); ++i) {
            if (const float gap = std::abs(place(curve.keys[i].t) - mouseX); gap <= bestGap) {
                best = static_cast<int>(i);
                bestGap = gap;
            }
        }
        return best;
    };
    if (canvas.pressed) {
        changed |= giveEnds(curve, Color{1.0f, 1.0f, 1.0f, 1.0f});
        selected = nearest();
        if (selected < 0) {
            selected = addKey(curve, mouseT, evaluate(curve, mouseT));
            changed = true;
        }
        if (changed) {
            ImGui::MarkItemEdited(canvas.id);
        }
    } else if (canvas.dragging && selected >= 0 && selected < static_cast<int>(curve.keys.size()) &&
               ImGui::IsMouseDragging(ImGuiMouseButton_Left, 2.0f)) {
        curve.keys[static_cast<std::size_t>(selected)].t = limitTime(curve, selected, mouseT);
        ImGui::MarkItemEdited(canvas.id);
        changed = true;
    } else if (canvas.removing) {
        if (const int index = nearest(); index >= 0) {
            curve.keys.erase(curve.keys.begin() + index);
            selected = -1;
            changed = committed = true;
        }
    }
    committed |= ImGui::IsItemDeactivatedAfterEdit();

    ImDrawList* draw = ImGui::GetWindowDrawList();
    // A checkerboard shows through where particles are see-through.
    draw->AddRectFilled({left, canvas.min.y}, {left + width, barBottom},
                        IM_COL32(110, 110, 110, 255));
    constexpr float kCheck = 6.0f;
    for (int row = 0; canvas.min.y + static_cast<float>(row) * kCheck < barBottom; ++row) {
        for (float x = left + (row % 2 == 0 ? 0.0f : kCheck); x < left + width;
             x += 2.0f * kCheck) {
            const float y = canvas.min.y + static_cast<float>(row) * kCheck;
            draw->AddRectFilled(
                {x, y}, {std::min(x + kCheck, left + width), std::min(y + kCheck, barBottom)},
                IM_COL32(70, 70, 70, 255));
        }
    }
    float from = 0.0f;
    const auto segment = [&](float to) {
        if (to > from) {
            const ImU32 a = packed(evaluate(curve, from));
            const ImU32 b = packed(evaluate(curve, to));
            draw->AddRectFilledMultiColor({place(from), canvas.min.y}, {place(to), barBottom}, a, b,
                                          b, a);
            from = to;
        }
    };
    for (const auto& key : curve.keys) {
        segment(key.t);
    }
    segment(1.0f);
    for (std::size_t i = 0; i < curve.keys.size(); ++i) {
        const float x = place(curve.keys[i].t);
        const bool current = static_cast<int>(i) == selected;
        const ImVec2 a{x, barBottom - 3.0f};
        const ImVec2 b{x + 6.0f, canvas.max.y};
        const ImVec2 c{x - 6.0f, canvas.max.y};
        draw->AddTriangleFilled(a, b, c, packed(curve.keys[i].value, true));
        draw->AddTriangle(a, b, c, current ? kSelectedColor : kKeyColor, current ? 2.0f : 1.0f);
    }

    changed |= keyRow(curve, selected, committed, [&](Color& value) {
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        const bool edited = ImGui::ColorEdit4(
            "##color", &value.r, ImGuiColorEditFlags_AlphaBar | ImGuiColorEditFlags_DisplayHex);
        committed |= ImGui::IsItemDeactivatedAfterEdit();
        return edited;
    });
    ImGui::GetStateStorage()->SetInt(ImGui::GetID("selected"), selected);
    ImGui::PopID();
    return changed;
}

} // namespace splitter::editor
