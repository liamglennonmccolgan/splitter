// Depth of what clip planes and holes in textures leave of a surface: for draws seen
// through a portal, which shadow.frag and shadow_cutout.frag know nothing of.
#version 450

layout(set = 2, binding = 0) uniform sampler2D albedoTexture;

const int kMaxClipPlanes = 12;

layout(set = 3, binding = 0, std140) uniform Visible {
    vec4 params; // x: alpha cutoff; yz: texture coordinate scale; w: number of clip planes
    vec4 clipPlanes[kMaxClipPlanes]; // keep where dot(xyz, p) + w >= 0
} visible;

layout(location = 0) in vec3 inWorldPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inColor;
layout(location = 4) in vec4 inLightPosition;

void main() {
    int count = int(visible.params.w);
    for (int i = 0; i < kMaxClipPlanes; ++i) {
        if (i >= count) {
            break;
        }
        if (dot(visible.clipPlanes[i].xyz, inWorldPosition) + visible.clipPlanes[i].w < 0.0) {
            discard;
        }
    }
    float alpha = inColor.a * texture(albedoTexture, inUV * visible.params.yz).a;
    if (alpha < visible.params.x) {
        discard;
    }
}
