// The body of mesh.frag and ground.frag: lit surfaces, physically based (glTF metallic-roughness): GGX
// highlights with correlated Smith visibility and Schlick Fresnel, one
// directional light with shadows (3x3 PCF), up to 8 point and spot lights
// (with shadows from a shared atlas), image-based ambient light (diffuse from
// spherical harmonics, reflections from a blurred sky map, or a sky color and
// ground hemisphere without one), screen-space ambient occlusion, normal,
// metallic-roughness, occlusion, and emissive maps, and exponential fog.
// Output is linear HDR light; post.frag tone maps it. Draws seen through a
// portal keep only the fragments inside their clip planes.
#include "lighting.glsl"

layout(location = 0) out vec4 outColor;

#ifdef GROUND
layout(location = 5) in vec3 inGroundPosition;
layout(location = 6) in vec3 inGroundNormal;

// Textures are laid on the ground from three sides, and each shows as far as the
// ground faces it: from above alone they would stretch down a cliff.
struct Layout {
    vec2 uv[3]; // along x, y, and z
    vec2 dx[3]; // how each changes from pixel to pixel
    vec2 dy[3];
    vec3 share;
};
Layout ground;

void lay() {
    vec2 scale = vec2(lighting.surface.w, lighting.emissive.w);
    vec3 p = inGroundPosition;
    // Images run down, so on the sides their top is up.
    ground.uv = vec2[3](vec2(p.z, -p.y) * scale, p.xz * scale, vec2(p.x, -p.y) * scale);
    for (int i = 0; i < 3; ++i) {
        ground.dx[i] = dFdx(ground.uv[i]);
        ground.dy[i] = dFdy(ground.uv[i]);
    }
    vec3 share = vec3(0.0, 1.0, 0.0);
    if (lighting.screen.w > 0.5) {
        share = abs(normalize(inGroundNormal));
        share *= share;
        share *= share; // to the 4th: a short blend, so little is seen twice
        share /= share.x + share.y + share.z;
        // Level ground, most of it, needs no other side.
        share = max(share - 0.02, vec3(0.0));
        share /= share.x + share.y + share.z;
    }
    ground.share = share;
}

vec4 surfaceTexture(sampler2D map) {
    vec4 sum = vec4(0.0);
    for (int i = 0; i < 3; ++i) {
        if (ground.share[i] > 0.0) {
            sum += textureGrad(map, ground.uv[i], ground.dx[i], ground.dy[i]) * ground.share[i];
        }
    }
    return sum;
}
#else
vec2 uv;

void lay() {
    uv = inUV * vec2(lighting.surface.w, lighting.emissive.w);
}

vec4 surfaceTexture(sampler2D map) {
    return texture(map, uv);
}
#endif

// Bends a normal by what the normal map says at some texture coordinates.
vec3 bent(vec3 n, vec3 texel, mat3 frame) {
    // glTF normal maps: +Y points up the image, which is toward smaller v.
    vec3 m = texel * 2.0 - 1.0;
    m.xy *= vec2(lighting.surface.x, -lighting.surface.x);
    return normalize(frame * m);
}

vec3 mappedNormal(vec3 n) {
#ifdef GROUND
    vec3 sum = vec3(0.0);
    for (int i = 0; i < 3; ++i) {
        mat3 frame = cotangentFrame(n, inWorldPosition, ground.uv[i]);
        if (ground.share[i] > 0.0) {
            vec3 m = textureGrad(normalMap, ground.uv[i], ground.dx[i], ground.dy[i]).xyz;
            sum += bent(n, m, frame) * ground.share[i];
        }
    }
    return normalize(sum);
#else
    return bent(n, texture(normalMap, uv).xyz, cotangentFrame(n, inWorldPosition, uv));
#endif
}

void main() {
    clipToPlanes();
    lay();
    // Untextured meshes are bound to a 1x1 white texture, so this always samples.
    vec4 texel = surfaceTexture(albedoTexture);
    vec4 base = inColor * vec4(pow(texel.rgb, vec3(2.2)), texel.a);
    float cutoff = lighting.counts.z;
    if (lighting.screen.z > 0.5) {
        // The edge of a hole covers part of a pixel, not all or nothing of it.
        float width = max(fwidth(base.a), 1e-4);
        base.a = cutoff > 0.0 ? clamp((base.a - cutoff) / width + 0.5, 0.0, 1.0) : 1.0;
        if (base.a <= 0.0) {
            discard;
        }
    } else if (base.a < cutoff) {
        discard;
    }
    vec3 color = base.rgb;
    if (lighting.material.x < 0.5) {
        vec3 n = normalize(inNormal);
        if (lighting.surface.z > 0.5) {
            n = mappedNormal(n);
        }
        vec3 v = normalize(lighting.cameraPosition.xyz - inWorldPosition);
        // Maps that are missing are white; not reading them saves a phone much.
        vec4 mr = lighting.sunColor.w > 0.5 ? surfaceTexture(metallicRoughnessMap) : vec4(1.0);
        float metallic = clamp(lighting.material.y * mr.b, 0.0, 1.0);
        float roughness = clamp(lighting.material.z * mr.g, 0.045, 1.0);
        float reflectance = lighting.material.w;
        float occlusion = 1.0;
        if (lighting.ambient.w > 0.5) {
            occlusion = mix(1.0, surfaceTexture(occlusionMap).r, lighting.surface.y);
        }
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
            float shadow = sunShadow(n, toSun, inLightPosition);
            lit += shadeLight(n, v, toSun, lighting.sunColor.rgb * shadow, diffuseColor, f0,
                              roughness);
        }

        int count = int(lighting.counts.x);
        for (int i = 0; i < kMaxLights; ++i) {
            if (i >= count) {
                break;
            }
            vec3 l;
            vec3 radiance = localLight(i, n, l);
            if (radiance != vec3(0.0)) {
                lit += shadeLight(n, v, l, radiance, diffuseColor, f0, roughness);
            }
        }
        color = lit;
    }
    vec3 glow = lighting.emissive.rgb;
    if (lighting.sky.w > 0.5) {
        glow *= pow(surfaceTexture(emissiveMap).rgb, vec3(2.2));
    }
    color += glow;
    // Multisampling reads the vertex colors a little outside of triangles.
    outColor = vec4(max(withFog(color), vec3(0.0)), clamp(base.a, 0.0, 1.0));
}
