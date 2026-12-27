// What a project's particle shader (<name>.particle.hlsl) gets and changes. The file has one function:
//
//   void surfParticle(inout ParticleSurface s) { s.alpha *= saturate(1.5 - s.life * 2.0); }
//
// It runs for every pixel after the picture and the particle's color, before light, fog and the soft fade.
#ifndef MK_PARTICLE_SURFACE
#define MK_PARTICLE_SURFACE
struct ParticleSurface
{
    float3 color; // linear, may go above 1 (it blooms)
    float alpha;  // straight, 0..1
    // Read only
    float2 uv;       // 0..1 over the particle, top left first
    float3 worldPos; // meters
    float life;      // 0 when it is born, 1 when it goes
    float random;    // 0..1, its own
    float time;      // view time (seconds)
};
#endif
