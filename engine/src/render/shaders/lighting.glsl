// What mesh.glsl, liquid.frag, and particle_scene.frag share: the lights, their
// shadows, the sky, and how surfaces reflect them. Particles have no surface: they
// define NO_SURFACE, and declare their own inputs.

layout(set = 2, binding = 0) uniform sampler2D albedoTexture;
layout(set = 2, binding = 1) uniform sampler2DShadow shadowMap;
// Unused maps are bound to neutral 1x1 textures (white, or a flat normal).
layout(set = 2, binding = 2) uniform sampler2D normalMap;
layout(set = 2, binding = 3) uniform sampler2D metallicRoughnessMap; // G: roughness, B: metallic
layout(set = 2, binding = 4) uniform sampler2D occlusionMap;         // R
layout(set = 2, binding = 5) uniform sampler2D emissiveMap;
layout(set = 2, binding = 6) uniform sampler2D environmentMap;     // equirectangular, blurred mips
layout(set = 2, binding = 7) uniform sampler2DShadow lightShadowMap; // point and spot light atlas
layout(set = 2, binding = 8) uniform sampler2D occlusionScreen;     // SSAO, screen space

const int kMaxLights = 8;
const int kMaxShadowViews = 16;
const int kAtlasTiles = 4;
const int kMaxClipPlanes = 12;

layout(set = 3, binding = 0, std140) uniform Lighting {
    vec4 sunDirection;  // xyz: direction the light travels; w: 1 if shadows are on
    vec4 sunColor;      // rgb: color * intensity; w: 1 if there is a metallic-roughness map
    vec4 ambient;       // rgb; w: 1 if there is an occlusion map
    vec4 fog;           // rgb: color; a: density
    vec4 cameraPosition;
    vec4 shadowParams;  // x: shadow map texel size; y: depth bias; z: atlas texel size; w: 1 for 4 lookups, not 9
    vec4 material;      // x: 1 if unlit; y: metallic; z: roughness; w: specular (reflectance)
    vec4 surface;       // x: normal scale; y: occlusion strength; z: 1 if there is a normal map; w: u scale
    vec4 emissive;      // rgb: emissive factor; w: v scale
    vec4 sky;           // rgb: the sky's color (linear), for reflections; w: 1 if there is an emissive map
    vec4 counts;        // x: number of lights; y: number of clip planes; z: alpha cutoff; w: 1 if two-sided
    vec4 environment;   // x: 1 with an environment map; y: its intensity; z: its last mip; w: 1 with SSAO
    vec4 screen;        // xy: 1 / target size; z: 1 if alpha says how much of a pixel is covered;
                        // w: 1 if ground textures are laid on slopes from the side
    vec4 irradiance[9]; // rgb: spherical harmonics of diffuse ambient light
    vec4 lightPosition[kMaxLights];  // xyz: position; w: range
    vec4 lightColor[kMaxLights];     // rgb: color * intensity; w: first shadow view, or -1
    vec4 lightSpot[kMaxLights];      // xyz: direction; w: cos(outer angle), or -2 for point lights
    vec4 lightCone[kMaxLights];      // x: cos(inner angle)
    mat4 shadowViews[kMaxShadowViews];
    vec4 clipPlanes[kMaxClipPlanes]; // keep where dot(xyz, p) + w >= 0
} lighting;

#ifndef NO_SURFACE
layout(location = 0) in vec3 inWorldPosition;
layout(location = 1) in vec3 inNormal;
layout(location = 2) in vec2 inUV;
layout(location = 3) in vec4 inColor;
layout(location = 4) in vec4 inLightPosition;
#endif

// Where to look in the sun's shadow map (xy), and how deep (z). False outside it.
bool sunShadowPoint(vec4 lightPosition, out vec3 p) {
    p = lightPosition.xyz / lightPosition.w;
    p.xy = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    return p.x >= 0.0 && p.x <= 1.0 && p.y >= 0.0 && p.y <= 1.0 && p.z <= 1.0;
}

// How much of the sun reaches a spot, given where it is in the shadow map.
float sunShadow(vec3 normal, vec3 toSun, vec4 lightPosition) {
    if (lighting.sunDirection.w < 0.5) {
        return 1.0;
    }
    vec3 p;
    if (!sunShadowPoint(lightPosition, p)) {
        return 1.0;
    }
    // Steeper surfaces need more bias to avoid acne.
    float slope = 1.0 - clamp(dot(normal, toSun), 0.0, 1.0);
    float depth = p.z - lighting.shadowParams.y * (1.0 + 4.0 * slope);
    float texel = lighting.shadowParams.x;
    float sum = 0.0;
    if (lighting.shadowParams.w > 0.5) {
        for (int i = 0; i < 4; ++i) {
            vec2 corner = vec2(float(i & 1), float(i >> 1)) * 1.5 - 0.75;
            sum += textureLod(shadowMap, vec3(p.xy + corner * texel, depth), 0.0);
        }
        return sum * 0.25;
    }
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            // Level 0 explicitly: no derivatives, so it is legal inside branches.
            sum += textureLod(shadowMap, vec3(p.xy + vec2(x, y) * texel, depth), 0.0);
        }
    }
    return sum / 9.0;
}

