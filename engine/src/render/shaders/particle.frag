// Particle fragment shader for 2D games: texture times color, as they are.
// 3D scenes use particle_scene.frag.
#version 450

layout(location = 0) in vec2 inUV;
layout(location = 1) in vec4 inColor;

layout(set = 2, binding = 0) uniform sampler2D particleTexture;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 color = inColor * texture(particleTexture, inUV);
    if (color.a <= 0.002) {
        discard;
    }
    outColor = vec4(max(color.rgb, vec3(0.0)), color.a);
}
