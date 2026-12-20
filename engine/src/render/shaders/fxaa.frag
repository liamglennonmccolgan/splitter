// Fast approximate anti-aliasing (after Lottes' FXAA): finds edges by
// contrast in brightness and blurs along them. Runs on the final,
// gamma-encoded image.
#version 450

layout(set = 2, binding = 0) uniform sampler2D image;

layout(set = 3, binding = 0, std140) uniform Fxaa {
    vec4 params; // xy: texel size
} fxaa;

layout(location = 0) in vec2 inUV;
layout(location = 0) out vec4 outColor;

const float kReduceMin = 1.0 / 128.0;
const float kReduceMul = 1.0 / 8.0;
const float kSpanMax = 8.0;

vec3 tap(vec2 uv) {
    return textureLod(image, uv, 0.0).rgb;
}

void main() {
    vec2 t = fxaa.params.xy;
    const vec3 toLuma = vec3(0.299, 0.587, 0.114);
    vec3 rgbM = tap(inUV);
    float lumaNW = dot(tap(inUV + vec2(-1.0, -1.0) * t), toLuma);
    float lumaNE = dot(tap(inUV + vec2(1.0, -1.0) * t), toLuma);
    float lumaSW = dot(tap(inUV + vec2(-1.0, 1.0) * t), toLuma);
    float lumaSE = dot(tap(inUV + vec2(1.0, 1.0) * t), toLuma);
    float lumaM = dot(rgbM, toLuma);
    float lumaMin = min(lumaM, min(min(lumaNW, lumaNE), min(lumaSW, lumaSE)));
    float lumaMax = max(lumaM, max(max(lumaNW, lumaNE), max(lumaSW, lumaSE)));
    if (lumaMax - lumaMin < max(0.0312, lumaMax * 0.125)) {
        outColor = vec4(rgbM, 1.0); // no edge here
        return;
    }
    vec2 dir = vec2(-((lumaNW + lumaNE) - (lumaSW + lumaSE)), (lumaNW + lumaSW) - (lumaNE + lumaSE));
    float reduce = max((lumaNW + lumaNE + lumaSW + lumaSE) * 0.25 * kReduceMul, kReduceMin);
    float scale = 1.0 / (min(abs(dir.x), abs(dir.y)) + reduce);
    dir = clamp(dir * scale, vec2(-kSpanMax), vec2(kSpanMax)) * t;
    vec3 rgbA = 0.5 * (tap(inUV + dir * (1.0 / 3.0 - 0.5)) + tap(inUV + dir * (2.0 / 3.0 - 0.5)));
    vec3 rgbB = rgbA * 0.5 + 0.25 * (tap(inUV - dir * 0.5) + tap(inUV + dir * 0.5));
    float lumaB = dot(rgbB, toLuma);
    outColor = vec4((lumaB < lumaMin || lumaB > lumaMax) ? rgbA : rgbB, 1.0);
}
