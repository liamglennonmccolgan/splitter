// Depth-only pass from a light's point of view, for meshes bent by morph targets.
#version 450
#extension GL_GOOGLE_include_directive : require
#include "morph.glsl"

layout(location = 3) in vec4 inModel0;
layout(location = 4) in vec4 inModel1;
layout(location = 5) in vec4 inModel2;
layout(location = 6) in vec4 inModel3;

layout(set = 1, binding = 0, std140) uniform Frame {
    mat4 viewProjection;
    mat4 lightViewProjection;
} frame;

void main() {
    mat4 model = mat4(inModel0, inModel1, inModel2, inModel3) * skinMatrix();
    gl_Position = frame.lightViewProjection * (model * vec4(morphed(inPosition, 0u), 1.0));
}
