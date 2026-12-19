// A triangle covering the screen, for sky and post-processing passes. No
// vertex buffers: positions come from the vertex index.
#version 450

layout(location = 0) out vec2 outUV;

void main() {
    // Vertices 0, 1, 2 -> uv (0,0), (2,0), (0,2): the screen is the corner inside.
    vec2 uv = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    outUV = uv;
    // uv (0,0) is the top-left of the screen; clip-space y points up.
    gl_Position = vec4(uv.x * 2.0 - 1.0, 1.0 - uv.y * 2.0, 0.0, 1.0);
}
