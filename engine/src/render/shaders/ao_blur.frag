// A 4x4 box blur of the occlusion, which hides the 4x4 noise pattern.
#version 450

layout(set = 2, binding = 0) uniform sampler2D occlusionMap;

layout(set = 3, binding = 0, std140) uniform Blur {
    vec4 params; // xy: texel size
} blur;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

void main() {
    float sum = 0.0;
    for (int y = -2; y < 2; ++y) {
        for (int x = -2; x < 2; ++x) {
            sum += textureLod(occlusionMap, inUV + (vec2(x, y) + 0.5) * blur.params.xy, 0.0).r;
        }
    }
    outColor = vec4(vec3(sum / 16.0), 1.0);
}
