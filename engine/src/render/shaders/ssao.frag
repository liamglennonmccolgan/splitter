// Screen-space ambient occlusion from the depth prepass: for each pixel,
// how much of the hemisphere above its surface is blocked by nearby
// geometry within `radius` meters. 1 is fully open.
#version 450

layout(set = 2, binding = 0) uniform sampler2D depthMap;

layout(set = 3, binding = 0, std140) uniform Ao {
    mat4 projection;
    mat4 inverseProjection;
    vec4 params; // x: radius; y: strength; zw: depth texel size
} ao;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

const int kSamples = 16;
// Points in the +Z hemisphere, denser near the center.
const vec3 kKernel[kSamples] = vec3[](
    vec3(-0.0878, 0.0074, 0.0473), vec3(-0.1014, 0.0017, 0.0209),
    vec3(-0.0168, -0.1091, 0.0288), vec3(-0.0277, 0.1199, 0.0468),
    vec3(0.0601, -0.0552, 0.1332), vec3(0.1189, -0.0477, 0.1374),
    vec3(0.0863, -0.0472, 0.2041), vec3(0.2015, 0.1362, 0.1224),
    vec3(0.0533, 0.0180, 0.3201), vec3(-0.3719, -0.0118, 0.0980),
    vec3(0.1700, 0.2673, 0.3218), vec3(0.1675, 0.1418, 0.4773),
    vec3(-0.3008, -0.1595, 0.5016), vec3(0.5106, -0.3108, 0.3528),
    vec3(-0.4998, -0.0282, 0.6099), vec3(0.4376, 0.0356, 0.7753));

vec3 viewPosition(vec2 uv) {
    float depth = textureLod(depthMap, uv, 0.0).r;
    vec4 p = ao.inverseProjection * vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, depth, 1.0);
    return p.xyz / p.w;
}

void main() {
    if (textureLod(depthMap, inUV, 0.0).r >= 1.0) {
        outColor = vec4(1.0); // sky
        return;
    }
    vec3 p = viewPosition(inUV);
    // Normal from neighboring depths, taking the nearer side so edges stay sharp.
    vec2 t = ao.params.zw;
    vec3 left = viewPosition(inUV - vec2(t.x, 0.0));
    vec3 right = viewPosition(inUV + vec2(t.x, 0.0));
    vec3 up = viewPosition(inUV - vec2(0.0, t.y));
    vec3 down = viewPosition(inUV + vec2(0.0, t.y));
    vec3 dx = abs(right.z - p.z) < abs(p.z - left.z) ? right - p : p - left;
    vec3 dy = abs(down.z - p.z) < abs(p.z - up.z) ? down - p : p - up;
    vec3 n = normalize(cross(dx, dy));
    if (dot(n, -p) < 0.0) {
        n = -n; // face the camera
    }
    // A per-pixel rotation of the kernel (interleaved gradient noise), blurred out later.
    float angle = 6.2831853 * fract(52.9829189 * fract(dot(gl_FragCoord.xy,
                                                           vec2(0.06711056, 0.00583715))));
    vec3 random = vec3(cos(angle), sin(angle), 0.0);
    vec3 tangent = random - n * dot(random, n);
    if (dot(tangent, tangent) < 1e-4) {
        tangent = vec3(0.0, 1.0, 0.0) - n * n.y;
    }
    tangent = normalize(tangent);
    mat3 tbn = mat3(tangent, cross(n, tangent), n);

    float radius = ao.params.x;
    float occlusion = 0.0;
    for (int i = 0; i < kSamples; ++i) {
        vec3 s = p + tbn * kKernel[i] * radius;
        vec4 c = ao.projection * vec4(s, 1.0);
        vec2 uv = vec2(c.x / c.w * 0.5 + 0.5, 0.5 - c.y / c.w * 0.5);
        if (uv.x < 0.0 || uv.x > 1.0 || uv.y < 0.0 || uv.y > 1.0) {
            continue;
        }
        float sceneZ = viewPosition(uv).z;
        // Ignore occluders far in front (a pole between the camera and a wall).
        float range = smoothstep(0.0, 1.0, radius / max(abs(p.z - sceneZ), 1e-4));
        occlusion += (sceneZ >= s.z + 0.025 * radius ? 1.0 : 0.0) * range;
    }
    float open = 1.0 - occlusion / float(kSamples);
    outColor = vec4(vec3(mix(1.0, open, ao.params.y)), 1.0);
}
