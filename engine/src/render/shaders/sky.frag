// The sky behind the scene: an equirectangular environment map looked up
// along each pixel's view ray. Drawn first in the scene pass, without depth.
#version 450

layout(set = 2, binding = 0) uniform sampler2D environmentMap;

layout(set = 3, binding = 0, std140) uniform Sky {
    mat4 inverseViewProjection;
    vec4 params; // x: intensity
} sky;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

const float kPi = 3.14159265;

void main() {
    vec2 ndc = vec2(inUV.x * 2.0 - 1.0, 1.0 - inUV.y * 2.0);
    vec4 nearPoint = sky.inverseViewProjection * vec4(ndc, 0.0, 1.0);
    vec4 farPoint = sky.inverseViewProjection * vec4(ndc, 1.0, 1.0);
    vec3 d = normalize(farPoint.xyz / farPoint.w - nearPoint.xyz / nearPoint.w);
    vec2 uv = vec2(atan(d.x, -d.z) / (2.0 * kPi) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / kPi);
    // Level 0 explicitly: derivatives jump where u wraps around.
    outColor = vec4(textureLod(environmentMap, uv, 0.0).rgb * sky.params.x, 1.0);
}
