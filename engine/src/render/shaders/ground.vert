// Lit vertex shader for terrain: mesh.vert, but textures are laid on the ground
// from above by the mesh's own x and z, and the texture coordinate's u is the
// opacity of the layer being drawn. Every layer of a tile runs through here with
// the same positions, so their depths match exactly.
#version 450

layout(location = 0) in vec3 inPosition;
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

invariant gl_Position;

void main() {
    mat4 model = mat4(inModel0, inModel1, inModel2, inModel3);
    vec4 world = model * vec4(inPosition, 1.0);
    mat3 normalMatrix = transpose(inverse(mat3(model)));
    outWorldPosition = world.xyz;
    outNormal = normalMatrix * inNormal;
    outUV = inPosition.xz;
    outColor = inColor * vec4(1.0, 1.0, 1.0, inUV.x);
    outLightPosition = frame.lightViewProjection * world;
    gl_Position = frame.viewProjection * world;
}
