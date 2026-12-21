// Test surface shader (mkrender_golden "surface_vertex"): a vertex offset big enough to see in the shadow
//@vertex 0.6
float3 surfOffset(VertexInput input)
{
    return float3(0.35 * sin(input.worldPos.y * 7.0), 0.25 + 0.25 * sin(input.worldPos.x * 5.0), 0.0);
}

Surface surf(SurfaceInput input)
{
    Surface s = input.base;
    s.albedo = float3(0.05, 0.4, 0.12);
    return s;
}
