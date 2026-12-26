// Shared by the vertex shaders of morphed meshes: joints (skin.glsl), and the
// morph targets that move a vertex before its joints do. Declares location 0,
// vertex uniform 1, and the second vertex storage buffer.
#define SKIN_UNIFORMS 2
#include "skin.glsl"

layout(location = 0) in vec3 inPosition;

// `targets` holds two per element, as number, weight, number, weight. Its size
// is half of kMaxActiveMorphs in splitter/render/Animation.hpp.
layout(set = 1, binding = 1, std140) uniform Morph {
    uint count;
    uint vertices;
    uint unused0;
    uint unused1;
    vec4 targets[64];
} morph;

#ifdef TARGET_METAL
layout(set = 0, binding = 3, std430) readonly buffer Deltas {
#else
layout(set = 0, binding = 1, std430) readonly buffer Deltas {
#endif
    // Position and normal change of every vertex, target after target.
    float values[];
} deltas;

/// Adds what the active morph targets change (`first` 0: the position, 3: the normal).
vec3 morphed(vec3 value, uint first) {
    for (uint i = 0u; i < morph.count; ++i) {
        vec4 pair = morph.targets[i / 2u];
        vec2 target = (i % 2u) == 0u ? pair.xy : pair.zw;
        uint at = (uint(target.x) * morph.vertices + uint(gl_VertexIndex)) * 6u + first;
        value += vec3(deltas.values[at], deltas.values[at + 1u], deltas.values[at + 2u]) * target.y;
    }
    return value;
}
