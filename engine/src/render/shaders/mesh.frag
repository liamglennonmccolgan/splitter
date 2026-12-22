// Lit mesh fragment shader, physically based (glTF metallic-roughness): GGX
// highlights with correlated Smith visibility and Schlick Fresnel, one
// directional light with shadows (3x3 PCF), up to 8 point and spot lights
// (with shadows from a shared atlas), image-based ambient light (diffuse from
// spherical harmonics, reflections from a blurred sky map, or a sky color and
// ground hemisphere without one), screen-space ambient occlusion, normal,
// metallic-roughness, occlusion, and emissive maps, and exponential fog.
// Output is linear HDR light; post.frag tone maps it. Draws seen through a
// portal keep only the fragments inside their clip planes.
#version 450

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
    vec4 sunColor;      // rgb: color * intensity
    vec4 ambient;       // rgb
    vec4 fog;           // rgb: color; a: density
    vec4 cameraPosition;
    vec4 shadowParams;  // x: shadow map texel size; y: depth bias; z: atlas texel size
    vec4 material;      // x: 1 if unlit; y: metallic; z: roughness; w: specular (reflectance)
    vec4 surface;       // x: normal scale; y: occlusion strength; z: 1 if there is a normal map; w: u scale
    vec4 emissive;      // rgb: emissive factor; w: v scale
    vec4 sky;           // rgb: the sky's color (linear), for reflections
    vec4 counts;        // x: number of lights; y: number of clip planes; z: alpha cutoff; w: 1 if two-sided
    vec4 environment;   // x: 1 with an environment map; y: its intensity; z: its last mip; w: 1 with SSAO
    vec4 screen;        // xy: 1 / target size
    vec4 irradiance[9]; // rgb: spherical harmonics of diffuse ambient light
    vec4 lightPosition[kMaxLights];  // xyz: position; w: range
    vec4 lightColor[kMaxLights];     // rgb: color * intensity; w: first shadow view, or -1
    vec4 lightSpot[kMaxLights];      // xyz: direction; w: cos(outer angle), or -2 for point lights
    vec4 lightCone[kMaxLights];      // x: cos(inner angle)
    mat4 shadowViews[kMaxShadowViews];
    vec4 clipPlanes[kMaxClipPlanes]; // keep where dot(xyz, p) + w >= 0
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
            sum += textureLod(shadowMap, vec3(uv + vec2(x, y) * texel, depth), 0.0);
        }
    }
    return sum / 9.0;
}

const float kPi = 3.14159265;

