// Depth-only pass from a light's point of view, for meshes bent by morph targets.
#version 450
#extension GL_GOOGLE_include_directive : require
#include "morph.glsl"


layout(set = 1, binding = 0, std140) uniform Frame {
    mat4 viewProjection;
    mat4 lightViewProjection;
} frame;

void main() {
    mat4 model = instanceMatrix() * skinMatrix();
    gl_Position = frame.lightViewProjection * (model * vec4(morphed(inPosition, 0u), 1.0));
}
