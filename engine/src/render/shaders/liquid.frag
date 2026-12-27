// The surface of a liquid. It is drawn over a copy of everything opaque, which it
// bends (refraction), tints and hides with depth (absorption), and mirrors (marching
// through the same copy, or the sky where that has nothing). Ripples and foam move
// with the liquid: the mesh's texture coordinates are its flow along X and Z.
#version 450
#extension GL_GOOGLE_include_directive : require
#include "lighting.glsl"

layout(set = 2, binding = 9) uniform sampler2D sceneColor;
layout(set = 2, binding = 10) uniform sampler2D sceneDistance; // scene_depth.frag

layout(set = 3, binding = 1, std140) uniform Liquid {
    mat4 viewProjection;
    mat4 lightViewProjection;
    vec4 forward; // xyz: the way the camera looks; w: 1 if it has no perspective
    vec4 look;    // x: clarity; y: refraction; z: ripples; w: seconds
    vec4 foam;    // x: at the shore; y: where it is fast; z: 1 for every detail
} liquid;

layout(location = 0) out vec4 outColor;

float distanceAlong(vec3 p) {
    return dot(p - lighting.cameraPosition.xyz, liquid.forward.xyz);
}

float sceneAt(vec2 uv) {
    ivec2 size = textureSize(sceneDistance, 0);
    ivec2 texel = clamp(ivec2(uv * vec2(size)), ivec2(0), size - 1);
    return texelFetch(sceneDistance, texel, 0).r;
}

vec2 screenOf(vec3 p) {
    vec4 c = liquid.viewProjection * vec4(p, 1.0);
    vec2 ndc = c.xy / max(c.w, 1e-4);
    return vec2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
}

float hash(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.zyx + 31.32);
    return fract((p.x + p.y) * p.z);
}

// Smooth noise around 0 (w), and which way it rises (xyz).
vec4 noise(vec3 x) {
    vec3 i = floor(x);
    vec3 f = fract(x);
    vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
    vec3 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);
    float a = hash(i);
    float b = hash(i + vec3(1.0, 0.0, 0.0));
    float c = hash(i + vec3(0.0, 1.0, 0.0));
    float d = hash(i + vec3(1.0, 1.0, 0.0));
    float e = hash(i + vec3(0.0, 0.0, 1.0));
    float g = hash(i + vec3(1.0, 0.0, 1.0));
    float h = hash(i + vec3(0.0, 1.0, 1.0));
    float k = hash(i + vec3(1.0, 1.0, 1.0));
    float k1 = b - a;
    float k2 = c - a;
    float k3 = e - a;
    float k4 = a - b - c + d;
    float k5 = a - c - e + h;
    float k6 = a - b - e + g;
    float k7 = -a + b + c - d + e - g - h + k;
    float value = a + k1 * u.x + k2 * u.y + k3 * u.z + k4 * u.x * u.y + k5 * u.y * u.z +
                  k6 * u.z * u.x + k7 * u.x * u.y * u.z;
    vec3 slope = du * vec3(k1 + k4 * u.y + k6 * u.z + k7 * u.y * u.z,
                           k2 + k5 * u.z + k4 * u.x + k7 * u.z * u.x,
                           k3 + k6 * u.x + k5 * u.y + k7 * u.x * u.y);
    return vec4(slope, value - 0.5);
}

vec4 rippleLayer(vec3 p) {
    vec4 big = noise(p * 1.7);
    if (liquid.foam.z < 0.5) {
        return big;
    }
    vec4 small = noise(p.zxy * 4.3 + 17.0);
    // Turned around like the point was.
    return vec4(big.xyz * 0.6 + small.yzx * 0.4, big.w * 0.6 + small.w * 0.4);
}

