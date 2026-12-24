// Lit vertex shader for meshes bent by morph targets, skinned or not:
// mesh_skinned.vert with the targets' changes added first.
#version 450
#extension GL_GOOGLE_include_directive : require
#include "morph.glsl"

layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inModel0;
layout(location = 4) in vec4 inModel1;
layout(location = 5) in vec4 inModel2;
layout(location = 6) in vec4 inModel3;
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
    mat4 model = mat4(inModel0, inModel1, inModel2, inModel3) * skinMatrix();
    vec4 world = model * vec4(morphed(inPosition, 0u), 1.0);
    mat3 normalMatrix = transpose(inverse(mat3(model)));
    outWorldPosition = world.xyz;
    outNormal = normalMatrix * morphed(inNormal, 3u);
    outUV = inUV;
    outColor = inColor;
    outLightPosition = frame.lightViewProjection * world;
    gl_Position = frame.viewProjection * world;
}
