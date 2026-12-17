// Depth-only pass from the sun's point of view.
#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 3) in vec4 inModel0;
layout(location = 4) in vec4 inModel1;
layout(location = 5) in vec4 inModel2;
layout(location = 6) in vec4 inModel3;

layout(set = 1, binding = 0, std140) uniform Frame {
    mat4 viewProjection;
    mat4 lightViewProjection;
} frame;

void main() {
    mat4 model = mat4(inModel0, inModel1, inModel2, inModel3);
    gl_Position = frame.lightViewProjection * (model * vec4(inPosition, 1.0));
}
