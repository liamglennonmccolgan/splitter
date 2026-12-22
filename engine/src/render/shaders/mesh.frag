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
#extension GL_GOOGLE_include_directive : require
#include "lighting.glsl"

layout(location = 0) out vec4 outColor;

void main() {
    clipToPlanes();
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
    vec4 glow = texture(emissiveMap, uv);
    color += lighting.emissive.rgb * pow(glow.rgb, vec3(2.2));
    outColor = vec4(max(withFog(color), vec3(0.0)), base.a);
}
