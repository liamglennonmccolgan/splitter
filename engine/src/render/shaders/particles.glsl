// Shared by the particle compute shaders (particle_*.comp): how SDL numbers
// their resources, and how a particle is stored.
//
// Define SAMPLERS, READ_BUFFERS, and UNIFORMS (how many a shader has) before including
// this. SDL wants separate sets in SPIR-V and HLSL but one run of buffer
// numbers in Metal, so tools/compile_shaders.py compiles these shaders twice.
#ifdef TARGET_METAL
#define SAMPLER(n) layout(set = 0, binding = n)
#define READ_BUFFER(n) layout(set = 0, binding = UNIFORMS + n, std430)
#define WRITE_BUFFER(n) layout(set = 1, binding = UNIFORMS + READ_BUFFERS + n, std430)
#else
#define SAMPLER(n) layout(set = 0, binding = n)
#define READ_BUFFER(n) layout(set = 0, binding = SAMPLERS + n, std430)
#define WRITE_BUFFER(n) layout(set = 1, binding = n, std430)
#endif
#define UNIFORM_BUFFER layout(set = 2, binding = 0, std140)

// A particle is three vec4s:
//   0: position, age    1: velocity, lifetime    2: size, rotation, spin, number
// The number counts particles as they are born, and wraps around at NUMBERS (a float holds
// it exactly). It picks random flipbook frames and orders particles by age.
const uint NUMBERS = 1u << 24;

// Bits of the `flags` uniforms (kParticle... in GpuParticles.cpp).
const uint FLAG_LOCAL = 1u;
const uint FLAG_TWO_D = 2u;
const uint FLAG_SURFACE = 4u;
const uint FLAG_RANDOM_FRAME = 8u;
const uint FLAG_DIE = 16u;
const uint FLAG_STREAK = 32u;
const uint FLAG_SORTED = 64u;
const uint FLAG_BY_AGE = 128u;

uint hash(uint x) {
    uint s = x * 747796405u + 2891336453u;
    uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;
    return (w >> 22u) ^ w;
}
