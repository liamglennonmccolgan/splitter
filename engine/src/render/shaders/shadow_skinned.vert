// Depth-only pass from the sun's point of view, for skinned meshes.
#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 3) in vec4 inModel0;
layout(location = 4) in vec4 inModel1;
layout(location = 5) in vec4 inModel2;
layout(location = 6) in vec4 inModel3;
layout(location = 8) in uvec4 inJoints;
layout(location = 9) in vec4 inWeights;

layout(set = 1, binding = 0, std140) uniform Frame {
    mat4 viewProjection;
    mat4 lightViewProjection;
} frame;

layout(set = 1, binding = 1, std140) uniform Skin {
    mat4 joints[128];
} skin;

void main() {
    mat4 skinMatrix = inWeights.x * skin.joints[inJoints.x] + inWeights.y * skin.joints[inJoints.y] +
                      inWeights.z * skin.joints[inJoints.z] + inWeights.w * skin.joints[inJoints.w];
    mat4 model = mat4(inModel0, inModel1, inModel2, inModel3) * skinMatrix;
    gl_Position = frame.lightViewProjection * (model * vec4(inPosition, 1.0));
}
