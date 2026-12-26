// Depth-only pass from the sun's point of view, for skinned meshes.
#version 450
#extension GL_GOOGLE_include_directive : require
#define SKIN_UNIFORMS 1
#include "skin.glsl"

layout(location = 0) in vec3 inPosition;

layout(set = 1, binding = 0, std140) uniform Frame {
    mat4 viewProjection;
    mat4 lightViewProjection;
} frame;

void main() {
    mat4 model = instanceMatrix() * skinMatrix();
    gl_Position = frame.lightViewProjection * (model * vec4(inPosition, 1.0));
}
