// Test surface shader (mkrender_golden "surface"): world-space stripes that glow
Surface surf(SurfaceInput input)
{
    Surface s = input.base;
    float stripe = step(0.5, frac((input.worldPos.x + input.worldPos.y) * 2.0 + input.time));
    s.albedo = lerp(float3(0.02, 0.12, 0.5), float3(0.8, 0.3, 0.02), stripe);
    s.roughness = 0.4;
    s.emissive = s.albedo * stripe * 0.3;
    return s;
}