// Noise that the flow carries along. It would stretch without end, so two copies take
// turns, each starting over while the other one shows.
vec4 carried(vec3 p, vec3 flow) {
    float t = liquid.look.w * 0.5;
    float phase1 = fract(t);
    float phase2 = fract(t + 0.5);
    float cycle1 = floor(t);
    float cycle2 = floor(t + 0.5);
    vec4 first = rippleLayer(p - flow * (phase1 - 0.5) * 2.0 + cycle1 * 7.31);
    vec4 second = rippleLayer(p - flow * (phase2 - 0.5) * 2.0 + cycle2 * 5.17 + 3.7);
    return mix(first, second, abs(phase1 * 2.0 - 1.0));
}

// What the surface mirrors: a hit in the picture (a: how sure), or nothing.
vec4 mirrored(vec3 from, vec3 direction, float away) {
    float jitter = fract(52.9829189 * fract(dot(gl_FragCoord.xy, vec2(0.06711056, 0.00583715))));
    float stride = 0.04 * max(away, 0.5);
    float travelled = stride * (0.5 + jitter);
    float before = 0.0;
    for (int i = 0; i < 20; ++i) {
        vec3 p = from + direction * travelled;
        float z = distanceAlong(p);
        vec2 uv = screenOf(p);
        if (z <= 0.05 || uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
            break;
        }
        float behind = z - sceneAt(uv);
        if (behind > 0.0 && behind < 2.0 * stride + 0.1) {
            for (int k = 0; k < 4; ++k) {
                float middle = 0.5 * (before + travelled);
                vec3 q = from + direction * middle;
                if (distanceAlong(q) > sceneAt(screenOf(q))) {
                    travelled = middle;
                } else {
                    before = middle;
                }
            }
            uv = screenOf(from + direction * travelled);
            vec2 edge = smoothstep(vec2(0.0), vec2(0.12), uv) *
                        smoothstep(vec2(0.0), vec2(0.12), 1.0 - uv);
            return vec4(textureLod(sceneColor, uv, 0.0).rgb, edge.x * edge.y);
        }
        before = travelled;
        stride *= 1.3;
        travelled += stride;
    }
    return vec4(0.0);
}