const float kPi = 3.14159265;

// Where to look in the atlas for a shadow view's tile (tile = view index), and how
// deep. False in front of or behind what the view covers.
bool localShadowPoint(int view, vec3 position, out vec3 point) {
    vec4 c = lighting.shadowViews[view] * vec4(position, 1.0);
    vec3 p = c.xyz / c.w;
    point = vec3(0.0);
    if (c.w <= 0.0 || p.z <= 0.0 || p.z >= 1.0) {
        return false;
    }
    vec2 uv = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    float tileTexels = 1.0 / (lighting.shadowParams.z * float(kAtlasTiles));
    // Keep the 3x3 filter inside the tile.
    uv = clamp(uv, vec2(1.5 / tileTexels), vec2(1.0 - 1.5 / tileTexels));
    vec2 origin = vec2(float(view % kAtlasTiles), float(view / kAtlasTiles));
    point = vec3((origin + uv) / float(kAtlasTiles), p.z - 0.0002);
    return true;
}

// Shadow from a point or spot light.
float localShadow(int view, vec3 position) {
    vec3 p;
    if (!localShadowPoint(view, position, p)) {
        return 1.0;
    }
    float texel = lighting.shadowParams.z;
    float sum = 0.0;
    if (lighting.shadowParams.w > 0.5) {
        for (int i = 0; i < 4; ++i) {
            vec2 corner = vec2(float(i & 1), float(i >> 1)) * 1.5 - 0.75;
            sum += textureLod(lightShadowMap, vec3(p.xy + corner * texel, p.z), 0.0);
        }
        return sum * 0.25;
    }
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            sum += textureLod(lightShadowMap, vec3(p.xy + vec2(x, y) * texel, p.z), 0.0);
        }
    }
    return sum / 9.0;
}

// Which shadow view of a light covers a point: spot lights have one; point
// lights have six, one per cube face (+X, -X, +Y, -Y, +Z, -Z).
int shadowViewFor(int i, vec3 fromLight) {
    int first = int(lighting.lightColor[i].w + 0.5);
    if (lighting.lightSpot[i].w > -1.5) {
        return first;
    }
    vec3 a = abs(fromLight);
    if (a.x >= a.y && a.x >= a.z) {
        return first + (fromLight.x > 0.0 ? 0 : 1);
    }
    if (a.y >= a.z) {
        return first + (fromLight.y > 0.0 ? 2 : 3);
    }
    return first + (fromLight.z > 0.0 ? 4 : 5);
}

vec3 irradiance(vec3 n) {
    vec3 sum = lighting.irradiance[0].rgb * 0.282095;
    sum += lighting.irradiance[1].rgb * (0.488603 * n.y);
    sum += lighting.irradiance[2].rgb * (0.488603 * n.z);
    sum += lighting.irradiance[3].rgb * (0.488603 * n.x);
    sum += lighting.irradiance[4].rgb * (1.092548 * n.x * n.y);
    sum += lighting.irradiance[5].rgb * (1.092548 * n.y * n.z);
    sum += lighting.irradiance[6].rgb * (0.315392 * (3.0 * n.z * n.z - 1.0));
    sum += lighting.irradiance[7].rgb * (1.092548 * n.x * n.z);
    sum += lighting.irradiance[8].rgb * (0.546274 * (n.x * n.x - n.y * n.y));
    return max(sum, vec3(0.0));
}

vec3 environmentColor(vec3 direction, float lod) {
    vec3 d = normalize(direction);
    vec2 uv = vec2(atan(d.x, -d.z) / (2.0 * kPi) + 0.5, acos(clamp(d.y, -1.0, 1.0)) / kPi);
    return textureLod(environmentMap, uv, lod).rgb;
}

// Tangent frame from screen-space derivatives, so meshes need no tangents.
mat3 cotangentFrame(vec3 n, vec3 p, vec2 uv) {
    vec3 dp1 = dFdx(p);
    vec3 dp2 = dFdy(p);
    vec2 duv1 = dFdx(uv);
    vec2 duv2 = dFdy(uv);
    vec3 dp2perp = cross(dp2, n);
    vec3 dp1perp = cross(n, dp1);
    vec3 t = dp2perp * duv1.x + dp1perp * duv2.x;
    vec3 b = dp2perp * duv1.y + dp1perp * duv2.y;
    // The derivation assumes (dFdx, dFdy, n) is right-handed; framebuffers whose y
    // runs down flip it, so take the determinant's sign.
    float handedness = dot(cross(dp1, dp2), n) < 0.0 ? -1.0 : 1.0;
    float scale = handedness * inversesqrt(max(max(dot(t, t), dot(b, b)), 1e-20));
    return mat3(t * scale, b * scale, n);
}

