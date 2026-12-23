// Particle fragment shader: texture times color, brightened by `emissive`
// (above 1 feeds bloom), faded by fog. Output is linear HDR.
#version 450

layout(location = 0) in vec2 inUV;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec3 inWorldPosition;

layout(set = 2, binding = 0) uniform sampler2D particleTexture;

layout(set = 3, binding = 0, std140) uniform Look {
    vec4 fog;     // rgb: color; a: density
    vec4 params;  // x: emissive; y: 1 for additive blending;
                  // z: 1 to keep colors as they are (2D) instead of decoding them; w: unused
    vec4 cameraPosition;
} look;

layout(location = 0) out vec4 outColor;

void main() {
    vec4 texel = texture(particleTexture, inUV);
    vec4 color = inColor * vec4(look.params.z > 0.5 ? texel.rgb : pow(texel.rgb, vec3(2.2)), texel.a);
    color.rgb *= look.params.x;
    float density = look.fog.a;
    if (density > 0.0) {
        float d = length(look.cameraPosition.xyz - inWorldPosition);
        float visibility = exp(-density * d);
        // Added light fades out in fog; blended particles take on the fog color.
        color.rgb = look.params.y > 0.5 ? color.rgb * visibility
                                        : mix(look.fog.rgb, color.rgb, visibility);
    }
    if (color.a <= 0.002) {
        discard;
    }
    outColor = vec4(max(color.rgb, vec3(0.0)), color.a);
}