void main() {
    clipToPlanes();
    vec3 p = inWorldPosition;
    vec3 v = liquid.forward.w > 0.5 ? -liquid.forward.xyz
                                    : normalize(lighting.cameraPosition.xyz - p);
    vec3 smoothNormal = normalize(inNormal);
    // From inside, the surface is seen from its back.
    bool under = dot(smoothNormal, v) < 0.0;
    if (under) {
        smoothNormal = -smoothNormal;
    }
    vec3 flow = vec3(inUV.x, 0.0, inUV.y);
    float speed = length(flow);
    float away = max(distanceAlong(p), 1e-3);
    float eyeDistance = length(lighting.cameraPosition.xyz - p);

    // Still water keeps a little motion of its own.
    vec4 waves = carried(p, flow + vec3(0.11, 0.07, 0.05));
    float ripples = liquid.look.z * (0.10 + 0.10 * min(speed, 3.0));
    ripples /= 1.0 + 0.04 * eyeDistance; // finer than a pixel far away
    vec3 slope = waves.xyz - smoothNormal * dot(waves.xyz, smoothNormal);
    vec3 n = normalize(smoothNormal - slope * ripples);
    float ndv = max(dot(n, v), 0.02);

    // What is behind, along the line of sight and along the bent one.
    vec2 here = gl_FragCoord.xy * lighting.screen.xy;
    float perSight = 1.0 / max(dot(-v, liquid.forward.xyz), 0.1);
    float straight = max(sceneAt(here) - away, 0.0) * perSight;
    vec3 bent = refract(-v, n, under ? 1.33 : 1.0 / 1.33);
    vec3 seen = -v;
    if (dot(bent, bent) > 0.0) {
        seen = normalize(mix(-v, bent, liquid.look.y));
    }
    // Nothing is known of what is past the edges of the screen, so bend less near them.
    vec2 bend = screenOf(p + seen * min(straight, 2.0)) - here;
    vec2 room = max(mix(here, 1.0 - here, step(0.0, bend)), vec2(1e-4));
    vec2 uv = here + sign(bend) * room * (1.0 - exp(-abs(bend) / room));
    float thickness = (sceneAt(uv) - away) * perSight;
    if (thickness < 0.0) { // something in front of the liquid: do not smear it
        uv = here;
        thickness = straight;
    }

    // The liquid's own color, lit, and what is left of the light from behind.
    vec3 deep = inColor.rgb;
    float clarity = liquid.look.x;
    vec3 through = vec3(0.0);
    if (under) {
        through = vec3(1.0); // the fog between it and the eye does the rest
    } else if (clarity > 0.0) {
        vec3 hue = deep / max(max(deep.r, deep.g), max(deep.b, 1e-3));
        through = exp(-thickness * (2.5 / clarity) * (1.25 - hue));
    }
    vec3 f0 = vec3(0.16 * lighting.material.w * lighting.material.w);
    float roughness = clamp(lighting.material.z, 0.045, 1.0);

    float shore = 0.0;
    float froth = 0.0;
    if (!under) {
        float grain = waves.w * 1.6 + 0.5;
        float depth = straight * abs(v.y);
        shore = liquid.foam.x * (1.0 - smoothstep(0.0, 0.22, depth + 0.12 * (1.0 - grain)));
        froth = liquid.foam.y * smoothstep(1.2, 4.0, speed) * smoothstep(0.35, 0.85, grain);
    }
    float foam = clamp(shore + froth, 0.0, 0.9);
    vec3 body = mix(deep, vec3(0.85), foam);

    vec3 diffuse = body * irradiance(n);
    vec3 shine = vec3(0.0);
    vec3 toSun = -normalize(lighting.sunDirection.xyz);
    float lit = sunShadow(smoothNormal, toSun, inLightPosition);
    vec3 sun = lighting.sunColor.rgb * lit;
    if (liquid.foam.z > 0.5) {
        // Clear liquid is lit all the way down, so shadows fade into it.
        lit = 0.0;
        float down = min(max(thickness, 0.0), clarity);
        for (int i = 0; i < 5; ++i) {
            vec3 q = p + seen * down * float(i) * 0.25;
            lit += 0.2 * sunShadow(toSun, toSun, liquid.lightViewProjection * vec4(q, 1.0));
        }
    }
    diffuse += body * lighting.sunColor.rgb * lit * max(dot(n, toSun), 0.0);
    shine += shadeLight(n, v, toSun, sun, vec3(0.0), f0, roughness);
    int count = int(lighting.counts.x);
    for (int i = 0; i < kMaxLights; ++i) {
        if (i >= count) {
            break;
        }
        vec3 l;
        vec3 radiance = localLight(i, n, l);
        if (radiance != vec3(0.0)) {
            diffuse += body * radiance * max(dot(n, l), 0.0);
            shine += shadeLight(n, v, l, radiance, vec3(0.0), f0, roughness);
        }
    }

    vec3 r = reflect(-v, n);
    vec3 mirror;
    if (lighting.environment.x > 0.5) {
        mirror = environmentColor(r, roughness * lighting.environment.z) * lighting.environment.y;
    } else {
        mirror = mix(reflection(r), hemisphere(r), roughness * roughness);
    }
    vec4 hit = under || roughness > 0.4 || liquid.foam.z < 0.5 ? vec4(0.0) : mirrored(p, r, away);
    mirror = mix(mirror, hit.rgb, hit.a);
    float share = environmentBrdf(f0, roughness, ndv).g * (1.0 - foam);

    vec3 behind = textureLod(sceneColor, uv, 0.0).rgb;
    vec3 color = mix(diffuse, behind, through * (1.0 - foam));
    color = color * (1.0 - share) + mirror * share + shine + lighting.emissive.rgb;
    outColor = vec4(max(withFog(color), vec3(0.0)), 1.0);
}
