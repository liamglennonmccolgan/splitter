// Lit vertex shader for skinned meshes: mesh.vert plus joints. Each vertex
// blends up to four joint matrices (slot 2: joint indices and weights); the
// joint matrices for this draw arrive in the Skin uniform block.
#version 450

layout(location = 0) in vec3 inPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inModel0;
layout(location = 4) in vec4 inModel1;
layout(location = 5) in vec4 inModel2;
layout(location = 6) in vec4 inModel3;
layout(location = 7) in vec4 inColor;
layout(location = 8) in uvec4 inJoints;
layout(location = 9) in vec4 inWeights;

layout(set = 1, binding = 0, std140) uniform Frame {
    mat4 viewProjection;
    mat4 lightViewProjection;
} frame;

// Must match kMaxSkinJoints in splitter/render/Animation.hpp.
layout(set = 1, binding = 1, std140) uniform Skin {
    mat4 joints[128];
} skin;

layout(location = 0) out vec3 outWorldPosition;
layout(location = 1) out vec3 outNormal;
layout(location = 2) out vec2 outUV;
layout(location = 3) out vec4 outColor;
layout(location = 4) out vec4 outLightPosition;

void main() {
    mat4 skinMatrix = inWeights.x * skin.joints[inJoints.x] + inWeights.y * skin.joints[inJoints.y] +
                      inWeights.z * skin.joints[inJoints.z] + inWeights.w * skin.joints[inJoints.w];
    mat4 model = mat4(inModel0, inModel1, inModel2, inModel3) * skinMatrix;
    vec4 world = model * vec4(inPosition, 1.0);
    mat3 normalMatrix = transpose(inverse(mat3(model)));
    outWorldPosition = world.xyz;
    outNormal = normalMatrix * inNormal;
    outUV = inUV;
    outColor = inColor;
    outLightPosition = frame.lightViewProjection * world;
    gl_Position = frame.viewProjection * world;
}
