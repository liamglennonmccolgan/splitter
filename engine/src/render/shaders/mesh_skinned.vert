// Lit vertex shader for skinned meshes: mesh.vert plus joints. Each vertex
// blends up to four joint matrices (slot 2: joint indices and weights) out of a buffer
// with those of the whole frame, so copies in different poses share a draw.
#version 450
#extension GL_GOOGLE_include_directive : require
#define SKIN_UNIFORMS 1
#include "skin.glsl"

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 7) in vec4 inColor;

layout(set = 1, binding = 0, std140) uniform Frame {
    mat4 viewProjection;
    mat4 lightViewProjection;
} frame;

layout(location = 0) out vec3 outWorldPosition;
layout(location = 1) out vec3 outNormal;
layout(location = 2) out vec2 outUV;
layout(location = 3) out vec4 outColor;
layout(location = 4) out vec4 outLightPosition;

void main() {
    mat4 model = instanceMatrix() * skinMatrix();
    vec4 world = model * vec4(inPosition, 1.0);
    mat3 normalMatrix = transpose(inverse(mat3(model)));
    outWorldPosition = world.xyz;
    outNormal = normalMatrix * inNormal;
    outUV = inUV;
    outColor = inColor;
    outLightPosition = frame.lightViewProjection * world;
    gl_Position = frame.viewProjection * world;
}
