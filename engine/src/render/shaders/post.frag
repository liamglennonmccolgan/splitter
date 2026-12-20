// The final image: the HDR scene mixed with bloom, scaled by exposure, tone
// mapped to 0..1, and gamma-encoded.
#version 450

layout(set = 2, binding = 0) uniform sampler2D scene;
layout(set = 2, binding = 1) uniform sampler2D bloomMap;

layout(set = 3, binding = 0, std140) uniform Post {
    vec4 params; // x: exposure; y: bloom strength; z: tonemap (0 none, 1 neutral, 2 aces, 3 reinhard); w: bloom levels
} post;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

// Khronos PBR Neutral.
vec3 neutral(vec3 color) {
    const float start = 0.8 - 0.04;
    const float desaturation = 0.15;
    float x = min(color.r, min(color.g, color.b));
    float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;
    color -= offset;
    float peak = max(color.r, max(color.g, color.b));
    if (peak < start) {
        return color;
    }
    const float d = 1.0 - start;
    float newPeak = 1.0 - d * d / (peak + d - start);
    color *= newPeak / peak;
    float g = 1.0 - 1.0 / (desaturation * (peak - newPeak) + 1.0);
    return mix(color, vec3(newPeak), g);
}

// Narkowicz's fit of ACES.
vec3 aces(vec3 x) {
    return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
}

void main() {
    vec3 color = textureLod(scene, inUV, 0.0).rgb;
    if (post.params.y > 0.0) {
        vec3 glow = textureLod(bloomMap, inUV, 0.0).rgb / max(post.params.w, 1.0);
        color = mix(color, glow, post.params.y);
    }
    color = max(color * post.params.x, vec3(0.0));
    int curve = int(post.params.z + 0.5);
    if (curve == 1) {
        color = neutral(color);
    } else if (curve == 2) {
        color = aces(color);
    } else if (curve == 3) {
        color = color / (1.0 + color);
    }
    outColor = vec4(pow(clamp(color, 0.0, 1.0), vec3(1.0 / 2.2)), 1.0);
}
