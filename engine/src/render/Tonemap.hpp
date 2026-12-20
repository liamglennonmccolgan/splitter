#pragma once
// Private: tone mapping curves on the CPU, matching post.frag (the software
// backend uses them per vertex; tests check the GPU against them).

#include "splitter/render/Renderer3D.hpp"

#include <algorithm>
#include <cmath>

namespace splitter::detail {

/// Khronos PBR Neutral: colors below about 0.76 pass through (save a tiny
/// offset near black); brighter ones are compressed toward white.
inline Vec3 tonemapNeutral(Vec3 c) {
    constexpr float kStart = 0.8f - 0.04f;
    constexpr float kDesaturation = 0.15f;
    const float x = std::min({c.x, c.y, c.z});
    const float offset = x < 0.08f ? x - 6.25f * x * x : 0.04f;
    c = c - Vec3{offset, offset, offset};
    const float peak = std::max({c.x, c.y, c.z});
    if (peak < kStart) {
        return c;
    }
    constexpr float d = 1.0f - kStart;
    const float newPeak = 1.0f - d * d / (peak + d - kStart);
    c = c * (newPeak / peak);
    const float g = 1.0f - 1.0f / (kDesaturation * (peak - newPeak) + 1.0f);
    return lerp(c, Vec3{newPeak, newPeak, newPeak}, g);
}

/// Narkowicz's fit of the ACES filmic curve.
inline float tonemapAces(float x) {
    return std::clamp((x * (2.51f * x + 0.03f)) / (x * (2.43f * x + 0.59f) + 0.14f), 0.0f, 1.0f);
}

/// Exposure, then the chosen curve. The result is linear, 0 to 1.
inline Vec3 tonemap(Vec3 c, const PostProcess3D& post) {
    c = max(c * post.exposure, Vec3{});
    switch (post.tonemap) {
    case PostProcess3D::Tonemap::None:
        break;
    case PostProcess3D::Tonemap::Neutral:
        c = tonemapNeutral(c);
        break;
    case PostProcess3D::Tonemap::Aces:
        c = {tonemapAces(c.x), tonemapAces(c.y), tonemapAces(c.z)};
        break;
    case PostProcess3D::Tonemap::Reinhard:
        c = {c.x / (1.0f + c.x), c.y / (1.0f + c.y), c.z / (1.0f + c.z)};
        break;
    }
    return {std::clamp(c.x, 0.0f, 1.0f), std::clamp(c.y, 0.0f, 1.0f), std::clamp(c.z, 0.0f, 1.0f)};
}

} // namespace splitter::detail
