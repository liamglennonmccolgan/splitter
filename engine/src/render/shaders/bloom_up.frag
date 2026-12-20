// Bloom, going up: a 3x3 tent filter of the smaller level, added onto the
// larger one by blending.
#version 450

layout(set = 2, binding = 0) uniform sampler2D source;

layout(set = 3, binding = 0, std140) uniform Bloom {
    vec4 params; // xy: source texel size
} bloom;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

vec3 tap(float x, float y) {
    return textureLod(source, inUV + vec2(x, y) * bloom.params.xy, 0.0).rgb;
}

void main() {
    vec3 sum = tap(0.0, 0.0) * 4.0;
    sum += (tap(-1.0, 0.0) + tap(1.0, 0.0) + tap(0.0, -1.0) + tap(0.0, 1.0)) * 2.0;
    sum += tap(-1.0, -1.0) + tap(1.0, -1.0) + tap(-1.0, 1.0) + tap(1.0, 1.0);
    outColor = vec4(sum / 16.0, 1.0);
}
