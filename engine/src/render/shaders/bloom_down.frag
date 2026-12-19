// Bloom, going down: a 13-tap filter that halves the image (Jimenez, "Next
// generation post processing in Call of Duty: Advanced Warfare"). The first
// pass also keeps only light above the threshold, averaging its taps by
// brightness so single bright pixels do not flicker.
#version 450

layout(set = 2, binding = 0) uniform sampler2D source;

layout(set = 3, binding = 0, std140) uniform Bloom {
    vec4 params; // xy: source texel size; z: threshold; w: 1 on the first pass
} bloom;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

vec3 tap(float x, float y) {
    return textureLod(source, inUV + vec2(x, y) * bloom.params.xy, 0.0).rgb;
}

float karis(vec3 c) {
    return 1.0 / (1.0 + max(max(c.r, c.g), c.b));
}

void main() {
    vec3 a = tap(-2.0, -2.0), b = tap(0.0, -2.0), c = tap(2.0, -2.0);
    vec3 d = tap(-2.0, 0.0), e = tap(0.0, 0.0), f = tap(2.0, 0.0);
    vec3 g = tap(-2.0, 2.0), h = tap(0.0, 2.0), i = tap(2.0, 2.0);
    vec3 j = tap(-1.0, -1.0), k = tap(1.0, -1.0), l = tap(-1.0, 1.0), m = tap(1.0, 1.0);
    vec3 result;
    if (bloom.params.w > 0.5) {
        vec3 g0 = (j + k + l + m) * 0.25;
        vec3 g1 = (a + b + d + e) * 0.25;
        vec3 g2 = (b + c + e + f) * 0.25;
        vec3 g3 = (d + e + g + h) * 0.25;
        vec3 g4 = (e + f + h + i) * 0.25;
        float w0 = karis(g0) * 0.5, w1 = karis(g1) * 0.125, w2 = karis(g2) * 0.125;
        float w3 = karis(g3) * 0.125, w4 = karis(g4) * 0.125;
        result = (g0 * w0 + g1 * w1 + g2 * w2 + g3 * w3 + g4 * w4) / (w0 + w1 + w2 + w3 + w4);
        // Soft threshold: a smooth knee half the threshold wide.
        float threshold = bloom.params.z;
        float knee = threshold * 0.5 + 1e-4;
        float brightness = max(max(result.r, result.g), result.b);
        float soft = clamp(brightness - threshold + knee, 0.0, 2.0 * knee);
        soft = soft * soft / (4.0 * knee);
        result *= max(soft, brightness - threshold) / max(brightness, 1e-4);
    } else {
        result = e * 0.125 + (a + c + g + i) * 0.03125 + (b + d + f + h) * 0.0625 +
                 (j + k + l + m) * 0.125;
    }
    outColor = vec4(max(result, vec3(0.0)), 1.0);
}
