// Depth-only pass for scattered copies and for textures with holes.
#version 450
#extension GL_GOOGLE_include_directive : require

layout(location = 0) in vec3 inPosition;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inModel0;
layout(location = 4) in vec4 inModel1;
layout(location = 5) in vec4 inModel2;
layout(location = 6) in vec4 inModel3;

#include "scatter.glsl"

layout(location = 0) out vec2 outUV;

void main() {
    mat4 model = scatter.root * mat4(inModel0, inModel1, inModel2, inModel3);
    outUV = inUV;
    gl_Position = frame.lightViewProjection * placeCopy(model, inPosition);
}
