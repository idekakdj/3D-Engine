// shaders/renderer/particle_common.glsl — particle records shared by the simulation and the
// billboard shaders (mirrors gpu_data.h GpuParticle / GpuParticleEmitter).
#ifndef AE_PARTICLE_COMMON_GLSL
#define AE_PARTICLE_COMMON_GLSL

#define AE_PARTICLE_SHAPE_CONE   0u
#define AE_PARTICLE_SHAPE_SPHERE 1u
#define AE_PARTICLE_SHAPE_BOX    2u

#define AE_PARTICLE_SPRITE_SOFT  0u
#define AE_PARTICLE_SPRITE_SMOKE 1u
#define AE_PARTICLE_SPRITE_FLAME 2u
#define AE_PARTICLE_SPRITE_STAR  3u

#define AE_PARTICLE_LOCAL   1u
#define AE_PARTICLE_LIT     2u
#define AE_PARTICLE_COLLIDE 4u

struct Particle {
    vec3  position; // world, or emitter space with AE_PARTICLE_LOCAL
    float age;
    vec3  velocity;
    float lifetime; // dead once age >= lifetime
};

layout(buffer_reference, scalar, buffer_reference_align = 16) buffer ParticleBuffer { Particle items[]; };
layout(buffer_reference, scalar, buffer_reference_align = 4) buffer ParticleList { uint items[]; };

layout(buffer_reference, scalar, buffer_reference_align = 16) readonly buffer ParticleEmitter {
    mat4  transform;
    vec4  color_start;
    vec4  color_mid;
    vec4  color_end;
    vec3  gravity; // world
    float drag;
    vec3  direction; // emitter space
    float cone_cos;
    vec3  box_half;
    float radius;
    vec3  size;
    float stretch;
    vec2  speed;
    vec2  lifetime;
    vec3  prev_position; // emitter position one step ago (spawns are spread along the movement)
    float turbulence;
    float softness;
    float bounce;
    float time; // seconds since the emission cycle started (turbulence phase)
    uint  shape;
    uint  sprite;
    uint  flags;
    uint  texture; // sampled image index or AE_INVALID_INDEX
    uint  seed;
};

uint ae_hash(uint x) {
    x = x * 747796405u + 2891336453u;
    x = ((x >> ((x >> 28) + 4u)) ^ x) * 277803737u;
    return (x >> 22) ^ x;
}
// Next number in [0, 1) of the stream `state`.
float ae_rand(inout uint state) {
    state = ae_hash(state);
    return float(state >> 8) * (1.0 / 16777216.0);
}

#endif
