// Particle vertex shader: one camera-facing (or velocity-stretched) quad per
// instance, built from the vertex index, so particles need no mesh buffer.
#version 450

layout(location = 0) in vec4 inPositionSize;     // xyz: world position; w: size
layout(location = 1) in vec4 inColor;
layout(location = 2) in vec4 inStretchRotation;  // xyz: stretch vector; w: rotation (radians)
layout(location = 3) in vec4 inFrame;            // texture rectangle: x, y, width, height

layout(set = 1, binding = 0, std140) uniform Particles {
    mat4 viewProjection;
    vec4 cameraRight;
    vec4 cameraUp;       // w: 1 if streaks run along the image's width (2D), not its height
    vec4 cameraPosition;
} frame;

layout(location = 0) out vec2 outUV;
layout(location = 1) out vec4 outColor;
layout(location = 2) out vec3 outWorldPosition;

const vec2 kCorners[6] = vec2[6](vec2(-1.0, -1.0), vec2(1.0, -1.0), vec2(1.0, 1.0),
                                 vec2(-1.0, -1.0), vec2(1.0, 1.0), vec2(-1.0, 1.0));

void main() {
    vec2 c = kCorners[gl_VertexIndex % 6];
    vec3 center = inPositionSize.xyz;
    float half_size = inPositionSize.w * 0.5;
    vec3 stretch = inStretchRotation.xyz;
    float len = length(stretch);
    vec3 world;
    if (len > 1e-4) {
        // A streak: long along the stretch vector, `size` wide, facing the camera.
        vec3 along = stretch / len;
        vec3 side = cross(along, frame.cameraPosition.xyz - center);
        float sideLength = length(side);
        side = sideLength > 1e-5 ? side / sideLength : frame.cameraRight.xyz;
        vec2 r = frame.cameraUp.w > 0.5 ? vec2(-c.y, c.x) : c;
        world = center + along * (r.y * len * 0.5) + side * (r.x * half_size);
    } else {
        float s = sin(inStretchRotation.w);
        float co = cos(inStretchRotation.w);
        vec2 r = vec2(c.x * co - c.y * s, c.x * s + c.y * co);
        world = center + (frame.cameraRight.xyz * r.x + frame.cameraUp.xyz * r.y) * half_size;
    }
    outUV = vec2(inFrame.x + (c.x * 0.5 + 0.5) * inFrame.z,
                 inFrame.y + (0.5 - c.y * 0.5) * inFrame.w);
    outColor = inColor;
    outWorldPosition = world;
    gl_Position = frame.viewProjection * vec4(world, 1.0);
}