// GGX distribution times correlated Smith visibility, times pi (light
// intensities here are "times pi", so a white Lambert surface lit head-on
// by intensity 1 shows its own color).
float specularLobe(float ndh, float ndl, float ndv, float roughness) {
    float a = roughness * roughness;
    float a2 = a * a;
    float d = ndh * ndh * (a2 - 1.0) + 1.0;
    float distribution = a2 / (kPi * d * d);
    float gv = ndl * sqrt(ndv * ndv * (1.0 - a2) + a2);
    float gl = ndv * sqrt(ndl * ndl * (1.0 - a2) + a2);
    float visibility = 0.5 / max(gv + gl, 1e-5);
    return kPi * distribution * visibility;
}

vec3 fresnel(vec3 f0, float vdh) {
    return f0 + (1.0 - f0) * pow(1.0 - vdh, 5.0);
}

// Light reflected from one direction: diffuse plus GGX highlight.
vec3 shadeLight(vec3 n, vec3 v, vec3 l, vec3 radiance, vec3 diffuseColor, vec3 f0,
                float roughness) {
    float ndl = max(dot(n, l), 0.0);
    if (ndl <= 0.0) {
        return vec3(0.0);
    }
    vec3 h = normalize(l + v);
    float ndv = max(dot(n, v), 1e-4);
    vec3 f = fresnel(f0, max(dot(v, h), 0.0));
    vec3 specular = f * specularLobe(max(dot(n, h), 0.0), ndl, ndv, roughness);
    return ((1.0 - f) * diffuseColor + specular) * radiance * ndl;
}

// Karis' analytic fit of the split-sum environment BRDF.
vec3 environmentBrdf(vec3 f0, float roughness, float ndv) {
    const vec4 c0 = vec4(-1.0, -0.0275, -0.572, 0.022);
    const vec4 c1 = vec4(1.0, 0.0425, 1.04, -0.04);
    vec4 r = roughness * c0 + c1;
    float a004 = min(r.x * r.x, exp2(-9.28 * ndv)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + ab.y;
}

// The ambient hemisphere: brighter toward the sky, dimmer toward the ground.
vec3 hemisphere(vec3 direction) {
    return lighting.ambient.rgb * (0.65 + 0.35 * direction.y);
}

// What a mirror would show in a direction: the sky above the horizon, the
// ambient-lit ground below.
vec3 reflection(vec3 direction) {
    vec3 ground = lighting.ambient.rgb * 0.5;
    return mix(ground, max(lighting.sky.rgb, lighting.ambient.rgb),
               smoothstep(-0.15, 0.25, direction.y));
}

// Point or spot light i at this fragment, if nothing is in the way: how much of it
// is left at this distance and this near the edge of its cone. `l` is the way to it.
float localFalloff(int i, out vec3 l, out float dist) {
    vec3 toLight = lighting.lightPosition[i].xyz - inWorldPosition;
    dist = length(toLight);
    l = vec3(0.0);
    float range = lighting.lightPosition[i].w;
    if (dist >= range) {
        return 0.0;
    }
    l = toLight / max(dist, 1e-4);
    float falloff = 1.0 - dist / range;
    falloff *= falloff;
    float cosOuter = lighting.lightSpot[i].w;
    if (cosOuter > -1.5) {
        float cosAngle = dot(-l, lighting.lightSpot[i].xyz);
        float cosInner = lighting.lightCone[i].x;
        falloff *= cosInner - cosOuter > 1e-5
                       ? smoothstep(cosOuter, cosInner, cosAngle)
                       : step(cosOuter, cosAngle);
    }
    return falloff;
}

#ifndef NO_SURFACE
// Point or spot light i on this fragment's surface, shadowed. `l` is the way to it.
vec3 localLight(int i, vec3 n, out vec3 l) {
    float dist;
    float falloff = localFalloff(i, l, dist);
    if (falloff <= 0.0 || dot(n, l) <= 0.0) {
        return vec3(0.0);
    }
    if (lighting.lightColor[i].w > -0.5) {
        // Push the lookup off the surface by about a shadow texel at this distance.
        float texelWorld = 2.5 * dist / (1.0 / (lighting.shadowParams.z * float(kAtlasTiles)));
        vec3 geometric = normalize(inNormal);
        vec3 offset = inWorldPosition + geometric * texelWorld * (1.0 - 0.5 * dot(geometric, l));
        falloff *= localShadow(shadowViewFor(i, offset - lighting.lightPosition[i].xyz), offset);
    }
    return lighting.lightColor[i].rgb * falloff;
}
#endif

vec3 withFog(vec3 color) {
    float density = lighting.fog.a;
    if (density > 0.0) {
        float d = length(lighting.cameraPosition.xyz - inWorldPosition);
        color = mix(lighting.fog.rgb, color, exp(-density * d));
    }
    return color;
}

// Cuts away what is outside the draw's clip planes.
void clipToPlanes() {
    int clipCount = int(lighting.counts.y);
    for (int i = 0; i < kMaxClipPlanes; ++i) {
        if (i >= clipCount) {
            break;
        }
        if (dot(lighting.clipPlanes[i].xyz, inWorldPosition) + lighting.clipPlanes[i].w < 0.0) {
            discard;
        }
    }
}
