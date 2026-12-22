// How far everything opaque is from the camera, in meters along the way it looks,
// from the depth buffer. liquid.frag reads it to know what is under a liquid.
#version 450

layout(set = 2, binding = 0) uniform sampler2D depthMap;

layout(set = 3, binding = 0, std140) uniform SceneDepth {
    mat4 inverseProjection;
    vec4 params; // xy: 1 / size
} scene;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

void main() {
    float depth = texelFetch(depthMap, ivec2(gl_FragCoord.xy), 0).r;
    vec2 uv = gl_FragCoord.xy * scene.params.xy;
    vec4 p = scene.inverseProjection * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    outColor = vec4(min(-p.z / p.w, 1e5), 0.0, 0.0, 1.0);
}
