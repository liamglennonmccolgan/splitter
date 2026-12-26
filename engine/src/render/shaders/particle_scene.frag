// Particle fragment shader for 3D scenes: texture times color, brightened by
// `emissive` (above 1 feeds bloom), lit by the scene as far as the effect asks for
// it, and faded by fog and where the particle runs into something solid. Output is
// linear HDR. 2D games use particle.frag.
#version 450
#extension GL_GOOGLE_include_directive : require
#define NO_SURFACE

layout(location = 0) in vec2 inUV;
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec3 inWorldPosition;
layout(location = 3) in vec4 inAcross; // xyz: from the middle, 1 long at the edges; w: size
layout(location = 4) in vec4 inLightPosition;

#include "lighting.glsl"

layout(set = 2, binding = 9) uniform sampler2D sceneDistance; // scene_depth.frag

layout(set = 3, binding = 1, std140) uniform Look {
    vec4 params;  // x: emissive; y: 1 for additive blending; z: softness; w: how much it is lit
    vec4 forward; // xyz: the way the camera looks
} look;

layout(location = 0) out vec4 outColor;

// Light gets into a puff, so it reaches past the edge of the lit half. As bright
// overall as a solid thing of the same shape.
float wrapped(float ndl) {
    const float wrap = 0.5;
    return max(ndl + wrap, 0.0) / ((1.0 + wrap) * (1.0 + wrap));
}

// The light on this spot. One look into each shadow map is enough: the maps filter
// it, particles have no sharp edges, and many of them overlap.
vec3 lightHere() {
    vec3 v = normalize(lighting.cameraPosition.xyz - inWorldPosition);
    // The square stands for a ball.
    vec3 a = inAcross.xyz;
    vec3 n = normalize(a + v * sqrt(max(1.0 - dot(a, a), 0.0)));
    vec3 light = irradiance(n);

    float sun = 1.0;
    vec3 p;
    if (lighting.sunDirection.w > 0.5 && sunShadowPoint(inLightPosition, p)) {
        sun = textureLod(shadowMap, vec3(p.xy, p.z - lighting.shadowParams.y), 0.0);
    }
    light += lighting.sunColor.rgb * sun * wrapped(-dot(n, normalize(lighting.sunDirection.xyz)));

    int count = int(lighting.counts.x);
    for (int i = 0; i < kMaxLights; ++i) {
        if (i >= count) {
            break;
        }
        vec3 l;
        float dist;
        float falloff = localFalloff(i, l, dist);
        if (falloff <= 0.0) {
            continue;
        }
        if (lighting.lightColor[i].w > -0.5) {
            vec3 from = inWorldPosition - lighting.lightPosition[i].xyz;
            if (localShadowPoint(shadowViewFor(i, from), inWorldPosition, p)) {
                falloff *= textureLod(lightShadowMap, p, 0.0);
            }
        }
        light += lighting.lightColor[i].rgb * falloff * wrapped(dot(n, l));
    }
    return light;
}

void main() {
    vec4 texel = texture(albedoTexture, inUV);
    vec4 color = inColor * vec4(pow(texel.rgb, vec3(2.2)), texel.a);
    vec3 toEye = lighting.cameraPosition.xyz - inWorldPosition;
    float soft = look.params.z * inAcross.w;
    if (soft > 0.0) {
        float behind = texelFetch(sceneDistance, ivec2(gl_FragCoord.xy), 0).r;
        color.a *= smoothstep(0.0, soft, behind + dot(toEye, look.forward.xyz));
    }
    if (color.a <= 0.002) {
        discard;
    }
    color.rgb *= look.params.x;
    if (look.params.w > 0.0) {
        color.rgb *= mix(vec3(1.0), lightHere(), look.params.w);
    }
    float density = lighting.fog.a;
    if (density > 0.0) {
        float visibility = exp(-density * length(toEye));
        // Added light fades out in fog; blended particles take on the fog color.
        color.rgb = look.params.y > 0.5 ? color.rgb * visibility
                                        : mix(lighting.fog.rgb, color.rgb, visibility);
    }
    outColor = vec4(max(color.rgb, vec3(0.0)), color.a);
}
