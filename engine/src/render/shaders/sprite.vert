#version 450
// Takes the place of the vertex shader of SDL's own 2D renderer when a game's shader draws, where that
// one cannot be used (see cmake/sdl/custom_vertex_shader.cmake). The same inputs and matrix.
layout(set = 1, binding = 0) uniform Context {
    mat4 mvp;
};

layout(location = 0) in vec2 a_position;
layout(location = 1) in vec4 a_color;
layout(location = 2) in vec2 a_uv;

layout(location = 0) out vec4 v_color;
layout(location = 1) out vec2 v_uv;

void main() {
    v_color = a_color;
    v_uv = a_uv;
    gl_Position = mvp * vec4(a_position, 0.0, 1.0);
}
