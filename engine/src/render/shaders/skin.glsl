// Shared by the vertex shaders of skinned meshes: the matrix that places a copy of the
// mesh, and the one that its joints move a vertex by. Declares locations 3 to 6, 8, and 9
// and the first vertex storage buffer. SKIN_UNIFORMS is how many uniform buffers the
// shader has: SDL wants separate sets in SPIR-V and HLSL but one run of buffer numbers
// in Metal, after the uniform buffers.

layout(location = 3) in vec4 inModel0;
layout(location = 4) in vec4 inModel1;
layout(location = 5) in vec4 inModel2;
layout(location = 6) in vec4 inModel3;
layout(location = 8) in uvec4 inJoints;
layout(location = 9) in vec4 inWeights;

#ifdef TARGET_METAL
layout(set = 0, binding = SKIN_UNIFORMS, std430) readonly buffer Joints {
#else
layout(set = 0, binding = 0, std430) readonly buffer Joints {
#endif
    // Every joint of every skinned draw in the frame.
    mat4 matrices[];
} joints;

/// The copy's matrix. Its first column's last number would always be 0, so it carries
/// where the copy's joints start instead (see uploadInstances in GpuBackend3D.cpp).
mat4 instanceMatrix() {
    return mat4(vec4(inModel0.xyz, 0.0), inModel1, inModel2, inModel3);
}

mat4 skinMatrix() {
    uint first = uint(inModel0.w + 0.5);
    return inWeights.x * joints.matrices[first + inJoints.x] +
           inWeights.y * joints.matrices[first + inJoints.y] +
           inWeights.z * joints.matrices[first + inJoints.z] +
           inWeights.w * joints.matrices[first + inJoints.w];
}
