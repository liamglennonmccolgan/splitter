// Depth-only pass with holes where the texture is see-through.
#version 450

layout(set = 2, binding = 0) uniform sampler2D albedoTexture;

layout(set = 3, binding = 0, std140) uniform Cutout {
    vec4 params; // x: alpha cutoff; yz: texture coordinate scale
} cutout;

layout(location = 0) in vec2 inUV;

void main() {
    if (texture(albedoTexture, inUV * cutout.params.yz).a < cutout.params.x) {
        discard;
    }
}
