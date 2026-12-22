// Shared by scatter.vert and shadow_scatter.vert: placing scattered copies
// (foliage), which shrink away in the distance and bend in the wind.

layout(set = 1, binding = 0, std140) uniform Frame {
    mat4 viewProjection;
    mat4 lightViewProjection;
} frame;

layout(set = 1, binding = 1, std140) uniform Scatter {
    mat4 root;  // moves every copy
    vec4 tint;
    vec4 sway;  // xyz: how far a point 1 m up leans in a gust, world space; w: seconds
    vec4 fade;  // copies shrink between x and y meters from the camera (never if y is 0)
    vec4 eye;   // the camera, in shadow passes too
} scatter;

vec4 placeCopy(mat4 model, vec3 position) {
    vec3 origin = model[3].xyz;
    float size = 1.0;
    if (scatter.fade.y > 0.0) {
        size = 1.0 - smoothstep(scatter.fade.x, scatter.fade.y, distance(origin, scatter.eye.xyz));
    }
    vec3 world = origin + mat3(model) * position * size;
    float height = max(world.y - origin.y, 0.0);
    // Gusts travel along the wind; each copy also trembles in its own time.
    float along = dot(origin, normalize(scatter.sway.xyz + vec3(1e-5, 0.0, 0.0)));
    float time = scatter.sway.w;
    float gust = 0.55 + 0.35 * sin(time * 1.3 - along * 0.35) +
                 0.1 * sin(time * 4.7 + origin.x * 1.9 + origin.z * 2.3);
    // Slow at the foot, 1 at a height of 1 m, and steady growth for tall trees.
    vec3 lean = scatter.sway.xyz * (gust * 2.0 * height * height / (1.0 + height));
    world += lean;
    world.y -= min(dot(lean, lean) * 0.5 / max(height, 1e-3), height);
    return vec4(world, 1.0);
}