// Shadow from a point or spot light's tile in the atlas (tile = view index).
float localShadow(int view, vec3 position) {
    vec4 c = lighting.shadowViews[view] * vec4(position, 1.0);
    vec3 p = c.xyz / c.w;
    if (c.w <= 0.0 || p.z <= 0.0 || p.z >= 1.0) {
        return 1.0;
    }
    vec2 uv = vec2(p.x * 0.5 + 0.5, 0.5 - p.y * 0.5);
    float texel = lighting.shadowParams.z;
    float tileTexels = 1.0 / (texel * float(kAtlasTiles));
    // Keep the 3x3 filter inside the tile.
    uv = clamp(uv, vec2(1.5 / tileTexels), vec2(1.0 - 1.5 / tileTexels));
    vec2 origin = vec2(float(view % kAtlasTiles), float(view / kAtlasTiles));
    vec2 atlas = (origin + uv) / float(kAtlasTiles);
    float depth = p.z - 0.0002;
    float sum = 0.0;
    for (int y = -1; y <= 1; ++y) {
        for (int x = -1; x <= 1; ++x) {
            sum += textureLod(lightShadowMap, vec3(atlas + vec2(x, y) * texel, depth), 0.0);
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
    vec2 uv = inUV * vec2(lighting.surface.w, lighting.emissive.w);
    // Untextured meshes are bound to a 1x1 white texture, so this always samples.
    vec4 texel = texture(albedoTexture, uv);
    vec4 base = inColor * vec4(pow(texel.rgb, vec3(2.2)), texel.a);
    if (base.a < lighting.counts.z) {
        discard;
    }
    vec3 color = base.rgb;
    if (lighting.material.x < 0.5) {
        vec3 n = normalize(inNormal);
        if (lighting.surface.z > 0.5) {
            // glTF normal maps: +Y points up the image, which is toward smaller v.
            vec3 m = texture(normalMap, uv).xyz * 2.0 - 1.0;
            m.xy *= vec2(lighting.surface.x, -lighting.surface.x);
            n = normalize(cotangentFrame(n, inWorldPosition, uv) * m);
        }
        vec3 v = normalize(lighting.cameraPosition.xyz - inWorldPosition);
        vec4 mr = texture(metallicRoughnessMap, uv);
        float metallic = clamp(lighting.material.y * mr.b, 0.0, 1.0);
        float roughness = clamp(lighting.material.z * mr.g, 0.045, 1.0);
        float reflectance = lighting.material.w;
        float occlusion = mix(1.0, texture(occlusionMap, uv).r, lighting.surface.y);
        vec3 f0 = mix(vec3(0.16 * reflectance * reflectance), base.rgb, metallic);
        vec3 diffuseColor = base.rgb * (1.0 - metallic);
        // Leaves and blades keep one normal for both sides.
        float facing = dot(n, v);
        float ndv = max(lighting.counts.w > 0.5 ? abs(facing) : facing, 1e-4);

        if (lighting.environment.w > 0.5) {
            occlusion *= textureLod(occlusionScreen, gl_FragCoord.xy * lighting.screen.xy, 0.0).r;
        }
        // Ambient: diffuse light from all around the normal, and the sky or
        // ground reflected toward the eye.
        vec3 lit = diffuseColor * irradiance(n) * occlusion;
        vec3 r = reflect(-v, n);
        vec3 env;
        if (lighting.environment.x > 0.5) {
            // Rougher surfaces read blurrier levels of the sky map.
            env = environmentColor(r, roughness * lighting.environment.z) * lighting.environment.y;
        } else {
            // Rough surfaces blur the reflection toward the ambient average.
            env = mix(reflection(r), hemisphere(r), roughness * roughness);
        }
        lit += environmentBrdf(f0, roughness, ndv) * env * occlusion;

        vec3 toSun = -normalize(lighting.sunDirection.xyz);
        if (dot(n, toSun) > 0.0) {
            float shadow = sunShadow(n, toSun);
            lit += shadeLight(n, v, toSun, lighting.sunColor.rgb * shadow, diffuseColor, f0,
                              roughness);
        }

        int count = int(lighting.counts.x);
        vec3 geometric = normalize(inNormal);
        for (int i = 0; i < kMaxLights; ++i) {
            if (i >= count) {
                break;
            }
            vec3 toLight = lighting.lightPosition[i].xyz - inWorldPosition;
            float dist = length(toLight);
            float range = lighting.lightPosition[i].w;
            if (dist >= range) {
                continue;
            }
            vec3 l = toLight / max(dist, 1e-4);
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
            if (falloff <= 0.0 || dot(n, l) <= 0.0) {
                continue;
            }
            if (lighting.lightColor[i].w > -0.5) {
                // Push the lookup off the surface by about a shadow texel at this distance.
                float texelWorld = 2.5 * dist / (1.0 / (lighting.shadowParams.z * float(kAtlasTiles)));
                vec3 offset = inWorldPosition + geometric * texelWorld * (1.0 - 0.5 * dot(geometric, l));
                falloff *= localShadow(shadowViewFor(i, offset - lighting.lightPosition[i].xyz), offset);
            }
            lit += shadeLight(n, v, l, lighting.lightColor[i].rgb * falloff, diffuseColor, f0,
                              roughness);
        }
        color = lit;
    }
    vec4 glow = texture(emissiveMap, uv);
    color += lighting.emissive.rgb * pow(glow.rgb, vec3(2.2));
    float density = lighting.fog.a;
    if (density > 0.0) {
        float d = length(lighting.cameraPosition.xyz - inWorldPosition);
        float visibility = exp(-density * d);
        color = mix(lighting.fog.rgb, color, visibility);
    }
    outColor = vec4(max(color, vec3(0.0)), base.a);
}
