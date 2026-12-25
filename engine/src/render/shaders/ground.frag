// Lit terrain fragment shader: mesh.glsl, with textures laid on by where the ground
// is and which way it faces instead of by texture coordinates.
#version 450
#extension GL_GOOGLE_include_directive : require
#define GROUND
#include "mesh.glsl"
