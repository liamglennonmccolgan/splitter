// Lit mesh fragment shader: hemisphere ambient, one directional light with
// shadows (3x3 PCF), up to 8 point lights, Blinn-Phong highlights, and
// exponential fog. Colors are linear; the output is gamma-encoded. Draws seen
// through a portal keep only the fragments inside their clip planes, and
// none inside a hole (the far side of a portal standing inside a room).
#version 450

layout(set = 2, binding = 0) uniform sampler2D albedoTexture;
layout(set = 2, binding = 1) uniform sampler2DShadow shadowMap;
// The far end of a portal, when it is beyond the main map (counts.w = 1).
layout(set = 2, binding = 2) uniform sampler2DShadow farShadowMap;

const int kMaxPointLights = 8;
const int kMaxClipPlanes = 12;
const int kMaxClipHoles = 4;
const int kMaxHolePlanes = 8;

layout(set = 3, binding = 0, std140) uniform Lighting {
    vec4 sunDirection;  // xyz: direction the light travels; w: 1 if shadows are on
    vec4 sunColor;      // rgb: color * intensity
    vec4 ambient;       // rgb
    vec4 fog;           // rgb: color; a: density
    vec4 cameraPosition;
    vec4 shadowParams;  // x: shadow map texel size; y: depth bias
    vec4 material;      // x: 1 if unlit; z: specular strength
    vec4 counts;        // x: point lights; y: clip planes; z: holes; w: 1 for the far shadow map
    vec4 pointPosition[kMaxPointLights];  // xyz: position; w: range
    vec4 pointColor[kMaxPointLights];     // rgb: color * intensity
    vec4 clipPlanes[kMaxClipPlanes];      // keep where dot(xyz, p) + w >= 0
    vec4 holeCounts;                      // planes in each hole
    vec4 holePlanes[kMaxClipHoles * kMaxHolePlanes]; // hole h: from h * kMaxHolePlanes
} lighting;

layout(location = 0) in vec3 inWorldPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inColor;
layout(location = 4) in vec4 inLightPosition;

layout(location = 0) out vec4 outColor;

float sunShadow(vec3 normal, vec3 toSun) {
    if (lighting.sunDirection.w < 0.5) {
        return 1.0;
    }
    vec3 p = inLightPosition.xyz / inLightPosition.w;
    vec2 uv = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0 || p.z > 1.0) {
        return 1.0;
    }
    // Steeper surfaces need more bias to avoid acne.
    float slope = 1.0 - clamp(dot(normal, toSun), 0.0, 1.0);
    float depth = p.z - lighting.shadowParams.y * (1.0 + 4.0 * slope);
    float texel = lighting.shadowParams.x;
    float sum = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            // Level 0 explicitly: no derivatives, so it is legal inside branches.
            vec3 at = vec3(uv + vec2(x, y) * texel, depth);
            sum += lighting.counts.w > 0.5 ? textureLod(farShadowMap, at, 0.0)
                                           : textureLod(shadowMap, at, 0.0);
        }
    }
    return sum / 9.0;
}

void main() {
    int clipCount = int(lighting.counts.y);
    for (int i = 0; i < kMaxClipPlanes; ++i) {
        if (i >= clipCount) {
            break;
        }
        if (dot(lighting.clipPlanes[i].xyz, inWorldPosition) + lighting.clipPlanes[i].w < 0.0) {
            discard;
        }
    }
    int holes = int(lighting.counts.z);
    for (int h = 0; h < kMaxClipHoles; ++h) {
        if (h >= holes) {
            break;
        }
        int planes = int(lighting.holeCounts[h]);
        bool inside = true;
        for (int i = 0; i < kMaxHolePlanes; ++i) {
            if (i >= planes) {
                break;
            }
            vec4 p = lighting.holePlanes[h * kMaxHolePlanes + i];
            if (dot(p.xyz, inWorldPosition) + p.w < 0.0) {
                inside = false;
                break;
            }
        }
        if (inside) {
            discard;
        }
    }
    // Untextured meshes are bound to a 1x1 white texture, so this always samples.
    vec4 texel = texture(albedoTexture, inUV);
    vec4 base = inColor * vec4(pow(texel.rgb, vec3(2.2)), texel.a);
    vec3 color = base.rgb;
    if (lighting.material.x < 0.5) {
        vec3 n = normalize(inNormal);
        vec3 toCamera = normalize(lighting.cameraPosition.xyz - inWorldPosition);
        float specular = lighting.material.z;

        // Sky above, ground bounce below.
        vec3 lit = lighting.ambient.rgb * (0.65 + 0.35 * n.y) * base.rgb;

        vec3 toSun = -normalize(lighting.sunDirection.xyz);
        float ndl = max(dot(n, toSun), 0.0);
        if (ndl > 0.0) {
            float shadow = sunShadow(n, toSun);
            vec3 h = normalize(toSun + toCamera);
            float spec = pow(max(dot(n, h), 0.0), 32.0) * specular;
            lit += (base.rgb * ndl + spec) * lighting.sunColor.rgb * shadow;
        }

        int count = int(lighting.counts.x);
        for (int i = 0; i < kMaxPointLights; ++i) {
            if (i >= count) {
                break;
            }
            vec3 toLight = lighting.pointPosition[i].xyz - inWorldPosition;
            float dist = length(toLight);
            float range = lighting.pointPosition[i].w;
            if (dist >= range) {
                continue;
            }
            vec3 l = toLight / max(dist, 1e-4);
            float falloff = 1.0 - dist / range;
            falloff *= falloff;
            float pndl = max(dot(n, l), 0.0);
            vec3 h = normalize(l + toCamera);
            float spec = pow(max(dot(n, h), 0.0), 32.0) * specular;
            lit += (base.rgb * pndl + spec) * lighting.pointColor[i].rgb * falloff;
        }
        color = lit;
    }
    float density = lighting.fog.a;
    if (density > 0.0) {
        float d = length(lighting.cameraPosition.xyz - inWorldPosition);
        float visibility = exp(-density * d);
        color = mix(lighting.fog.rgb, color, visibility);
    }
    outColor = vec4(pow(max(color, vec3(0.0)), vec3(1.0 / 2.2)), base.a);
}
